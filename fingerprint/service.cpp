// SPDX-License-Identifier: Apache-2.0

#include <android/hardware/biometrics/fingerprint/2.1/IBiometricsFingerprint.h>
#include <hidl/HidlTransportSupport.h>
#include <vendor/oppo/hardware/biometrics/fingerprint/2.1/IBiometricsFingerprint.h>

#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <string>

namespace {
namespace fp = ::android::hardware::biometrics::fingerprint::V2_1;
namespace oppo = ::vendor::oppo::hardware::biometrics::fingerprint::V2_1;
using android::sp;
using android::wp;
using android::hardware::hidl_array;
using android::hardware::hidl_death_recipient;
using android::hardware::hidl_string;
using android::hardware::hidl_vec;
using android::hardware::Return;
using android::hardware::Void;
using fp::RequestStatus;

bool hasGoodixSensor() {
    // Only the Goodix driver selected by the board's ID pins creates this node.
    struct stat st {};
    return stat("/dev/goodix_fp", &st) == 0 && S_ISCHR(st.st_mode);
}

RequestStatus status(const Return<oppo::RequestStatus>& result) {
    return static_cast<RequestStatus>(result.withDefault(oppo::RequestStatus::SYS_EIO));
}

// The common result and error enums have identical wire values in both interfaces.
class Callback final : public oppo::IBiometricsFingerprintClientCallback {
  public:
    explicit Callback(const sp<fp::IBiometricsFingerprintClientCallback>& callback)
        : callback_(callback) {}

    Return<void> onEnrollResult(uint64_t id, uint32_t fid, uint32_t gid,
                                uint32_t remaining) override {
        return callback_->onEnrollResult(id, fid, gid, remaining);
    }

    Return<void> onAcquired(uint64_t id, oppo::FingerprintAcquiredInfo info,
                            int32_t vendorCode) override {
        return callback_->onAcquired(id, static_cast<fp::FingerprintAcquiredInfo>(info), vendorCode);
    }

    Return<void> onAuthenticated(uint64_t id, uint32_t fid, uint32_t gid,
                                 const hidl_vec<uint8_t>& token) override {
        return callback_->onAuthenticated(id, fid, gid, token);
    }

    Return<void> onError(uint64_t id, oppo::FingerprintError error, int32_t vendorCode) override {
        cancelSync();
        return callback_->onError(id, static_cast<fp::FingerprintError>(error), vendorCode);
    }

    Return<void> onRemoved(uint64_t id, uint32_t fid, uint32_t gid, uint32_t remaining) override {
        return callback_->onRemoved(id, fid, gid, remaining);
    }

    Return<void> onEnumerate(uint64_t id, uint32_t fid, uint32_t gid, uint32_t remaining) override {
        return callback_->onEnumerate(id, fid, gid, remaining);
    }

    sp<fp::IBiometricsFingerprintClientCallback> client() const { return callback_; }

    RequestStatus requestSync(oppo::IBiometricsFingerprint& hal, uint64_t device,
                              uint32_t gid, const hidl_string& path) {
        // The vendor sends the one-way callback before setActiveGroup returns.
        // Only accept its list once the group change has succeeded.
        std::lock_guard lock(syncMutex_);
        auto result = status(hal.setActiveGroup(gid, path));
        if (result == RequestStatus::SYS_OK) {
            syncDevice_ = device;
            syncGid_ = gid;
        }
        return result;
    }

    void cancelSync() {
        std::lock_guard lock(syncMutex_);
        syncDevice_ = 0;
    }

    Return<void> onSyncTemplates(uint64_t id, const hidl_vec<uint32_t>& ids,
                                 uint32_t gid) override {
        std::lock_guard lock(syncMutex_);
        if (!syncDevice_ || syncDevice_ != id || syncGid_ != gid) return Void();
        syncDevice_ = 0;

        // Goodix queries up to ten IDs. Reject malformed lists before framework
        // cleanup can act on a partial result.
        constexpr size_t kMaxIds = 10;
        if (ids.size() > kMaxIds) {
            return callback_->onError(id, fp::FingerprintError::ERROR_UNABLE_TO_PROCESS, 0);
        }
        for (auto it = ids.begin(); it != ids.end(); ++it) {
            if (*it == 0 || std::find(ids.begin(), it, *it) != it) {
                return callback_->onError(id, fp::FingerprintError::ERROR_UNABLE_TO_PROCESS, 0);
            }
        }
        if (ids.size() == 0) return callback_->onEnumerate(id, 0, gid, 0);
        for (uint32_t i = 0; i < ids.size(); ++i) {
            auto result = callback_->onEnumerate(id, ids[i], gid, ids.size() - i - 1);
            if (!result.isOk()) return result;
        }
        return Void();
    }

    // These unsolicited notifications have no counterpart in the Android 2.1 interface.
    Return<void> onTouchDown(uint64_t) override { return Void(); }
    Return<void> onTouchUp(uint64_t) override { return Void(); }
    Return<void> onMonitorEventTriggered(uint32_t, const hidl_string&) override { return Void(); }
    Return<void> onImageInfoAcquired(uint32_t, uint32_t, uint32_t) override { return Void(); }
    Return<void> onEngineeringInfoUpdated(uint32_t, const hidl_vec<uint32_t>&,
                                          const hidl_vec<hidl_string>&) override {
        return Void();
    }
    Return<void> onFingerprintCmd(int32_t, const hidl_vec<int8_t>&, uint32_t) override {
        return Void();
    }
    Return<void> onUIReady(uint64_t) override { return Void(); }

