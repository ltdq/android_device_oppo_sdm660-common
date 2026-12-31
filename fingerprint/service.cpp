// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "FingerprintOppo"

#include "Backend.h"
#include "Lockout.h"
#include "Verify.h"

#include <aidl/android/hardware/biometrics/common/BnCancellationSignal.h>
#include <aidl/android/hardware/biometrics/fingerprint/BnFingerprint.h>
#include <aidl/android/hardware/biometrics/fingerprint/BnSession.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <endian.h>
#include <hardware/hw_auth_token.h>
#include <log/log.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <cstdlib>
#include <utility>

namespace oppo::fingerprint {
namespace {
namespace fp = aidl::android::hardware::biometrics::fingerprint;
namespace common = aidl::android::hardware::biometrics::common;
using aidl::android::hardware::keymaster::HardwareAuthToken;
using common::OperationContext;
using fp::AcquiredInfo;
using fp::Error;
using fp::PointerContext;
using ndk::ScopedAStatus;
using ndk::SharedRefBase;
using Cancellation = std::shared_ptr<common::ICancellationSignal>;
using Callback = std::shared_ptr<fp::ISessionCallback>;
constexpr int32_t kSensorId = 0;
constexpr int32_t kVendorBase = 1000;
constexpr int64_t kChallengeLifetimeMs = 10 * 60 * 1000;
static_assert(sizeof(hw_auth_token_t) == sizeof(Token));

int64_t nowMs() {
    timespec ts{};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool packCredential(const HardwareAuthToken& hat, Token* token) {
    hw_auth_token_t wire{};
    if (hat.mac.size() != sizeof(wire.hmac) || !hat.userId ||
        static_cast<uint32_t>(hat.authenticatorType) != HW_AUTH_PASSWORD)
        return false;
    wire.version = HW_AUTH_TOKEN_VERSION;
    wire.challenge = hat.challenge;
    wire.user_id = hat.userId;
    wire.authenticator_id = hat.authenticatorId;
    wire.authenticator_type = htobe32(HW_AUTH_PASSWORD);
    wire.timestamp = htobe64(hat.timestamp.milliSeconds);
    std::copy(hat.mac.begin(), hat.mac.end(), wire.hmac);
    std::memcpy(token->data(), &wire, sizeof(wire));
    return true;
}

class Session;

// Queue callbacks before re-entering a sensor. A synchronous callback may
// arrive while the sensor worker still owns its command buffer.
class Device final : public Backend::Listener {
  public:
    Backend* backend = nullptr;
    std::shared_ptr<Session> active;
    std::atomic<uint64_t> operation{0};

    void post(std::function<void()> task, int64_t delayMs = 0) {
        std::lock_guard lock(mutex_);
        tasks_.emplace(nowMs() + delayMs, std::move(task));
        wake_.notify_one();
    }

    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            if (tasks_.empty()) {
                wake_.wait(lock);
                continue;
            }
            auto next = tasks_.begin();
            auto delay = next->first - nowMs();
            if (delay > 0) {
                wake_.wait_for(lock, std::chrono::milliseconds(delay));
                continue;
            }
            auto task = std::move(next->second);
            tasks_.erase(next);
            lock.unlock();
            task();
            lock.lock();
        }
    }

    void onAcquired(int32_t code) override;
    void onInteraction() override;
    void onError(int32_t code) override;
    void onEnrollResult(uint32_t gid, uint32_t fid, uint32_t remaining) override;
    void onAuthenticated(uint32_t gid, uint32_t fid, const Token& token) override;
    void onRemoved(uint32_t gid, uint32_t fid, uint32_t remaining) override;

  private:
    void event(std::function<void(Session&)> fn) {
        const auto generation = operation.load();
        post([this, generation, fn = std::move(fn)] {
            if (active && generation == operation) fn(*active);
        });
    }
    std::multimap<int64_t, std::function<void()>> tasks_;
    std::mutex mutex_;
    std::condition_variable wake_;
};

class Cancel final : public common::BnCancellationSignal {
  public:
    explicit Cancel(std::function<void()> fn) : fn_(std::move(fn)) {}
    ScopedAStatus cancel() override {
        fn_();
        return ScopedAStatus::ok();
    }

