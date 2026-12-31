// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "FingerprintGoodix"

#include "Protocol.h"
#include "../Qsee.h"

#include <android-base/unique_fd.h>
#include <endian.h>
#include <fcntl.h>
#include <hardware/fingerprint.h>
#include <linux/netlink.h>
#include <log/log.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <type_traits>

namespace oppo::fingerprint {
namespace {
using namespace goodix;
using android::base::unique_fd;

// drivers/input/misc/oppo_fp_drivers/goodix_fp/gf_spi.h. SPI is owned by TZ.
constexpr auto kInit = _IOR('g', 0, uint8_t);
constexpr auto kReset = _IO('g', 2);
constexpr auto kEnableIrq = _IO('g', 3);
constexpr auto kDisableIrq = _IO('g', 4);
constexpr auto kPowerOn = _IO('g', 7);
constexpr auto kFirmwareInfo = _IOR('g', 11, uint8_t);
constexpr auto kWake = _IO('g', 18);
constexpr auto kRelax = _IO('g', 19);
constexpr uint8_t kIrq = 1;

enum Error {
    NoSpace = 0x3ec,
    TooManyFingers = 0x3ed,
    NoMatch = 0x3ee,
    Timeout = 0x3f0,
    Partial = 0x3f3,
    Dirty = 0x3f4,
    DuplicateFinger = 0x3f5,
    InvalidData = 0x3fe,
    CrcError = 0x402,
    DuplicateArea = 0x415,
    TaDead = 0x419,
    InvalidPress = 0x41c,
    BioAssayFailed = 0x41e,
    InvalidBase = 0x422,
    BadFrame = 0x424,
    BrokenSensor = 0x425,
    SensorUnavailable = 0x426,
    Retry = 0x428,
    TooFast = 0x446,
    DirtyFinger = 0x448,
    DamagedCover = 0x44a,
    LowQuality = 0x44b,
    EnrollTimeout = 0x44c,
};

enum class Scan { Idle, Enrolling, Authenticating };

bool setTimer(int fd, uint32_t seconds, bool periodic = false) {
    itimerspec timeout{};
    timeout.it_value.tv_sec = seconds;
    if (periodic) timeout.it_interval = timeout.it_value;
    return timerfd_settime(fd, 0, &timeout, nullptr) == 0;
}

bool expired(int fd) {
    uint64_t ticks;
    return TEMP_FAILURE_RETRY(read(fd, &ticks, sizeof(ticks))) ==
           static_cast<ssize_t>(sizeof(ticks));
}

uint64_t localTimeMs() {
    timespec now{};
    tm local{};
    clock_gettime(CLOCK_REALTIME, &now);
    localtime_r(&now.tv_sec, &local);
    return ((local.tm_hour * 60 + local.tm_min) * 60 + local.tm_sec) * 1000 + now.tv_nsec / 1000000;
}

class Goodix final : public Backend {
  public:
    explicit Goodix(Listener& listener) : listener_(listener) {}
    ~Goodix() override {
        if (worker_.joinable()) {
            TEMP_FAILURE_RETRY(eventfd_write(stop_.get(), 1));
            worker_.join();
            running_ = false;
        }
        if (initialized_) {
            control(kDisableIrq);
            Header close{};
            invoke(Command::Close, close);
        }
    }

