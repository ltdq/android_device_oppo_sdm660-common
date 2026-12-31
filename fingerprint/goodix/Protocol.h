// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../Backend.h"

#include <cstddef>
#include <cstdint>

namespace oppo::fingerprint::goodix {

// QSEECom uses the 32-bit modified command ABI even in the 64-bit client.
// The driver patches buffer with the address of the supplied dma-buf.
struct Request {
    uint32_t sequence;
    uint32_t group;
    uint64_t localTimeMs;
    uint32_t command;
    uint32_t buffer;
    uint32_t length;
    uint32_t reserved;
};
static_assert(offsetof(Request, buffer) == 0x14 && sizeof(Request) == 0x20);

struct Response {
    int32_t result;
    int32_t transportError;
};

// Both R11s trustlets use group 1 for sensor commands. Group 2 handles
// provisioning the opaque Keymaster envelope and has no sensor header.
enum class Command : uint32_t {
    Provision = 0x6d,
    Configuration = 1000,
    Init = 1001,
    Close = 1002,
    DownloadFirmware = 1003,
    DownloadConfiguration = 1004,
    InitFinished = 1005,
    PreEnroll = 1006,
    Enroll = 1007,
    PostEnroll = 1008,
    Cancel = 1009,
    Authenticate = 1010,
    AuthenticatorId = 1011,
    Save = 1012,
    Remove = 1013,
    SetActiveGroup = 1014,
    Enumerate = 1015,
    Interrupt = 1016,
    CheckEsd = 1019,
    UpdateStitch = 1086,
    FinishAuthentication = 1087,
};

enum class Series : uint32_t { OswegoM = 0, MilanF = 1, MilanA = 2, MilanHv = 3 };
enum class Operation : uint32_t { Enroll = 0, AuthenticateImage = 1, AuthenticateFast = 2 };

struct Header {
    uint8_t reset;
    uint8_t padding[3];
    uint32_t mode;
    uint32_t operation;
    uint8_t reserved[0x54];
};
static_assert(sizeof(Header) == 0x60);

struct Configuration {
    Header header;
    uint32_t chip;
    Series series;
    uint32_t reserved;
    uint32_t slots;
    uint8_t tuning[0x34];
    uint32_t frameLimit;
    uint8_t timing[0x7c];
    uint32_t captureOnDown;
    uint8_t extra[0x30];
};
static_assert(offsetof(Configuration, captureOnDown) == 0x124 && sizeof(Configuration) == 0x158);

struct Init {
    Header header;
    uint8_t firmware;
    uint8_t reserved;
    uint8_t periodicEsd;
    uint8_t settings[17];
    uint8_t vendor;
    uint8_t extra[83];
};
static_assert(offsetof(Init, vendor) == 0x74 && sizeof(Init) == 0xc8);

struct Control {
    Header header;
    uint32_t value;
};
static_assert(sizeof(Control) == 0x64);

struct Esd {
    Header header;
    uint8_t download;
    uint8_t restart;
    uint8_t reserved[2];
};
static_assert(sizeof(Esd) == 0x64);

struct Identifier {
    Header header;
    uint64_t value;
};
static_assert(sizeof(Identifier) == 0x68);

struct Group {
    Header header;
    uint32_t gid;
    char path[256];
};
static_assert(sizeof(Group) == 0x164);

struct Enroll {
    Header header;
    uint32_t gid;
    uint32_t reserved;
    uint8_t flags;
    Token hat;
    uint8_t padding[2];
};
static_assert(offsetof(Enroll, hat) == 0x69 && sizeof(Enroll) == 0xb0);

struct Authenticate {
    Header header;
    uint32_t gid;
    uint32_t reserved;
    uint64_t operationId;
    uint32_t flags;
    uint32_t padding;
};
static_assert(offsetof(Authenticate, operationId) == 0x68 && sizeof(Authenticate) == 0x78);

struct Finger {
    uint32_t gid;
    uint32_t fid;
};

struct Save {
    Header header;
    Finger finger;
    uint32_t reserved;
};
static_assert(sizeof(Save) == 0x6c);

struct Stitch {
    Header header;
    Finger finger;
};
static_assert(sizeof(Stitch) == 0x68);

constexpr uint32_t kSlots = 10;
struct Remove {
    Header header;
    Finger finger;
    uint32_t ids[kSlots];
    uint32_t groups[kSlots];
};
static_assert(sizeof(Remove) == 0xb8);

struct Enumerate {
    Header header;
    uint32_t reserved;
    uint32_t groups[kSlots];
    uint32_t ids[kSlots];
};
static_assert(offsetof(Enumerate, ids) == 0x8c && sizeof(Enumerate) == 0xb4);

enum InterruptFlag : uint32_t {
    Down = 1u << 1,
    Up = 1u << 2,
    Image = 1u << 7,
    FirstReset = 1u << 18,
    ResetFailed = 1u << 19,
    EsdError = 1u << 20,
    FargoError = 1u << 30,
    PowerOff = 1u << 31,
};

struct FinishAuthentication {
    Header header;
    uint32_t reserved;
    Operation operation;
    uint32_t flags;
    Finger finger;
    uint32_t padding;
};
static_assert(offsetof(FinishAuthentication, finger) == 0x6c &&
              sizeof(FinishAuthentication) == 0x78);

// IRQ phases share a single in/out packet. Keep the opaque workspace intact
// between phases. Android only consumes the result, progress and signed HAT.
struct Interrupt {
    Header header;
    uint32_t flags;
    Operation operation;
    uint32_t reserved;
    uint8_t tooFast;
    uint8_t accidental;
    uint8_t fastLift;
    uint8_t failedOnLift;
    uint8_t workspace[0x44ec8 - 0x70];
    Finger finger;
    int16_t remaining;
    uint8_t detail[6];
    uint8_t save;
    uint8_t stitch;
    uint8_t performance[0x44f2c - 0x44eda];
    Token hat;
    uint8_t alignment[3];
    uint32_t extensionSize;
    uint8_t extension[512];
    uint32_t state;
    uint32_t phase;
    uint32_t enrollState;
    uint32_t tail;
};
static_assert(offsetof(Interrupt, finger) == 0x44ec8);
static_assert(offsetof(Interrupt, hat) == 0x44f2c);
static_assert(offsetof(Interrupt, phase) == 0x4517c);
static_assert(sizeof(Interrupt) == 0x45188);

}  // namespace oppo::fingerprint::goodix