  private:
    const std::function<void()> fn_;
};

class Session final : public fp::BnSession {
  public:
    Session(Device& device, uint32_t user, Callback cb)
        : device_(device), backend_(*device.backend), user_(user), cb_(std::move(cb)) {}

    bool start() {
        const std::string path = "/data/vendor_de/" + std::to_string(user_) + "/fpdata";
        if (!lockout_.load(path, nowMs()) || backend_.setActiveGroup(user_, path.c_str())) {
            ALOGE("Cannot activate fingerprint user %u", user_);
            return false;
        }
        binder_ = cb_->asBinder();
        if (AIBinder_isRemote(binder_.get())) {
            death_.set(AIBinder_DeathRecipient_new([](void* cookie) {
                if (auto session = static_cast<Weak*>(cookie)->lock()) session->close();
            }));
            AIBinder_DeathRecipient_setOnUnlinked(
                    death_.get(), [](void* cookie) { delete static_cast<Weak*>(cookie); });
            cookie_ = new Weak(ref<Session>());
            if (AIBinder_linkToDeath(binder_.get(), death_.get(), cookie_) != STATUS_OK)
                return false;  // onUnlinked also owns the cookie on link failure.
        }
        if (lockout_.timed()) scheduleExpiry();
        return true;
    }

    ScopedAStatus generateChallenge() override {
        return submit([](Session& s) {
            const int64_t challenge = s.backend_.preEnroll();
            if (!challenge) return s.error();
            const auto now = nowMs();
            std::erase_if(s.challenges_, [now](const auto& item) { return item.second <= now; });
            s.challenges_[challenge] = now + kChallengeLifetimeMs;
            s.cb_->onChallengeGenerated(challenge);
        });
    }

    ScopedAStatus revokeChallenge(int64_t challenge) override {
        return submit([challenge](Session& s) {
            if (s.challenges_.erase(challenge) && s.challenges_.empty() && s.backend_.postEnroll())
                return s.error();
            s.cb_->onChallengeRevoked(challenge);
        });
    }

    ScopedAStatus enroll(const HardwareAuthToken& hat, Cancellation* out) override {
        return begin(Op::Enroll, out, [hat](Session& s) {
            Token token;
            auto challenge = s.challenges_.find(hat.challenge);
            if (challenge == s.challenges_.end() || challenge->second <= nowMs() ||
                !packCredential(hat, &token))
                return s.error();
            s.enrollingSid_ = hat.userId;
            if (s.backend_.enroll(token, s.user_, 60)) s.error();
        });
    }

    ScopedAStatus authenticate(int64_t operationId, Cancellation* out) override {
        return startAuthentication(operationId, false, out);
    }

    ScopedAStatus startAuthentication(int64_t operationId, bool displayOff, Cancellation* out) {
        return begin(Op::Authenticate, out, [operationId, displayOff](Session& s) {
            if (s.lockout_.timed() && !s.lockout_.remaining(nowMs())) {
                s.expire();
                if (s.lockout_.timed()) return s.error(Error::HW_UNAVAILABLE);
            }
            if (s.lockout_.permanent() || s.lockout_.timed()) return s.reportLockout();
            s.backend_.setDisplayOff(displayOff);
            s.operationId_ = operationId;
            if (s.backend_.authenticate(operationId, s.user_)) s.error();
        });
    }

    ScopedAStatus detectInteraction(Cancellation* out) override {
        return begin(Op::Detect, out, [](Session& s) {
            if (s.backend_.detectInteraction()) s.error();
        });
    }

    ScopedAStatus enumerateEnrollments() override {
        return submit([](Session& s) {
            std::vector<int32_t> ids;
            if (s.backend_.enumerate(s.user_, &ids)) return s.error();
            s.cb_->onEnrollmentsEnumerated(ids);
        });
    }

    ScopedAStatus removeEnrollments(const std::vector<int32_t>& ids) override {
        return submit([ids](Session& s) {
            if (ids.size() > 10 || std::find(ids.begin(), ids.end(), 0) != ids.end() ||
                std::set<int32_t>(ids.begin(), ids.end()).size() != ids.size())
                return s.error(Error::UNABLE_TO_REMOVE);
            s.op_ = Op::Remove;
            s.pending_ = ids;
            s.removed_ = 0;
            s.removeNext();
        });
    }