  private:
    const sp<fp::IBiometricsFingerprintClientCallback> callback_;
    std::mutex syncMutex_;
    uint64_t syncDevice_ = 0;
    uint32_t syncGid_ = 0;
};

class Fingerprint final : public fp::IBiometricsFingerprint {
  public:
    explicit Fingerprint(const sp<oppo::IBiometricsFingerprint>& hal) : hal_(hal) {}

    Return<uint64_t> setNotify(const sp<fp::IBiometricsFingerprintClientCallback>& client) override {
        if (!client) return 0;
        std::lock_guard lock(mutex_);
        cancelSync();
        callback_ = sp<Callback>::make(client);
        auto result = hal_->setNotify(callback_);
        const auto device = result.withDefault(0);
        if (!device || device != device_) path_.clear();
        device_ = device;
        return result;
    }

    Return<uint64_t> preEnroll() override {
        std::lock_guard lock(mutex_);
        cancelSync();
        return hal_->preEnroll();
    }
    Return<RequestStatus> enroll(const hidl_array<uint8_t, 69>& hat, uint32_t gid,
                                 uint32_t timeoutSec) override {
        std::lock_guard lock(mutex_);
        cancelSync();
        return status(hal_->enroll(hat, gid, timeoutSec));
    }
    Return<RequestStatus> postEnroll() override {
        std::lock_guard lock(mutex_);
        cancelSync();
        return status(hal_->postEnroll());
    }
    Return<uint64_t> getAuthenticatorId() override {
        std::lock_guard lock(mutex_);
        return hal_->getAuthenticatorId();
    }
    Return<RequestStatus> cancel() override {
        std::lock_guard lock(mutex_);
        cancelSync();
        return status(hal_->cancel());
    }
    Return<RequestStatus> enumerate() override {
        std::lock_guard lock(mutex_);
        if (!goodix_) return status(hal_->enumerate());
        if (!device_ || path_.empty()) return RequestStatus::SYS_EINVAL;

        // Goodix enumerate() omits empty groups and reports the remaining
        // count as the list size. Selecting the active group queries the
        // complete list, including a genuine empty result.
        cancelSync();
        // Sync notifications have no request ID. Use a fresh callback so
        // queued notifications from earlier operations cannot satisfy this one.
        callback_ = sp<Callback>::make(callback_->client());
        if (hal_->setNotify(callback_).withDefault(0) != device_) {
            device_ = 0;
            path_.clear();
            return RequestStatus::SYS_EIO;
        }
        auto result = callback_->requestSync(*hal_, device_, gid_, path_);
        if (result != RequestStatus::SYS_OK) path_.clear();
        return result;
    }
    Return<RequestStatus> remove(uint32_t gid, uint32_t fid) override {
        std::lock_guard lock(mutex_);
        cancelSync();
        return status(hal_->remove(gid, fid));
    }
    Return<RequestStatus> setActiveGroup(uint32_t gid, const hidl_string& path) override {
        std::lock_guard lock(mutex_);
        cancelSync();
        // The launch API level selects the old system directory. The vendor
        // HAL and its trusted applications use the per-user directory from vold.
        const auto user = std::to_string(gid);
        gid_ = gid;
        path_ = std::string(path) == "/data/system/users/" + user + "/fpdata"
                ? "/data/vendor_de/" + user + "/fpdata" : std::string(path);
        auto result = status(hal_->setActiveGroup(gid, path_));
        if (result != RequestStatus::SYS_OK) path_.clear();
        return result;
    }
    Return<RequestStatus> authenticate(uint64_t operationId, uint32_t gid) override {
        std::lock_guard lock(mutex_);
        cancelSync();
        return status(hal_->authenticate(operationId, gid));
    }

  private:
    void cancelSync() {
        if (callback_) callback_->cancelSync();
    }
    const sp<oppo::IBiometricsFingerprint> hal_;
    const bool goodix_ = hasGoodixSensor();
    std::mutex mutex_;
    sp<Callback> callback_;
    uint64_t device_ = 0;
    uint32_t gid_ = 0;
    std::string path_;
};

class VendorDeath final : public hidl_death_recipient {
    void serviceDied(uint64_t, const wp<android::hidl::base::V1_0::IBase>&) override {
        // Let init restart the bridge and reconnect all clients to the new HAL.
        std::_Exit(EXIT_FAILURE);
    }
};
}  // namespace

int main() {
    android::hardware::configureRpcThreadpool(2, true);
    const auto hal = oppo::IBiometricsFingerprint::getService();
    const auto death = sp<VendorDeath>::make();
    if (!hal || !hal->linkToDeath(death, 0).withDefault(false)) return EXIT_FAILURE;
    const auto service = sp<Fingerprint>::make(hal);
    if (service->registerAsService() != android::OK) return EXIT_FAILURE;
    android::hardware::joinRpcThreadpool();
    return EXIT_FAILURE;
}