    bool start(const char* app) {
        device_.reset(::open("/dev/goodix_fp", O_RDWR | O_CLOEXEC));
        uint8_t firmware = 0;
        if (device_ < 0 || !control(kPowerOn) || !control(kFirmwareInfo, &firmware) ||
            (!firmware && !control(kReset)))
            return false;

        if (shared_.allocate(sizeof(Interrupt)) || ta_.start(app, 4096)) return false;
        constexpr size_t kEnvelopeSize = 256;
        int provision = keymasterEnvelope(shared_.data(), kEnvelopeSize);
        if (!provision) provision = transfer(Command::Provision, kEnvelopeSize);
        clearMemory(shared_.data(), kEnvelopeSize);
        if (provision) {
            ALOGE("Cannot provision the fingerprint TA (%d)", provision);
            return false;
        }
        if (invoke(Command::Configuration, config_)) return false;
        if (config_.series > Series::MilanHv || !config_.slots || config_.slots > kSlots) {
            ALOGE("Invalid sensor configuration");
            return false;
        }

        Init init{};
        init.firmware = firmware;
        if (invoke(Command::Init, init)) return false;
        initialized_ = true;
        periodicEsd_ = init.periodicEsd != 0;
        if (config_.series == Series::OswegoM && simple(Command::DownloadConfiguration))
            return false;
        if (!registerEvents()) {
            ALOGE("Cannot register for sensor events: %s", strerror(errno));
            return false;
        }

        // Milan F requires its final configuration to complete with the IRQ masked.
        const bool mask = config_.series == Series::MilanF;
        if (mask && !control(kDisableIrq)) return false;
        Control finish{};
        if (invoke(Command::InitFinished, finish) || (mask && !control(kEnableIrq))) return false;
        running_ = true;
        worker_ = std::thread(&Goodix::run, this);
        return true;
    }

    bool isGoodix() const override { return true; }
    bool isFront() const override { return false; }

    int setActiveGroup(uint32_t gid, const char* path) override {
        std::lock_guard lock(mutex_);
        if (scan_ != Scan::Idle || !path || !*path || gid == UINT32_MAX) return -EINVAL;
        Group request{};
        const size_t length = strlen(path);
        if (length >= sizeof(request.path) - 1) return -ENAMETOOLONG;
        request.gid = gid;
        memcpy(request.path, path, length);
        if (path[length - 1] != '/') request.path[length] = '/';
        gid_ = UINT32_MAX;
        const int rc = invoke(Command::SetActiveGroup, request);
        if (!rc) gid_ = gid;
        return rc;
    }

    uint64_t preEnroll() override {
        std::lock_guard lock(mutex_);
        Identifier challenge{};
        return invoke(Command::PreEnroll, challenge) ? 0 : challenge.value;
    }

    int enroll(const Token& token, uint32_t gid, uint32_t timeoutSec) override {
        std::lock_guard lock(mutex_);
        if (!ready(gid) || !timeoutSec) return -EINVAL;
        Enroll request{};
        request.gid = gid;
        request.hat = token;
        const int rc = invoke(Command::Enroll, request);
        clearMemory(&request, sizeof(request));
        if (rc) {
            if (rc == EnrollTimeout || rc == Timeout) {
                scan_ = Scan::Enrolling;
                fail(FINGERPRINT_ERROR_TIMEOUT);
                return 0;
            }
            if (rc == TooManyFingers || rc == NoSpace) {
                listener_.onError(FINGERPRINT_ERROR_NO_SPACE);
                return 0;
            }
            return rc;
        }
        scan_ = Scan::Enrolling;
        invalidPresses_ = brokenFrames_ = 0;
        enrollTimeout_ = timeoutSec;
        if (!setTimer(enrollment_.get(), timeoutSec)) fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
        return 0;
    }

    int postEnroll() override {
        std::lock_guard lock(mutex_);
        return simple(Command::PostEnroll);
    }

    uint64_t getAuthenticatorId() override {
        std::lock_guard lock(mutex_);
        Identifier id{};
        return invoke(Command::AuthenticatorId, id) ? 0 : id.value;
    }

    int authenticate(uint64_t operationId, uint32_t gid) override {
        std::lock_guard lock(mutex_);
        if (!ready(gid)) return -EINVAL;
        Authenticate request{};
        request.gid = gid;
        request.operationId = operationId;
        request.flags = 1;
        const int rc = invoke(Command::Authenticate, request);
        if (!rc) {
            scan_ = Scan::Authenticating;
            brokenFrames_ = 0;
        }
        return rc;
    }

    int cancel() override {
        std::lock_guard lock(mutex_);
        return stopScan();
    }

    int enumerate(uint32_t gid, std::vector<int32_t>* ids) override {
        std::lock_guard lock(mutex_);
        if (!ready(gid) || !ids) return -EINVAL;
        Enumerate list{};
        const int rc = invoke(Command::Enumerate, list);
        if (rc) return rc;
        std::vector<int32_t> found;
        for (size_t i = 0; i < config_.slots; i++) {
            const auto id = static_cast<int32_t>(list.ids[i]);
            if (!id || list.groups[i] != gid) continue;
            if (std::find(found.begin(), found.end(), id) != found.end()) return -EIO;
            found.push_back(id);
        }
        ids->swap(found);
        return 0;
    }