    // These are convenience readers. The Android authenticator ID is always
    // zero and no trusted authentication token is released to the framework.
    ScopedAStatus getAuthenticatorId() override {
        return submit([](Session& s) { s.cb_->onAuthenticatorIdRetrieved(0); });
    }
    ScopedAStatus invalidateAuthenticatorId() override {
        return submit([](Session& s) { s.cb_->onAuthenticatorIdInvalidated(0); });
    }

    ScopedAStatus resetLockout(const HardwareAuthToken& hat) override {
        return submit([hat](Session& s) {
            Token token;
            const uint64_t sid = s.lockout_.secureUserId();
            if (!sid || static_cast<uint64_t>(hat.userId) != sid || !packCredential(hat, &token) ||
                !verifyCredential(token, sid) || !s.lockout_.clear(sid))
                return s.error();
            s.cb_->onLockoutCleared();
        });
    }

    ScopedAStatus close() override {
        device_.post([self = ref<Session>()] {
            if (self->device_.active != self) return;
            self->cancel();
            if (!self->challenges_.empty()) self->backend_.postEnroll();
            if (self->death_.get())
                AIBinder_unlinkToDeath(self->binder_.get(), self->death_.get(), self->cookie_);
            ++self->device_.operation;
            self->device_.active.reset();
            self->cb_->onSessionClosed();
        });
        return ScopedAStatus::ok();
    }

    ScopedAStatus enrollWithContext(const HardwareAuthToken& hat, const OperationContext&,
                                    Cancellation* out) override {
        return enroll(hat, out);
    }
    static bool displayOff(const OperationContext& ctx) {
        return ctx.isAod || ctx.displayState == common::DisplayState::NO_UI ||
               ctx.displayState == common::DisplayState::AOD;
    }

    ScopedAStatus authenticateWithContext(int64_t id, const OperationContext& ctx,
                                          Cancellation* out) override {
        return startAuthentication(id, displayOff(ctx), out);
    }
    ScopedAStatus detectInteractionWithContext(const OperationContext&,
                                               Cancellation* out) override {
        return detectInteraction(out);
    }

    // Neither capacitive reader accepts display coordinates or UI events.
    ScopedAStatus onPointerDown(int32_t, int32_t, int32_t, float, float) override {
        return ScopedAStatus::ok();
    }
    ScopedAStatus onPointerUp(int32_t) override { return ScopedAStatus::ok(); }
    ScopedAStatus onUiReady() override { return ScopedAStatus::ok(); }
    ScopedAStatus onContextChanged(const OperationContext& ctx) override {
        device_.post([self = ref<Session>(), off = displayOff(ctx)] {
            if (self->device_.active == self && self->op_ == Op::Authenticate)
                self->backend_.setDisplayOff(off);
        });
        return ScopedAStatus::ok();
    }
    ScopedAStatus onPointerDownWithContext(const PointerContext&) override {
        return ScopedAStatus::ok();
    }
    ScopedAStatus onPointerUpWithContext(const PointerContext&) override {
        return ScopedAStatus::ok();
    }
    ScopedAStatus onPointerCancelWithContext(const PointerContext&) override {
        return ScopedAStatus::ok();
    }
    ScopedAStatus setIgnoreDisplayTouches(bool) override { return ScopedAStatus::ok(); }

  private:
    friend class Device;
    using Weak = std::weak_ptr<Session>;
    enum class Op { Idle, Authenticate, Enroll, Remove, Detect };

    template <class F>
    ScopedAStatus submit(F fn) {
        device_.post([self = ref<Session>(), fn = std::move(fn)] {
            if (self->device_.active != self) return;
            if (self->op_ != Op::Idle) {
                self->cb_->onError(Error::UNABLE_TO_PROCESS, 0);
                return;
            }
            ++self->device_.operation;
            fn(*self);
        });
        return ScopedAStatus::ok();
    }

    template <class F>
    ScopedAStatus begin(Op op, Cancellation* out, F fn) {
        // Late cancellation requests must never cancel the next operation.
        auto id = std::make_shared<OperationId>();
        *out = SharedRefBase::make<Cancel>([weak = Weak(ref<Session>()), id] {
            if (auto s = weak.lock())
                s->device_.post([s, id] {
                    if (s->device_.active == s && s->cancelId_ == id) s->cancel();
                });
        });
        return submit([op, id, fn = std::move(fn)](Session& s) {
            s.op_ = op;
            s.cancelId_ = id;
            fn(s);
        });
    }

