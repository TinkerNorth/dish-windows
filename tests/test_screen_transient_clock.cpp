// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free unit tests for ScreenTransientClock and ScreenRestartBackoff.

#include "core/reducer/ScreenRestartBackoff.h"
#include "core/screen/ScreenTransientClock.h"

#include <catch2/catch_test_macros.hpp>

using dish::reducer::kScreenRestartBackoffMs;
using dish::reducer::RestartTimeoutAction;
using dish::reducer::ScreenRestartBackoff;
using dish::screen::kApplyingSettingsTimeoutMs;
using dish::screen::kCloseAppStillRunningTimeoutMs;
using dish::screen::kLocalEndingExpiryMs;
using dish::screen::kPlayPillTransientMs;
using dish::screen::kSwitchingSettingsTimeoutMs;
using dish::screen::ScreenTransientClock;

TEST_CASE("ScreenTransientClock tracks deadlines, shortest nextDelayMs, and expiry cleanly",
          "[core][screen][clock]") {
    ScreenTransientClock clk;
    const std::int64_t t0 = 50'000;

    CHECK_FALSE(clk.nextDelayMs(t0).has_value());
    CHECK_FALSE(clk.expire(t0));

    clk.armStillRunning(t0);
    clk.armSoundFailed(t0 + 100);
    clk.armSoundOff(t0 + 200);
    clk.armApplyingSettings(t0);
    clk.setReconfigureNotice("Applies on next launch.", t0);

    CHECK(clk.stillRunningActive(t0));
    CHECK(clk.soundFailedActive(t0));
    CHECK(clk.soundOffActive(t0));
    CHECK(clk.applyingSettingsActive(t0));
    CHECK_FALSE(clk.switchingSettingsActive(t0));
    CHECK(clk.activeReconfigureNotice(t0) == "Applies on next launch.");

    // Shortest deadline is kPlayPillTransientMs from t0.
    const auto d0 = clk.nextDelayMs(t0);
    REQUIRE(d0.has_value());
    CHECK(*d0 == static_cast<int>(kPlayPillTransientMs));

    // Caller-supplied earlier deadline wins over internal deadlines.
    const auto dExtra = clk.nextDelayMs(t0, t0 + 150);
    REQUIRE(dExtra.has_value());
    CHECK(*dExtra == 150);

    // Switching settings clears applying settings (mutually exclusive).
    clk.armSwitchingSettings(t0 + 50);
    CHECK_FALSE(clk.applyingSettingsActive(t0 + 50));
    CHECK(clk.switchingSettingsActive(t0 + 50));

    // Expiring after kPlayPillTransientMs clears stillRunning & reconfigureNotice, leaving later
    // ones.
    CHECK(clk.expire(t0 + kPlayPillTransientMs));
    CHECK_FALSE(clk.stillRunningActive(t0 + kPlayPillTransientMs));
    CHECK(clk.activeReconfigureNotice(t0 + kPlayPillTransientMs).empty());
    CHECK(clk.soundFailedActive(t0 + kPlayPillTransientMs));
    CHECK(clk.switchingSettingsActive(t0 + kPlayPillTransientMs));

    // Clear settings transients drops switchingSettings immediately.
    clk.clearSettingsTransients();
    CHECK_FALSE(clk.switchingSettingsActive(t0 + kPlayPillTransientMs));

    // After all remaining pills expire, nextDelayMs returns nullopt.
    CHECK(clk.expire(t0 + kSwitchingSettingsTimeoutMs + kApplyingSettingsTimeoutMs));
    CHECK_FALSE(
        clk.nextDelayMs(t0 + kSwitchingSettingsTimeoutMs + kApplyingSettingsTimeoutMs).has_value());
}

TEST_CASE("ScreenTransientClock close-app and local-ending thresholds match protocol constants",
          "[core][screen][clock]") {
    CHECK_FALSE(ScreenTransientClock::isCloseAppTimedOut(
        1'000, 1'000 + kCloseAppStillRunningTimeoutMs - 1));
    CHECK(ScreenTransientClock::isCloseAppTimedOut(1'000, 1'000 + kCloseAppStillRunningTimeoutMs));

    CHECK_FALSE(
        ScreenTransientClock::isLocalEndingExpired(5'000, 5'000 + kLocalEndingExpiryMs - 1));
    CHECK(ScreenTransientClock::isLocalEndingExpired(5'000, 5'000 + kLocalEndingExpiryMs));
}

TEST_CASE("ScreenRestartBackoff follows exact 5-step ladder and exhausts cleanly",
          "[core][reducer][screen]") {
    ScreenRestartBackoff backoff;
    std::int64_t now = 10'000;

    CHECK_FALSE(backoff.active());
    CHECK_FALSE(backoff.isDue(now));
    CHECK(backoff.onTimeout(now, true) == RestartTimeoutAction::None);

    backoff.arm("pc-1", 42U, now);
    CHECK(backoff.active());
    CHECK(backoff.isStaleReply("pc-1", 42U));
    CHECK_FALSE(backoff.isStaleReply("pc-1", 43U));
    CHECK_FALSE(backoff.isStaleReply("pc-2", 42U));

    CHECK_FALSE(backoff.isDue(now + kScreenRestartBackoffMs[0] - 1));
    now += kScreenRestartBackoffMs[0];
    CHECK(backoff.isDue(now));

    // Five bounded retry fetches before exhaustion.
    for (int step = 0; step < 5; ++step) {
        CHECK(backoff.onTimeout(now, true) == RestartTimeoutAction::RetryFetch);
        CHECK(backoff.active());
        const std::size_t expectedIdx =
            static_cast<std::size_t>(step + 1) < kScreenRestartBackoffMs.size()
                ? static_cast<std::size_t>(step + 1)
                : (kScreenRestartBackoffMs.size() - 1U);
        CHECK(backoff.nextRetryMs == now + kScreenRestartBackoffMs[expectedIdx]);
        now = backoff.nextRetryMs;
    }

    // Sixth timeout exhausts and clears state.
    CHECK(backoff.onTimeout(now, true) == RestartTimeoutAction::Exhausted);
    CHECK_FALSE(backoff.active());

    // Losing live grant during backoff clears cleanly without Exhausted error.
    backoff.arm("pc-1", 99U, now);
    CHECK(backoff.onTimeout(now + 250, false) == RestartTimeoutAction::None);
    CHECK_FALSE(backoff.active());
}
