// SPDX-License-Identifier: Apache-2.0

#include <aidl/android/hardware/usb/BnUsb.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <cutils/uevent.h>
#include <dirent.h>

#include <cerrno>
#include <fstream>
#include <mutex>
#include <string>

using namespace aidl::android::hardware::usb;
using ndk::ScopedAStatus;
using std::string;

namespace {

constexpr char kPort[] = "port0";

bool readPort(PortStatus* port) {
    // Extcon indices depend on probe order. Match the PM660 cable pair.
    DIR* dir = opendir("/sys/class/extcon");
    if (!dir) return false;
    int host = -1, device = -1;
    while (auto* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') continue;
        std::ifstream file(string("/sys/class/extcon/") + entry->d_name + "/state");
        host = device = -1;
        for (string line; std::getline(file, line);) {
            if (line == "USB=1" || line == "USB=0") device = line.back() - '0';
            if (line == "USB-HOST=1" || line == "USB-HOST=0") host = line.back() - '0';
        }
        if (host >= 0 && device >= 0) break;
    }
    closedir(dir);
    if (host < 0 || device < 0 || (host && device)) return false;
    int vbus = 0;
    if (!host && !device && !(std::ifstream("/sys/class/power_supply/usb/present") >> vbus))
        return false;

    port->portName = kPort;
    port->supportedModes = {PortMode::DRP};
    port->supportedContaminantProtectionModes = {ContaminantProtectionMode::NONE};
    port->usbDataStatus = {UsbDataStatus::ENABLED};
    if (host) {
        port->currentMode = PortMode::DFP;
        port->currentDataRole = PortDataRole::HOST;
        port->currentPowerRole = PortPowerRole::SOURCE;
    } else if (device || vbus) {
        port->currentMode = PortMode::UFP;
        port->currentDataRole = device ? PortDataRole::DEVICE : PortDataRole::NONE;
        port->currentPowerRole = PortPowerRole::SINK;
    }
    return true;
}

class Usb final : public BnUsb {
  public:
    ScopedAStatus setCallback(const std::shared_ptr<IUsbCallback>& cb) override {
        std::lock_guard lock(mutex_);
        callback_ = cb;
        return ScopedAStatus::ok();
    }

    void notify(const int64_t* transaction = nullptr) {
        auto cb = callback();
        if (!cb) return;
        std::vector<PortStatus> ports(1);
        if (!readPort(&ports.front())) ports.clear();
        auto status = ports.empty() ? Status::ERROR : Status::SUCCESS;
        check(cb->notifyPortStatusChange(ports, status));
        if (transaction) check(cb->notifyQueryPortStatus(kPort, status, *transaction));
    }

    ScopedAStatus queryPortStatus(int64_t id) override {
        notify(&id);
        return ScopedAStatus::ok();
    }

    ScopedAStatus queryStaticPortInformation(const string& name, int64_t id) override {
        StaticPortInformation info;
        info.portName = kPort;
        info.sysfsPath = "/sys/class/power_supply/usb";
        info.connectorType = ConnectorType::OTHER;  // Micro-USB
        info.capabilities = {Capability::HOST_MODE, Capability::DEVICE_MODE};
        info.powerRolesSupported = {PortPowerRole::NONE, PortPowerRole::SOURCE, PortPowerRole::SINK};
        info.dataRolesSupported = {PortDataRole::NONE, PortDataRole::HOST, PortDataRole::DEVICE};
        auto status = name == kPort ? Status::SUCCESS : Status::INVALID_ARGUMENT;
        if (auto cb = callback()) check(cb->notifyQueryStaticPortInformation(name, info, status, id));
        return ScopedAStatus::ok();
    }

    // ID and VBUS determine the role. Never override the VOOC sink interlock.
    ScopedAStatus switchRole(const string& name, const PortRole& role, int64_t id) override {
        auto status = name == kPort ? kUnsupported : Status::ERROR;
        if (auto cb = callback()) check(cb->notifyRoleSwitchStatus(name, role, status, id));
        return ScopedAStatus::ok();
    }

    ScopedAStatus enableUsbData(const string& name, bool enable, int64_t id) override {
        if (auto cb = callback()) check(cb->notifyEnableUsbDataStatus(name, enable, kUnsupported, id));
        return ScopedAStatus::ok();
    }

    ScopedAStatus enableUsbDataWhileDocked(const string& name, int64_t id) override {
        if (auto cb = callback()) check(cb->notifyEnableUsbDataWhileDockedStatus(name, kUnsupported, id));
        return ScopedAStatus::ok();
    }

    ScopedAStatus enableContaminantPresenceDetection(const string& name, bool enable,
                                                     int64_t id) override {
        if (auto cb = callback()) check(cb->notifyContaminantEnabledStatus(name, enable, kUnsupported, id));
        return ScopedAStatus::ok();
    }

    ScopedAStatus limitPowerTransfer(const string& name, bool limit, int64_t id) override {
        if (auto cb = callback()) check(cb->notifyLimitPowerTransferStatus(name, limit, kUnsupported, id));
        return ScopedAStatus::ok();
    }

    ScopedAStatus resetUsbPort(const string& name, int64_t id) override {
        if (auto cb = callback()) check(cb->notifyResetUsbPortStatus(name, kUnsupported, id));
        return ScopedAStatus::ok();
    }

  private:
    static constexpr Status kUnsupported = Status::NOT_SUPPORTED;

    static void check(const ScopedAStatus& status) {
        if (!status.isOk())
            __android_log_print(ANDROID_LOG_WARN, "UsbPort", "%s", status.getDescription().c_str());
    }

    std::shared_ptr<IUsbCallback> callback() {
        std::lock_guard lock(mutex_);
        return callback_;
    }

    std::mutex mutex_;
    std::shared_ptr<IUsbCallback> callback_;
};

}  // namespace

int main() {
    int fd = uevent_open_socket(64 * 1024, true);
    if (fd < 0) return 1;

    auto service = ndk::SharedRefBase::make<Usb>();
    const string instance = string(Usb::descriptor) + "/default";
    if (AServiceManager_addService(service->asBinder().get(), instance.c_str()) != STATUS_OK)
        return 1;
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();
    for (;;) {
        char msg[4096];
        ssize_t len = uevent_kernel_multicast_recv(fd, msg, sizeof(msg));
        if (len < 0) {
            // libcutils drops non-kernel events with EIO.
            if (errno == EINTR || errno == EIO) continue;
            if (errno != ENOBUFS) return 1;
        } else {
            string event(msg, len);
            constexpr char usb[] = "POWER_SUPPLY_NAME=usb";
            if (event.find("SUBSYSTEM=extcon") == string::npos &&
                event.find(usb, 0, sizeof(usb)) == string::npos) continue;
        }
        service->notify();
    }
}