    int remove(uint32_t gid, uint32_t fid) override {
        std::lock_guard lock(mutex_);
        if (!ready(gid) || !fid) return -EINVAL;
        Remove request{};
        request.finger = {gid, fid};
        const int rc = invoke(Command::Remove, request);
        if (rc) return rc;
        for (size_t i = 0; i < kSlots; i++) {
            if (request.ids[i] == fid && request.groups[i] == gid) {
                listener_.onRemoved(gid, fid, 0);
                return 0;
            }
        }
        return -ENOENT;
    }

  private:
    bool control(unsigned long op, void* data = nullptr) {
        if (TEMP_FAILURE_RETRY(ioctl(device_.get(), op, data)) == 0) return true;
        ALOGE("Goodix ioctl %#lx: %s", op, strerror(errno));
        return false;
    }

    bool ready(uint32_t gid) const {
        return gid != UINT32_MAX && gid == gid_ && scan_ == Scan::Idle;
    }

    bool needsFinish() const {
        return config_.series == Series::MilanF || config_.series == Series::MilanHv;
    }

    int stopScan() {
        if (scan_ == Scan::Idle) return 0;
        scan_ = Scan::Idle;
        setTimer(enrollment_.get(), 0);
        Control cancel{};
        return invoke(Command::Cancel, cancel);
    }

    void fail(int32_t code) {
        if (scan_ == Scan::Idle) return;
        if (stopScan()) {
            ALOGE("Cannot stop the active scan");
            std::_Exit(EXIT_FAILURE);
        }
        listener_.onError(code);
    }

    // The Binder queue and IRQ thread hold the same mutex during a transaction,
    // including every follow-up phase. Do not reuse a canceled scan's result.
    int transfer(Command command, uint32_t length) {
        const uint32_t group = command == Command::Provision ? 2 : 1;
        Request request{++sequence_, group, localTimeMs(), static_cast<uint32_t>(command), 0,
                        length,      0};
        Response response{};
        if (!control(kWake)) return -EIO;
        const int rc = ta_.sendModified(&request, sizeof(request), &response, sizeof(response),
                                        shared_.fd(), offsetof(Request, buffer));
        control(kRelax);
        if (rc || response.transportError || response.result == TaDead) {
            ALOGE("Goodix TA communication failed for command %u", request.command);
            if (running_) std::_Exit(EXIT_FAILURE);
            return -EIO;
        }
        return response.result;
    }

    template <typename T>
    int invoke(Command command, T& packet) {
        static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(Interrupt));
        if constexpr (!std::is_same_v<T, Interrupt>)
            memcpy(shared_.data(), &packet, sizeof(packet));
        const int rc = transfer(command, sizeof(packet));
        if constexpr (!std::is_same_v<T, Interrupt>) {
            memcpy(&packet, shared_.data(), sizeof(packet));
            clearMemory(shared_.data(), sizeof(packet));
        }
        if (rc < 0) return rc;
        Header header;
        memcpy(&header, &packet, sizeof(header));
        if (header.reset && !control(kReset)) return -EIO;
        if (!needsFinish() && esd_ >= 0 && command != Command::Close) {
            const bool monitor = header.mode != 2 && header.mode != 3 &&
                                 !(config_.series == Series::OswegoM && header.mode == 6);
            if (monitor != monitor_) {
                if (!setTimer(esd_.get(), monitor ? 2 : 0, periodicEsd_)) return -EIO;
                monitor_ = monitor;
            }
        }
        if (rc && command != Command::Interrupt)
            ALOGE("Command %u returned %d", static_cast<uint32_t>(command), rc);
        return rc;
    }

    int simple(Command command) {
        Header packet{};
        return invoke(command, packet);
    }

    bool registerEvents();
    void run();
    void checkEsd();
    void interrupt();
    int capture(Interrupt& irq);
    void processImage(int result, const Interrupt& irq);
    void enrollProgress(Finger finger, int16_t remaining);
    void matched(const Interrupt& irq);

