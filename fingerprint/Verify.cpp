// SPDX-License-Identifier: Apache-2.0

#include "Verify.h"

#include <android/hardware/keymaster/3.0/IKeymasterDevice.h>
#include <endian.h>
#include <hardware/hw_auth_token.h>
#include <string.h>

namespace oppo::fingerprint {
namespace {

namespace km = android::hardware::keymaster::V3_0;
using android::hardware::hidl_vec;
using km::ErrorCode;
using km::KeyParameter;
using km::Tag;

constexpr uint32_t kAuthTimeoutSeconds = 60;
constexpr auto kPassword = km::HardwareAuthenticatorType::PASSWORD;

bool hasCredentialPolicy(const km::KeyCharacteristics& policy, uint64_t sid) {
    for (const auto& p : policy.softwareEnforced) {
        if (p.tag == Tag::NO_AUTH_REQUIRED || p.tag == Tag::ALL_USERS ||
            p.tag == Tag::USER_SECURE_ID || p.tag == Tag::USER_AUTH_TYPE ||
            p.tag == Tag::AUTH_TIMEOUT) {
            return false;
        }
    }

    bool aes = false, generated = false, user = false, password = false, timeout = false;
    for (const auto& p : policy.teeEnforced) {
        switch (p.tag) {
            case Tag::ALL_USERS:
            case Tag::NO_AUTH_REQUIRED:
                return false;
            case Tag::ALGORITHM:
                if (p.f.algorithm != km::Algorithm::AES) return false;
                aes = true;
                break;
            case Tag::ORIGIN:
                if (p.f.origin != km::KeyOrigin::GENERATED) return false;
                generated = true;
                break;
            case Tag::USER_SECURE_ID:
                // USER_SECURE_ID can repeat. Do not accept any alternative SID.
                if (p.f.longInteger != sid) return false;
                user = true;
                break;
            case Tag::USER_AUTH_TYPE:
                if (p.f.hardwareAuthenticatorType != kPassword) return false;
                password = true;
                break;
            case Tag::AUTH_TIMEOUT:
                if (p.f.integer != kAuthTimeoutSeconds) return false;
                timeout = true;
                break;
            default:
                break;
        }
    }
    return aes && generated && user && password && timeout;
}

KeyParameter blockMode() {
    KeyParameter p{};
    p.tag = Tag::BLOCK_MODE;
    p.f.blockMode = km::BlockMode::CBC;
    return p;
}

KeyParameter padding() {
    KeyParameter p{};
    p.tag = Tag::PADDING;
    p.f.paddingMode = km::PaddingMode::NONE;
    return p;
}

hidl_vec<KeyParameter> keyParameters(uint64_t sid) {
    KeyParameter algorithm{}, size{}, purpose{}, user{}, auth{}, timeout{};
    algorithm.tag = Tag::ALGORITHM;
    algorithm.f.algorithm = km::Algorithm::AES;
    size.tag = Tag::KEY_SIZE;
    size.f.integer = 128;
    purpose.tag = Tag::PURPOSE;
    purpose.f.purpose = km::KeyPurpose::ENCRYPT;
    user.tag = Tag::USER_SECURE_ID;
    user.f.longInteger = sid;
    auth.tag = Tag::USER_AUTH_TYPE;
    auth.f.hardwareAuthenticatorType = kPassword;
    timeout.tag = Tag::AUTH_TIMEOUT;
    timeout.f.integer = kAuthTimeoutSeconds;
    return {algorithm, size, purpose, blockMode(), padding(), user, auth, timeout};
}

// Keymaster 3 has no verifyAuthorization. For timeout-bound keys the TEE
// checks the token MAC, SID, authenticator type and age at begin(). Never
// submit data or finish the operation.
bool authorize(km::IKeymasterDevice& device, const hidl_vec<uint8_t>& key, const Token& token) {
    hidl_vec<KeyParameter> params{blockMode(), padding(), KeyParameter{}};
    params[2].tag = Tag::AUTH_TOKEN;
    params[2].blob = hidl_vec<uint8_t>(token.begin(), token.end());

    bool started = false;
    uint64_t handle = 0;
    const auto result = device.begin(km::KeyPurpose::ENCRYPT, key, params,
                                     [&](ErrorCode status, const auto&, uint64_t op) {
                                         started = status == ErrorCode::OK;
                                         handle = op;
                                     });
    memset_explicit(params[2].blob.data(), 0, params[2].blob.size());
    const bool delivered = result.isOk();
    if (!started) return false;
    const auto aborted = device.abort(handle).withDefault(ErrorCode::UNKNOWN_ERROR);
    return delivered && aborted == ErrorCode::OK;
}

}  // namespace

bool verifyCredential(const Token& token, uint64_t secureUserId) {
    static_assert(sizeof(hw_auth_token_t) == Token{}.size());
    hw_auth_token_t hat;
    memcpy(&hat, token.data(), sizeof(hat));
    // The fingerprint reset path requests a challenge-free Gatekeeper HAT.
    const bool matches = secureUserId != 0 && hat.version == HW_AUTH_TOKEN_VERSION &&
                         hat.challenge == 0 && hat.user_id == secureUserId &&
                         be32toh(hat.authenticator_type) == HW_AUTH_PASSWORD;
    memset_explicit(&hat, 0, sizeof(hat));
    if (!matches) return false;

    const auto device = km::IKeymasterDevice::tryGetService();
    if (!device) return false;

    bool hardware = false;
    const auto features = device->getHardwareFeatures(
            [&](bool secure, bool, bool symmetric, bool, bool, const auto&, const auto&) {
                hardware = secure && symmetric;
            });
    if (!features.isOk() || !hardware) return false;

    hidl_vec<uint8_t> key;
    bool accepted = false;
    const auto result = device->generateKey(
            keyParameters(secureUserId),
            [&](ErrorCode status, const auto& blob, const auto& policy) {
                key = blob;
                accepted = status == ErrorCode::OK && hasCredentialPolicy(policy, secureUserId);
            });
    const bool generated = result.isOk();
    if (key.size() == 0) return false;
    const bool verified = generated && accepted && authorize(*device, key, token);
    const auto deleted = device->deleteKey(key).withDefault(ErrorCode::UNKNOWN_ERROR);
    memset_explicit(key.data(), 0, key.size());
    return verified && deleted == ErrorCode::OK;
}

}  // namespace oppo::fingerprint
