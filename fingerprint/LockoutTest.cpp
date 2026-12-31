// SPDX-License-Identifier: Apache-2.0
#include "Lockout.h"

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace oppo::fingerprint {

TEST(FingerprintLockout, RestoresFailuresAndKeepsUsersSeparate) {
    TemporaryDir user, other;
    Lockout state;
    int64_t now = 1000;
    ASSERT_TRUE(state.load(user.path, now));
    ASSERT_TRUE(state.clear(1234));
    for (uint32_t i = 1; i <= Lockout::kPermanent; ++i) {
        ASSERT_TRUE(state.failed(now));
        Lockout restored;
        ASSERT_TRUE(restored.load(user.path, now));
        EXPECT_EQ(restored.secureUserId(), 1234u);
        EXPECT_EQ(restored.permanent(), i == Lockout::kPermanent);
        EXPECT_EQ(restored.timed(), i % 5 == 0 && i < Lockout::kPermanent);
        if (restored.timed()) {
            EXPECT_FALSE(restored.failed(now));
            EXPECT_EQ(restored.remaining(now + 1), Lockout::kDurationMs - 1);
            now += Lockout::kDurationMs;
            EXPECT_EQ(restored.remaining(now), 0);
            ASSERT_TRUE(restored.expire());
        }
        ASSERT_TRUE(state.load(user.path, now));
    }
    ASSERT_TRUE(state.permanent());
    ASSERT_FALSE(state.clear(0));
    ASSERT_TRUE(state.load(other.path, now));
    EXPECT_FALSE(state.permanent());
    EXPECT_EQ(state.secureUserId(), 0u);
    ASSERT_TRUE(state.load(user.path, now));
    EXPECT_TRUE(state.permanent());
    ASSERT_TRUE(state.clear(1234));
    EXPECT_FALSE(state.permanent());
}

TEST(FingerprintLockout, RebootBoundsTimeoutAndCorruptionFailsClosed) {
    TemporaryDir user;
    Lockout state;
    ASSERT_TRUE(state.load(user.path, 100000));
    for (int i = 0; i < 5; ++i) ASSERT_TRUE(state.failed(100000));
    ASSERT_TRUE(state.load(user.path, 0));
    EXPECT_EQ(state.remaining(1), Lockout::kDurationMs - 1);
    ASSERT_TRUE(android::base::WriteStringToFile("bad", std::string(user.path) + "/.lockout"));
    EXPECT_FALSE(state.load(user.path, 1));
}

}  // namespace oppo::fingerprint