    void finish() {
        op_ = Op::Idle;
        cancelId_.reset();
        ++device_.operation;
    }
    void error(Error reason = Error::UNABLE_TO_PROCESS, int32_t vendor = 0) {
        finish();
        cb_->onError(reason, vendor);
    }
    void stopSensor() {
        // Both clients serialize cancel against their sensor worker. A failed
        // cancel leaves the callback source ambiguous, even across user changes.
        if (backend_.cancel()) {
            ALOGE("Failed to stop fingerprint operation, restarting the HAL");
            std::_Exit(EXIT_FAILURE);
        }
    }
    void cancel() {
        if (op_ == Op::Idle) return;
        stopSensor();
        error(Error::CANCELED);
    }
    void removeNext() {
        if (removed_ == pending_.size()) {
            finish();
            cb_->onEnrollmentsRemoved(pending_);
            pending_.clear();
        } else if (backend_.remove(user_, pending_[removed_])) {
            error(Error::UNABLE_TO_REMOVE);
        }
    }
    void reportLockout() {
        finish();
        if (lockout_.permanent())
            cb_->onLockoutPermanent();
        else
            cb_->onLockoutTimed(lockout_.remaining(nowMs()));
    }
    void scheduleExpiry() {
        device_.post(
                [weak = Weak(ref<Session>())] {
                    if (auto s = weak.lock(); s && s->device_.active == s) s->expire();
                },
                lockout_.remaining(nowMs()));
    }
    void expire() {
        if (!lockout_.timed()) return;
        if (lockout_.remaining(nowMs())) return scheduleExpiry();
        if (lockout_.expire()) cb_->onLockoutCleared();
    }

    Device& device_;
    Backend& backend_;
    const uint32_t user_;
    const Callback cb_;
    ndk::SpAIBinder binder_;
    ndk::ScopedAIBinder_DeathRecipient death_;
    Weak* cookie_ = nullptr;
    Op op_ = Op::Idle;
    struct OperationId {};
    std::shared_ptr<OperationId> cancelId_;
    std::map<int64_t, int64_t> challenges_;
    std::vector<int32_t> pending_;
    size_t removed_ = 0;
    uint64_t enrollingSid_ = 0;
    uint64_t operationId_ = 0;
    Lockout lockout_;
};

void Device::onAcquired(int32_t code) {
    event([code](Session& s) {
        if (s.op_ != Session::Op::Authenticate && s.op_ != Session::Op::Enroll) return;
        if (code >= kVendorBase)
            s.cb_->onAcquired(AcquiredInfo::VENDOR, code - kVendorBase);
        else if (code >= 0 && code <= 5)
            s.cb_->onAcquired(static_cast<AcquiredInfo>(code + 1), 0);
        else
            s.cb_->onAcquired(AcquiredInfo::UNKNOWN, 0);
    });
}

void Device::onInteraction() {
    event([](Session& s) {
        if (s.op_ != Session::Op::Detect) return;
        s.finish();
        s.cb_->onInteractionDetected();
    });
}

void Device::onError(int32_t code) {
    event([code](Session& s) {
        if (s.op_ == Session::Op::Idle) return;
        if (code >= kVendorBase)
            s.error(Error::VENDOR, code - kVendorBase);
        else if (code >= 1 && code <= 6)
            s.error(static_cast<Error>(code));
        else
            s.error();
    });
}

void Device::onEnrollResult(uint32_t gid, uint32_t fid, uint32_t remaining) {
    event([=](Session& s) {
        if (s.op_ != Session::Op::Enroll || gid != s.user_) return;
        if (!remaining) {
            if (!fid || !s.lockout_.clear(s.enrollingSid_)) return s.error();
            s.finish();
        }
        s.cb_->onEnrollmentProgress(fid, remaining);
    });
}

void Device::onAuthenticated(uint32_t gid, uint32_t fid, const Token& token) {
    event([=](Session& s) {
        if (s.op_ != Session::Op::Authenticate || gid != s.user_) return;
        if (!fid) {
            if (!s.lockout_.failed(nowMs())) {
                s.stopSensor();
                return s.error(Error::HW_UNAVAILABLE);
            }
            s.cb_->onAuthenticationFailed();
            if (s.lockout_.timed() || s.lockout_.permanent()) {
                s.stopSensor();
                if (s.lockout_.timed()) s.scheduleExpiry();
                s.reportLockout();
            }
            return;
        }

        hw_auth_token_t wire;
        std::memcpy(&wire, token.data(), sizeof(wire));
        const auto sid = s.lockout_.secureUserId();
        if (wire.version != HW_AUTH_TOKEN_VERSION || wire.challenge != s.operationId_ ||
            (sid && sid != wire.user_id) ||
            be32toh(wire.authenticator_type) != HW_AUTH_FINGERPRINT ||
            !s.lockout_.clear(wire.user_id))
            return s.error();
        s.finish();
        int32_t version = 0;
        if (s.cb_->getInterfaceVersion(&version).isOk() && version >= 5) {
            fp::AuthenticateSuccess result{};
            result.enrollmentId = fid;
            s.cb_->onAuthenticationSucceededWithResult(result);
        } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            s.cb_->onAuthenticationSucceeded(fid, {});
#pragma clang diagnostic pop
        }
    });
}

