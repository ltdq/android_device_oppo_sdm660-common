// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>

namespace oppo::fingerprint {

// One file per Android user in vold's fingerprint directory. Only remember
// the secure user ID after a successful operation with the trusted application.
class Lockout {
  public:
    static constexpr uint32_t kPermanent = 20;
    static constexpr int64_t kDurationMs = 30000;

    bool load(const std::string& directory, int64_t now);
    bool failed(int64_t now);
    bool clear(uint64_t sid);
    bool expire();
    int64_t remaining(int64_t now) const;
    bool permanent() const { return state_.failures >= kPermanent; }
    bool timed() const { return state_.deadline != 0; }
    uint64_t secureUserId() const { return state_.sid; }

  private:
    struct Record {
        uint32_t version = 1;
        uint32_t failures = 0;
        uint64_t sid = 0;
        int64_t deadline = 0;
    };
    bool save(const Record& record);

    Record state_;
    std::string path_;
};

}  // namespace oppo::fingerprint
