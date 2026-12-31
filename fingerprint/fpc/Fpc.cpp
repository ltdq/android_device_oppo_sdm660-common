// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "FingerprintFpc"
#include "Protocol.h"
#include "../Backend.h"
#include "../Qsee.h"

#include <fcntl.h>
#include <hardware/fingerprint.h>
#include <linux/uinput.h>
#include <log/log.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <thread>

namespace oppo::fingerprint {
namespace {
using android::base::unique_fd;
using namespace fpc;
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
constexpr auto kForever = Deadline::max();
constexpr uint32_t kMaxFingers = 5;

int writeNode(int dir, const char* name, char value) {
    unique_fd fd(openat(dir, name, O_WRONLY | O_CLOEXEC));
    if (fd < 0) return -errno;
    return TEMP_FAILURE_RETRY(write(fd.get(), &value, 1)) == 1 ? 0 : -EIO;
}

class Fpc final : public Backend {
  public:
    Fpc(Listener& listener, const Settings& settings) : listener_(listener), settings_(settings) {}
    ~Fpc() override {
        stop();
        if (input_ >= 0) ioctl(input_.get(), UI_DEV_DESTROY);
    }

    bool start() {
        sys_.reset(::open("/sys/devices/platform/soc/soc:fpc_fpc1020",
                          O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        cancel_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
        if (sys_ < 0 || cancel_ < 0 || writeNode(sys_.get(), "irq_enable", '0')) return false;
        if (ta_.start(settings_.app, 128) || buffer_.allocate(sizeof(Message))) return false;
        msg_ = new (buffer_.data()) Message{};
        if (command(kSleep) || provision()) return false;
        if (command(kSetThreshold, settings_.threshold))
            ALOGW("TA kept the default detection threshold");
        if (!settings_.detectCount && command(kSetCount))
            ALOGW("TA kept the default detection count");
        if (isFront() && !createInput()) return false;
        resume();
        return true;
    }

    bool isGoodix() const override { return false; }
    bool isFront() const override { return settings_.front; }

    int setActiveGroup(uint32_t gid, const char* path) override {
        if (!path || !*path || gid == UINT32_MAX) return -EINVAL;
        Pause pause(*this);
        active_ = false;
        database_ = std::string(path) + "/user.db";
        gid_ = gid;
        return load();
    }

    uint64_t preEnroll() override {
        Pause pause(*this);
        uint64_t value = 0;
        return active_ && !challenge(kNewChallenge, &value) ? value : 0;
    }

    int postEnroll() override {
        Pause pause(*this);
        uint64_t unused = 0;
        return challenge(kNewChallenge, &unused);
    }

    uint64_t getAuthenticatorId() override {
        Pause pause(*this);
        uint64_t id = 0;
        if (active_ && !command(kGetDbId)) memcpy(&id, msg_->data, sizeof(id));
        return id;
    }

    int enumerate(uint32_t gid, std::vector<int32_t>* ids) override {
        Pause pause(*this);
        if (!ids || !active_ || gid != gid_) return -EINVAL;
        int rc = command(kGetIds, kMaxFingers);
        if (rc) return rc;
        if (msg_->value > kMaxFingers) return -EPROTO;
        ids->clear();
        for (uint32_t i = 0; i < msg_->value; ++i) {
            int32_t id;
            memcpy(&id, msg_->data + i * sizeof(id), sizeof(id));
            if (!id || std::find(ids->begin(), ids->end(), id) != ids->end()) return -EPROTO;
            ids->push_back(id);
        }
        return 0;
    }

    int remove(uint32_t gid, uint32_t fid) override {
        Pause pause(*this);
        if (!active_ || gid != gid_ || !fid) return -EINVAL;
        int rc = command(kDelete, fid);
        if (!rc) rc = store();
        if (!rc) listener_.onRemoved(gid, fid, 0);
        return rc;
    }

    int enroll(const Token& token, uint32_t gid, uint32_t timeoutSec) override {
        stop();
        if (!active_ || gid != gid_ || !timeoutSec) {
            resume();
            return -EINVAL;
        }
        int rc = command(kAuthorize, token.size(), token.data());
        clearMemory(msg_->data, token.size());
        if (!rc) rc = command(kBegin);
        if (rc) {
            resume();
            return rc;
        }
        worker_ = std::thread([this, timeoutSec] {
            int result = enrollLoop(Clock::now() + std::chrono::seconds(timeoutSec));
            if (result) command(kCancel);
            finish(result);
        });
        return 0;
    }

    int authenticate(uint64_t operationId, uint32_t gid) override {
        stop();
        if (!active_ || gid != gid_ || challenge(kSetChallenge, &operationId)) {
            resume();
            return -EINVAL;
        }
        worker_ = std::thread([this] { finish(authenticateLoop()); });
        return 0;
    }

    void setDisplayOff(bool off) override { displayOff_ = off; }
    bool supportsDetection() const override { return true; }

    int detectInteraction() override {
        stop();
        worker_ = std::thread([this] {
            // Capture only. Never match a template or modify lockout here.
            int rc = capture(kForever);
            if (!rc) listener_.onInteraction();
            finish(rc);
        });
        return 0;
    }

    int cancel() override {
        stop();
        resume();
        return 0;
    }

  private:
    // One owner of the shared page at a time. Join the IRQ worker before
    // touching the database or issuing any synchronous command.
    class Pause {
      public:
        explicit Pause(Fpc& device) : device_(device) { device_.stop(); }
        ~Pause() { device_.resume(); }

      private:
        Fpc& device_;
    };

    void stop() {
        if (!worker_.joinable()) return;
        TEMP_FAILURE_RETRY(eventfd_write(cancel_.get(), 1));
        worker_.join();
        eventfd_t signal;
        TEMP_FAILURE_RETRY(eventfd_read(cancel_.get(), &signal));
    }

    void resume() {
        if (isFront()) worker_ = std::thread([this] { navigation(); });
    }

    void finish(int rc) {
        command(kSleep);
        if (rc && rc != -ECANCELED) {
            ALOGE("Capture failed (%d)", rc);
            listener_.onError(rc == -ETIMEDOUT ? FINGERPRINT_ERROR_TIMEOUT
                              : rc == -ENOSPC  ? FINGERPRINT_ERROR_NO_SPACE
                                               : FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
        }
        if (isFront()) navigation();
    }

    int transfer() {
        Transfer request{static_cast<uint32_t>(buffer_.size()), 0};
        int32_t reply = -1;
        if (writeNode(sys_.get(), "wakelock_enable", '2')) return -EIO;
        int rc = ta_.sendModified(&request, sizeof(request), &reply, sizeof(reply), buffer_.fd(),
                                  offsetof(Transfer, address));
        writeNode(sys_.get(), "wakelock_enable", '3');
        return rc || reply ? -EIO : 0;
    }

    int command(Command cmd, uint32_t value = 0, const void* data = nullptr) {
        if (data && value > sizeof(msg_->data)) return -EMSGSIZE;
        *msg_ = {};
        msg_->command = cmd;
        msg_->value = value;
        if (data) memcpy(msg_->data, data, value);
        int rc = transfer();
        if (!rc && cmd.group == 10 && msg_->result == -12) {
            // A sensor wake-up can take a second transaction.
            usleep(10000);
            rc = transfer();
        }
        return rc ? rc : msg_->result;
    }

    int challenge(Command cmd, uint64_t* value) {
        // Challenge messages put the 64-bit challenge ahead of the status.
        Challenge packet{cmd, *value, 0};
        memcpy(buffer_.data(), &packet, sizeof(packet));
        int rc = transfer();
        if (rc) return rc;
        memcpy(&packet, buffer_.data(), sizeof(packet));
        *value = packet.challenge;
        return packet.result;
    }

    int provision() {
        std::array<uint8_t, 960> envelope{};
        int rc = keymasterEnvelope(envelope.data(), envelope.size());
        if (!rc) {
            EnvelopeHeader header;
            memcpy(&header, envelope.data(), sizeof(header));
            rc = command(kProvision, header.length, envelope.data() + header.offset);
            clearMemory(msg_->data, sizeof(msg_->data));
        }
        clearMemory(envelope.data(), envelope.size());
        return rc;
    }

    int load() {
        active_ = false;
        struct stat st{};
        int rc;
        if (lstat(database_.c_str(), &st) == 0) {
            if (!S_ISREG(st.st_mode)) return -EINVAL;
            rc = st.st_size ? command(kLoad, database_.size() + 1, database_.c_str())
                            : command(kEmpty);
        } else {
            if (errno != ENOENT) return -errno;
            rc = command(kEmpty);
        }
        if (!rc) rc = command(kSetGroup, gid_);
        active_ = !rc;
        return rc;
    }

    int store() {
        // The TA writes a sealed database through the QSEE file listener.
        // Publish it only after a successful command and a complete write.
        const std::string temp = database_ + ".bak";
        if (unlink(temp.c_str()) < 0 && errno != ENOENT) {
            int rc = -errno;
            load();
            return rc;
        }
        int rc = command(kStore, temp.size() + 1, temp.c_str());
        struct stat st{};
        if (!rc && (lstat(temp.c_str(), &st) || !S_ISREG(st.st_mode) || !st.st_size)) rc = -EIO;
        if (!rc && rename(temp.c_str(), database_.c_str())) rc = -errno;
        if (rc) {
            unlink(temp.c_str());
            load();
        }
        return rc;
    }

    // Keep the cancel fd readable until stop() has joined this thread.
    int wait(Deadline end, int irq = -1, int delayMs = -1) const {
        pollfd fds[] = {{cancel_.get(), POLLIN, 0}, {irq, POLLPRI, 0}};
        for (;;) {
            int timeout = delayMs;
            if (end != kForever) {
                auto left =
                    std::chrono::ceil<std::chrono::milliseconds>(end - Clock::now()).count();
                if (left <= 0) return -ETIMEDOUT;
                if (timeout < 0 || left < timeout) timeout = left;
            }
            int rc = poll(fds, 2, timeout);
            if (rc < 0 && errno == EINTR) continue;
            if (rc < 0) return -errno;
            if (fds[0].revents) return -ECANCELED;
            if (Clock::now() >= end) return -ETIMEDOUT;
            if (irq >= 0 && !(fds[1].revents & POLLPRI)) return -EIO;
            return 0;
        }
    }

    int waitIrq(Deadline end) const {
        unique_fd irq(openat(sys_.get(), "irq", O_RDONLY | O_NONBLOCK | O_CLOEXEC));
        if (irq < 0) return -errno;
        if (writeNode(sys_.get(), "irq_enable", '1')) return -EIO;
        int rc = 0;
        do {
            char level;
            if (TEMP_FAILURE_RETRY(pread(irq.get(), &level, 1, 0)) != 1) {
                rc = -EIO;
                break;
            }
            if (level == '1') break;
            rc = wait(end, irq.get());
        } while (!rc);
        if (writeNode(sys_.get(), "irq_enable", '0')) return -EIO;
        return rc ? rc : wait(end, -1, 0);
    }

    int waitUp(Deadline end) {
        if (settings_.releaseIrq) {
            int rc = command(kArmUp);
            if (rc) return rc;
            rc = waitIrq(end);
            command(kCheckUp);  // Clear the latched interrupt.
            return rc;
        }
        if (writeNode(sys_.get(), "wakelock_enable", '1')) return -EIO;
        int rc;
        while (!(rc = command(kCheckUp))) {
            rc = wait(end, -1, 20);
            if (rc) break;
        }
        writeNode(sys_.get(), "wakelock_enable", '0');
        return rc < 0 ? rc : 0;
    }

    // Some front panels can distinguish pocket contact while the screen
    // is off. Give the touch controller time to sample during capture.
    bool protectedTouch() const {
        for (int i = 0; i < 25 && displayOff_; ++i) {
            unique_fd result(
                ::open("/proc/touchpanel/finger_protect_result", O_RDONLY | O_CLOEXEC));
            char state;
            if (result < 0 || TEMP_FAILURE_RETRY(read(result.get(), &state, 1)) != 1) return false;
            if (state != '2') return state == '1';
            if (wait(kForever, -1, 10)) return false;
        }
        return false;
    }

    int capture(Deadline end, bool authenticating = false) {
        for (;;) {
            int rc = wait(end, -1, 0);
            if (!rc) rc = command(kArmDown);
            if (!rc) rc = waitIrq(end);
            if (rc) return rc;
            rc = command(kCheckDown);
            if (rc < 0) return rc;
            if (rc) continue;
            bool checkPanel = authenticating && isFront() && displayOff_ &&
                              !writeNode(AT_FDCWD, "/proc/touchpanel/finger_protect_trigger", '1');
            rc = command(kCapture);
            if (rc == 0 && checkPanel && protectedTouch()) {
                rc = waitUp(end);
                if (rc) return rc;
                continue;
            }
            if (rc != 1) return rc;
            listener_.onAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
            command(kSleep);
            if (authenticating && (rc = waitUp(end))) return rc;
        }
    }

    int enrollLoop(Deadline end) {
        for (;;) {
            int rc = capture(end);
            if (rc) return rc;
            rc = command(kEnroll);
            if (rc == -5) return -ENOSPC;
            if (rc < 0) return rc;
            if (!rc) {
                if (command(kEnd) || !msg_->value) return -EIO;
                const uint32_t fid = msg_->value;
                if (store()) return -EIO;
                listener_.onAcquired(FINGERPRINT_ACQUIRED_GOOD);
                listener_.onEnrollResult(gid_, fid, 0);
                return 0;
            }
            if (rc == 2) return -EIO;
            switch (rc) {
                case 1:
                    listener_.onAcquired(FINGERPRINT_ACQUIRED_GOOD);
                    break;
                case 3:
                    listener_.onAcquired(FINGERPRINT_ACQUIRED_VENDOR_BASE + 2);
                    break;
                case 4:
                    listener_.onAcquired(FINGERPRINT_ACQUIRED_PARTIAL);
                    break;
                case 5:
                    listener_.onAcquired(FINGERPRINT_ACQUIRED_VENDOR_BASE + 1);
                    break;
                case 6:
                    listener_.onAcquired(FINGERPRINT_ACQUIRED_IMAGER_DIRTY);
                    break;
                default:
                    return -EPROTO;
            }
            if (rc == 1 && msg_->value) listener_.onEnrollResult(gid_, 0, msg_->value);
            rc = waitUp(end);
            if (rc) return rc;
        }
    }

    int authenticateLoop() {
        for (;;) {
            int rc = waitUp(kForever);
            if (!rc) rc = capture(kForever, true);
            if (rc) return rc;
            if (command(kIdentify)) return -EIO;
            const uint32_t fid = msg_->value;
            if (command(kUpdate)) return -EIO;
            const bool changed = msg_->value;
            Token token{};
            if (fid) {
                if (command(kGetToken, token.size()) || msg_->value != token.size()) return -EIO;
                memcpy(token.data(), msg_->data, token.size());
                clearMemory(msg_->data, token.size());
            }
            if (changed && store()) return -EIO;
            listener_.onAcquired(FINGERPRINT_ACQUIRED_GOOD);
            listener_.onAuthenticated(gid_, fid, token);
            clearMemory(token.data(), token.size());
            if (fid) return 0;
        }
    }

    bool createInput() {
        input_.reset(::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC));
        if (input_ < 0 || ioctl(input_.get(), UI_SET_EVBIT, EV_KEY) ||
            ioctl(input_.get(), UI_SET_KEYBIT, KEY_HOMEPAGE))
            return false;
        uinput_user_dev device{};
        strcpy(device.name, "uinput-fpc");
        device.id.bustype = BUS_VIRTUAL;
        return TEMP_FAILURE_RETRY(write(input_.get(), &device, sizeof(device))) ==
                   static_cast<ssize_t>(sizeof(device)) &&
               ioctl(input_.get(), UI_DEV_CREATE) == 0;
    }

    void reportKey(bool down) const {
        input_event events[2]{};
        events[0].type = EV_KEY;
        events[0].code = KEY_HOMEPAGE;
        events[0].value = down;
        events[1].type = EV_SYN;
        events[1].code = SYN_REPORT;
        if (TEMP_FAILURE_RETRY(write(input_.get(), events, sizeof(events))) !=
            static_cast<ssize_t>(sizeof(events)))
            ALOGW("Failed to report home key");
    }

    void navigation() {
        // Only the front FPC doubles as a Home key. Never deliver a key
        // from an enrollment or authentication touch.
        if (wait(kForever, -1, 0) || waitUp(kForever) || command(kNavStart)) return;
        while (!wait(kForever, -1, 0) && !command(kNavDown) && !waitIrq(kForever)) {
            reportKey(true);
            int rc = waitUp(kForever);
            reportKey(false);
            if (rc) break;
        }
        command(kNavEnd);
    }

    Listener& listener_;
    const Settings& settings_;
    Qsee ta_;
    IonBuffer buffer_;
    Message* msg_ = nullptr;
    unique_fd sys_, cancel_, input_;
    std::thread worker_;
    std::string database_;
    uint32_t gid_ = 0;
    bool active_ = false;
    std::atomic<bool> displayOff_{false};
};
}  // namespace

Backend* openFpc(Backend::Listener& listener, const std::string& sensor) {
    for (const auto& settings : fpc::kReaders) {
        if (sensor != settings.id) continue;
        auto device = std::make_unique<Fpc>(listener, settings);
        if (device->start()) return device.release();
        ALOGE("Cannot initialize %s", settings.id);
        return nullptr;
    }
    ALOGE("Unsupported fingerprint sensor");
    return nullptr;
}
}  // namespace oppo::fingerprint
