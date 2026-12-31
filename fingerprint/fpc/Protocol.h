// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>

namespace oppo::fingerprint::fpc {

struct Settings {
    const char* id;
    const char* app;
    uint16_t threshold;
    bool front;
    bool detectCount;
    bool releaseIrq;
};

inline constexpr Settings kReaders[] = {
    {"F_1140", "a_fp", 200, true, false, false}, {"F_1260", "b_fp", 200, true, false, true},
    {"F_1022", "a_fp", 60, false, false, true},  {"F_1023", "a_fp", 32, false, true, true},
    {"F_1270", "b_fp", 200, false, false, true},
};

// Both variants use a 32-bit address patched by QSEECom in the outer command.
struct Transfer {
    uint32_t size;
    uint32_t address;
};
static_assert(offsetof(Transfer, address) == 4);

struct Command {
    uint32_t group;
    uint32_t operation;
};

inline constexpr Command kLoad{2, 11}, kStore{2, 12};
inline constexpr Command kSetChallenge{3, 1}, kNewChallenge{3, 2}, kAuthorize{3, 3},
    kGetToken{3, 4}, kProvision{3, 5};
inline constexpr Command kNavStart{8, 1}, kNavEnd{8, 2}, kNavDown{8, 6};
inline constexpr Command kCheckUp{10, 0}, kArmUp{10, 1}, kArmDown{10, 2}, kSleep{10, 4},
    kCheckDown{10, 10}, kCapture{10, 11}, kSetCount{10, 12}, kSetThreshold{10, 14};
inline constexpr Command kBegin{11, 0}, kEnroll{11, 1}, kEnd{11, 2}, kIdentify{11, 3},
    kUpdate{11, 4}, kEmpty{11, 6}, kGetIds{11, 7}, kDelete{11, 8}, kSetGroup{11, 9},
    kGetDbId{11, 10}, kCancel{11, 14};

struct Message {
    Command command;
    int32_t result;
    uint32_t value;
    uint8_t data[4080];
};

struct Challenge {
    Command command;
    uint64_t challenge;
    int32_t result;
};

static_assert(sizeof(Message) == 4096 && offsetof(Message, data) == 16);
static_assert(offsetof(Challenge, challenge) == 8 && offsetof(Challenge, result) == 16);

}  // namespace oppo::fingerprint::fpc
