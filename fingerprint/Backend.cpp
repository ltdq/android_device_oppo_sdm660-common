// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "FingerprintBackend"
#include "Backend.h"

#include <log/log.h>

#include <fstream>

namespace oppo::fingerprint {

Backend* Backend::open(Listener& listener) {
    std::string id;
    if (!std::getline(std::ifstream("/proc/fp_id"), id)) {
        ALOGE("Failed to read fingerprint sensor ID");
        return nullptr;
    }
    if (id == "G_3268" || id == "G_5288") return openGoodix(listener, id);
    return openFpc(listener, id);
}

}  // namespace oppo::fingerprint
