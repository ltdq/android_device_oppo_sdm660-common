// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "Backend.h"

namespace oppo::fingerprint {

// The SID must come from a previous successful operation for this sensor/user.
bool verifyCredential(const Token& token, uint64_t secureUserId);

}  // namespace oppo::fingerprint