    Listener& listener_;
    unique_fd device_, events_, stop_, enrollment_, esd_;
    Qsee ta_;
    IonBuffer shared_;
    Configuration config_{};
    std::mutex mutex_;
    std::thread worker_;
    uint32_t sequence_ = 0;
    uint32_t gid_ = UINT32_MAX;
    Scan scan_ = Scan::Idle;
    uint32_t enrollTimeout_ = 0;
    uint32_t brokenFrames_ = 0;
    uint32_t invalidPresses_ = 0;
    bool running_ = false;
    bool initialized_ = false;
    bool periodicEsd_ = false;
    bool monitor_ = false;
};

bool Goodix::registerEvents() {
    uint8_t protocol = 0;
    if (!control(kInit, &protocol) || !protocol) return false;
    events_.reset(socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, protocol));
    stop_.reset(eventfd(0, EFD_CLOEXEC));
    enrollment_.reset(timerfd_create(CLOCK_BOOTTIME, TFD_NONBLOCK | TFD_CLOEXEC));
    esd_.reset(timerfd_create(CLOCK_BOOTTIME, TFD_NONBLOCK | TFD_CLOEXEC));
    if (events_ < 0 || stop_ < 0 || enrollment_ < 0 || esd_ < 0) return false;

    sockaddr_nl local{};
    local.nl_family = AF_NETLINK;
    local.nl_pid = getpid();
    if (bind(events_.get(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) < 0)
        return false;

    // gf_netlink.c learns the destination port from a valid netlink message.
    sockaddr_nl kernel{};
    kernel.nl_family = AF_NETLINK;
    nlmsghdr registration{};
    registration.nlmsg_len = sizeof(registration);
    registration.nlmsg_pid = local.nl_pid;
    return TEMP_FAILURE_RETRY(sendto(events_.get(), &registration, sizeof(registration), 0,
                                     reinterpret_cast<const sockaddr*>(&kernel), sizeof(kernel))) ==
           static_cast<ssize_t>(sizeof(registration));
}

void Goodix::run() {
    pollfd fds[] = {{stop_.get(), POLLIN, 0},
                    {enrollment_.get(), POLLIN, 0},
                    {esd_.get(), POLLIN, 0},
                    {events_.get(), POLLIN, 0}};
    while (TEMP_FAILURE_RETRY(poll(fds, std::size(fds), -1)) > 0) {
        if (fds[0].revents & POLLIN) return;
        if (std::any_of(std::begin(fds), std::end(fds),
                        [](const auto& fd) { return fd.revents & (POLLERR | POLLHUP | POLLNVAL); }))
            break;
        std::lock_guard lock(mutex_);
        // A cancellation may already have disarmed the timer since poll().
        if ((fds[1].revents & POLLIN) && expired(enrollment_.get()) && scan_ == Scan::Enrolling)
            fail(FINGERPRINT_ERROR_TIMEOUT);
        if ((fds[2].revents & POLLIN) && expired(esd_.get())) checkEsd();
        if (!(fds[3].revents & POLLIN)) continue;

        struct {
            nlmsghdr header;
            uint8_t payload[32];
        } message{};
        sockaddr_nl sender{};
        socklen_t length = sizeof(sender);
        const ssize_t bytes =
                TEMP_FAILURE_RETRY(recvfrom(events_.get(), &message, sizeof(message), MSG_TRUNC,
                                            reinterpret_cast<sockaddr*>(&sender), &length));
        if (bytes < 0) {
            if (errno == EAGAIN) continue;
            break;
        }
        if (length != sizeof(sender) || sender.nl_family != AF_NETLINK || sender.nl_pid != 0 ||
            bytes != static_cast<ssize_t>(sizeof(message)) ||
            message.header.nlmsg_len != sizeof(message))
            continue;
        // FB blank/unblank notifications share this socket. Only hardware IRQs
        // are allowed to advance a scan.
        if (message.payload[0] == kIrq) interrupt();
    }
    // An unobserved IRQ would leave an active authenticator without callbacks.
    ALOGE("Lost the Goodix event channel, restarting HAL");
    std::_Exit(EXIT_FAILURE);
}

void Goodix::checkEsd() {
    Esd result{};
    if (invoke(Command::CheckEsd, result) ||
        (result.download && simple(Command::DownloadFirmware)) ||
        (result.header.reset && config_.series == Series::OswegoM &&
         simple(Command::DownloadConfiguration))) {
        fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
    }
}

int Goodix::capture(Interrupt& irq) {
    irq.phase = 1;
    int rc = invoke(Command::Interrupt, irq);
    if (config_.series != Series::MilanHv) {
        // The controller can request two intermediate acquisition phases.
        if (!rc && irq.phase == 4) rc = invoke(Command::Interrupt, irq);
        if (!rc && irq.phase == 5) rc = invoke(Command::Interrupt, irq);
    }
    if (!rc && (irq.flags & Down)) {
        if (config_.series == Series::MilanHv) {
            if (irq.phase == 2) rc = invoke(Command::Interrupt, irq);
        } else if (config_.captureOnDown &&
                   (irq.operation == Operation::AuthenticateImage ||
                    irq.operation == Operation::AuthenticateFast ||
                    (irq.operation == Operation::Enroll && config_.series == Series::MilanF))) {
            irq.phase = 2;
            if (!control(kDisableIrq)) return -EIO;
            rc = invoke(Command::Interrupt, irq);
            if (!control(kEnableIrq)) return -EIO;
        }
    }

    // Milan F/HV can ask the host for another image before reporting a result.
    // Bound this loop so a wedged controller cannot starve cancel().
    if (needsFinish()) {
        for (int i = 0; i < 3 && rc == Retry && (irq.flags & Image); ++i) {
            irq.phase = 2;
            rc = invoke(Command::Interrupt, irq);
        }
    }
    return rc;
}

void Goodix::interrupt() {
    // Never put the large IRQ workspace on a Binder or pthread stack.
    auto& irq = *new (shared_.data()) Interrupt{};
    static_assert(sizeof(hw_auth_token_t) == sizeof(Token));
    const uint32_t type = htobe32(HW_AUTH_FINGERPRINT);
    memcpy(irq.hat.data() + offsetof(hw_auth_token_t, authenticator_type), &type, sizeof(type));
    irq.extensionSize = sizeof(irq.extension);
    const int rc = capture(irq);
    // Follow-up commands reuse the beginning of the shared buffer. Save
    // the reset flags before handing the frame to the scan state machine.
    const uint32_t flags = irq.flags;
    const bool authenticating =
            scan_ == Scan::Authenticating && (irq.operation == Operation::AuthenticateImage ||
                                              irq.operation == Operation::AuthenticateFast);
    const bool enrolling = scan_ == Scan::Enrolling && irq.operation == Operation::Enroll;
    if (rc < 0 || rc == SensorUnavailable) {
        fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
    } else if (rc == Timeout || rc == EnrollTimeout) {
        fail(FINGERPRINT_ERROR_TIMEOUT);
    } else if ((flags & Image) && (authenticating || enrolling)) {
        processImage(rc, irq);
    } else if ((flags & Up) && authenticating && !needsFinish()) {
        if (irq.tooFast)
            listener_.onAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
        else if (irq.failedOnLift && !irq.accidental)
            listener_.onAuthenticated(gid_, 0, {});
    }
    // The in/out packet is uncached dma-buf memory. Clear the workspace before
    // it can be reused for another operation or user.
    clearMemory(shared_.data(), sizeof(Interrupt));

    if (config_.series == Series::MilanA && (flags & (FirstReset | ResetFailed | EsdError))) {
        if (simple(Command::DownloadFirmware)) fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
    } else if (config_.series == Series::MilanHv) {
        if ((flags & (PowerOff | ResetFailed)) ||
            ((flags & (FirstReset | FargoError)) && !control(kReset)))
            fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
    }
}

void Goodix::processImage(int result, const Interrupt& irq) {
    const bool enrolling = scan_ == Scan::Enrolling;
    if (!result) {
        if (irq.finger.gid != gid_) return fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
        listener_.onAcquired(FINGERPRINT_ACQUIRED_GOOD);
        if (enrolling)
            enrollProgress(irq.finger, irq.remaining);
        else
            matched(irq);
        return;
    }

    if (enrolling && needsFinish() && ++invalidPresses_ >= 10)
        return fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
    switch (result) {
        case BioAssayFailed:
            if (enrolling) return fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
            listener_.onAuthenticated(gid_, 0, {});
            break;
        case NoMatch:
            if (irq.tooFast || (config_.series == Series::MilanF && irq.fastLift)) {
                listener_.onAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
            } else if (!enrolling) {
                listener_.onAcquired(irq.accidental ? FINGERPRINT_ACQUIRED_PARTIAL
                                                    : FINGERPRINT_ACQUIRED_GOOD);
                listener_.onAuthenticated(gid_, 0, {});
            }
            break;
        case Partial:
        case BadFrame:
        case InvalidPress:
        case InvalidBase:
        case CrcError:
        case DuplicateArea:
            listener_.onAcquired(FINGERPRINT_ACQUIRED_PARTIAL);
            break;
        case BrokenSensor:
            if (++brokenFrames_ >= config_.frameLimit / 2)
                return fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
            listener_.onAcquired(FINGERPRINT_ACQUIRED_PARTIAL);
            break;
        case Dirty:
        case InvalidData:
        case DirtyFinger:
        case DamagedCover:
        case LowQuality:
            listener_.onAcquired(FINGERPRINT_ACQUIRED_IMAGER_DIRTY);
            break;
        case DuplicateFinger:
            listener_.onAcquired(FINGERPRINT_ACQUIRED_VENDOR_BASE + 2);
            break;
        case TooFast:
            listener_.onAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
            break;
        case Retry:
            if (needsFinish()) fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
            break;
        case NoSpace:
        case TooManyFingers:
            fail(FINGERPRINT_ERROR_NO_SPACE);
            break;
        default:
            ALOGE("Image acquisition failed (%d)", result);
            fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
            break;
    }
}

void Goodix::enrollProgress(Finger finger, int16_t remaining) {
    if (remaining < 0) return fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
    invalidPresses_ = 0;
    if (remaining) {
        if (config_.series == Series::OswegoM && !setTimer(enrollment_.get(), enrollTimeout_))
            return fail(FINGERPRINT_ERROR_HW_UNAVAILABLE);
        listener_.onEnrollResult(gid_, 0, remaining);
        return;
    }
    if (!finger.fid) return fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
    Save save{};
    save.finger = finger;
    if (invoke(Command::Save, save)) return fail(FINGERPRINT_ERROR_NO_SPACE);
    setTimer(enrollment_.get(), 0);
    scan_ = Scan::Idle;
    listener_.onEnrollResult(gid_, finger.fid, 0);
}

void Goodix::matched(const Interrupt& irq) {
    const Finger finger = irq.finger;
    if (!finger.fid) return fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
    const bool save = irq.save;
    const bool stitch = irq.stitch;
    Token token = irq.hat;
    int rc = 0;
    if (needsFinish()) {
        FinishAuthentication finish{};
        finish.operation = irq.operation;
        finish.flags = irq.flags;
        finish.finger = finger;
        rc = invoke(Command::FinishAuthentication, finish);
    } else {
        if (save) {
            Save request{};
            request.finger = finger;
            rc = invoke(Command::Save, request);
        }
        if (!rc && stitch) {
            Stitch request{};
            request.finger = finger;
            rc = invoke(Command::UpdateStitch, request);
        }
    }
    if (rc) {
        fail(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
    } else {
        scan_ = Scan::Idle;
        listener_.onAuthenticated(gid_, finger.fid, token);
    }
    clearMemory(token.data(), token.size());
}

}  // namespace

Backend* openGoodix(Backend::Listener& listener, const std::string& sensor) {
    const char* app = nullptr;
    if (sensor == "G_3268") app = "a_goodix";
    if (sensor == "G_5288") app = "b_goodix";
    if (!app) return nullptr;
    auto backend = std::make_unique<Goodix>(listener);
    if (!backend->start(app)) {
        ALOGE("Cannot initialize %s", app);
        return nullptr;
    }
    return backend.release();
}

}  // namespace oppo::fingerprint
