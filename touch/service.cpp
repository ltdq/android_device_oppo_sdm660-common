// SPDX-License-Identifier: Apache-2.0

#include <aidl/vendor/lineage/touch/BnTouchscreenGesture.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <linux/input-event-codes.h>

#include <array>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace {
using aidl::vendor::lineage::touch::BnTouchscreenGesture;
using aidl::vendor::lineage::touch::Gesture;
using ndk::ScopedAStatus;

constexpr char kMaskPath[] = "/sys/touchpanel/gesture_mask";

// Names match the localized gesture titles in LineageParts. The controller
// numbers shapes from UpVee (2) through Wgestrue (13).
constexpr std::array kNames = {
        "Down arrow", "Up arrow", "Right arrow", "Left arrow",
        "Letter O", "Two fingers down swipe", "One finger right swipe",
        "One finger left swipe", "One finger down swipe", "One finger up swipe",
        "Letter M", "Letter W",
};
constexpr unsigned kFirstShape = 2;
constexpr unsigned kShapeMask = ((1u << kNames.size()) - 1) << kFirstShape;
static_assert(KEY_F24 - KEY_F13 + 1 == kNames.size());

class R11Gestures final : public BnTouchscreenGesture {
  public:
    ScopedAStatus getSupportedGestures(std::vector<Gesture>* gestures) override {
        gestures->clear();
        for (int id = 0; id < static_cast<int>(kNames.size()); ++id) {
            // LineageParts matches KeyEvent.getScanCode().
            gestures->push_back({id, kNames[id], KEY_F13 + id});
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus setGestureEnabled(const Gesture& gesture, bool enabled) override {
        if (gesture.id < 0 || gesture.id >= static_cast<int>(kNames.size()) ||
            gesture.keycode != KEY_F13 + gesture.id) {
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }

        std::lock_guard lock(mutex_);
        unsigned mask;
        std::ifstream input(kMaskPath);
        if (!(input >> mask) || !(input >> std::ws).eof() || (mask & ~kShapeMask)) {
            return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_STATE,
                                                              "Invalid gesture mask");
        }

        const unsigned bit = 1u << (kFirstShape + gesture.id);
        const unsigned next = enabled ? (mask | bit) : (mask & ~bit);
        if (mask != next) {
            std::ofstream output(kMaskPath);
            output << next << '\n';
            output.close();
            if (!output) {
                return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_STATE,
                                                                  "Cannot set gesture mask");
            }
        }
        return ScopedAStatus::ok();
    }

  private:
    std::mutex mutex_;
};
}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto service = ndk::SharedRefBase::make<R11Gestures>();
    const auto instance = std::string(R11Gestures::descriptor) + "/default";
    if (AServiceManager_addService(service->asBinder().get(), instance.c_str()) != STATUS_OK) {
        return EXIT_FAILURE;
    }
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