void Device::onRemoved(uint32_t gid, uint32_t fid, uint32_t remaining) {
    event([=](Session& s) {
        if (s.op_ != Session::Op::Remove || gid != s.user_ || remaining) return;
        if (s.pending_[s.removed_] != static_cast<int32_t>(fid))
            return s.error(Error::UNABLE_TO_REMOVE);
        ++s.removed_;
        s.removeNext();
    });
}

class Fingerprint final : public fp::BnFingerprint {
  public:
    explicit Fingerprint(Device& device) : device_(device) {}

    ScopedAStatus getSensorProps(std::vector<fp::SensorProps>* out) override {
        const bool front = device_.backend->isFront();
        fp::SensorProps sensor{};
        sensor.commonProps.sensorId = kSensorId;
        sensor.supportsDetectInteraction = device_.backend->supportsDetection();
        sensor.commonProps.sensorStrength = common::SensorStrength::CONVENIENCE;
        sensor.commonProps.maxEnrollmentsPerUser = 5;
        common::ComponentInfo info{};
        info.componentId = device_.backend->isGoodix() ? "Goodix" : "FPC";
        sensor.commonProps.componentInfo.push_back(info);
        sensor.sensorType =
                front ? fp::FingerprintSensorType::HOME_BUTTON : fp::FingerprintSensorType::REAR;
        fp::SensorLocation location{};
        if (front)
            location.sensorLocationData = fp::location::HomeButtonLocation{};
        else
            location.sensorLocationData = fp::location::RearLocation{};
        sensor.sensorLocations.push_back(location);
        *out = {sensor};
        return ScopedAStatus::ok();
    }

    ScopedAStatus createSession(int32_t sensor, int32_t user, const Callback& cb,
                                std::shared_ptr<fp::ISession>* out) override {
        if (sensor != kSensorId || user < 0 || !cb)
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        auto session = SharedRefBase::make<Session>(device_, user, cb);
        auto ready = std::make_shared<std::promise<bool>>();
        auto result = ready->get_future();
        device_.post([this, session, ready] {
            if (device_.active || !session->start()) return ready->set_value(false);
            ++device_.operation;
            device_.active = session;
            ready->set_value(true);
        });
        if (!result.get()) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        *out = session;
        return ScopedAStatus::ok();
    }

  private:
    Device& device_;
};
}  // namespace
}  // namespace oppo::fingerprint

int main() {
    using namespace oppo::fingerprint;
    static Device device;
    device.backend = Backend::open(device);
    if (!device.backend) return EXIT_FAILURE;
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();
    auto hal = ndk::SharedRefBase::make<Fingerprint>(device);
    const auto name = std::string(Fingerprint::descriptor) + "/default";
    if (AServiceManager_addService(hal->asBinder().get(), name.c_str()) != STATUS_OK)
        return EXIT_FAILURE;
    device.run();
    return EXIT_FAILURE;
}
