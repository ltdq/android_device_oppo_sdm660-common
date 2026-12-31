// SPDX-License-Identifier: Apache-2.0
#include "Lockout.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>

namespace oppo::fingerprint {

bool Lockout::load(const std::string& directory, int64_t now) {
    path_ = directory + "/.lockout";
    state_ = {};
    const int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno == ENOENT;
    Record record;
    const auto size = TEMP_FAILURE_RETRY(read(fd, &record, sizeof(record)));
    close(fd);
    if (size != static_cast<ssize_t>(sizeof(record)) || record.version != 1 ||
        record.failures > kPermanent || record.deadline < 0)
        return false;
    if (record.deadline > now + kDurationMs) {
        record.deadline = now + kDurationMs;
        return save(record);
    }
    state_ = record;
    return true;
}

bool Lockout::save(const Record& record) {
    const std::string temp = path_ + ".tmp";
    const int fd = open(temp.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    const bool written = TEMP_FAILURE_RETRY(write(fd, &record, sizeof(record))) ==
                                 static_cast<ssize_t>(sizeof(record)) &&
                         fsync(fd) == 0;
    if (close(fd) || !written || rename(temp.c_str(), path_.c_str())) {
        unlink(temp.c_str());
        return false;
    }
    state_ = record;
    const std::string directory = path_.substr(0, path_.rfind('/'));
    const int dir = open(directory.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (dir < 0) return false;
    const bool synced = fsync(dir) == 0;
    close(dir);
    return synced;
}

bool Lockout::failed(int64_t now) {
    if (timed() || permanent()) return false;
    Record next = state_;
    ++next.failures;
    if (next.failures % 5 == 0 && next.failures < kPermanent) next.deadline = now + kDurationMs;
    return save(next);
}

bool Lockout::clear(uint64_t sid) {
    if (!sid) return false;
    if (state_.sid == sid && !state_.failures) return true;
    Record next;
    next.sid = sid;
    return save(next);
}

bool Lockout::expire() {
    Record next = state_;
    next.deadline = 0;
    return save(next);
}

int64_t Lockout::remaining(int64_t now) const {
    // A reboot can reset CLOCK_BOOTTIME. Never extend a timed lock beyond
    // one full interval following a restart.
    return std::clamp(state_.deadline - now, int64_t{0}, kDurationMs);
}

}  // namespace oppo::fingerprint
