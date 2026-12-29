// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure zero-Qt deadline tracker for Play-window transient status pills,
// 8-second Close-app still-running escalation, and 10-minute local picture
// ending expiry.

#pragma once

#include "core/screen/ScreenDecisions.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace dish::screen {

inline constexpr std::int64_t kLocalEndingExpiryMs = 10LL * 60LL * 1'000LL;
inline constexpr std::int64_t kApplyingSettingsTimeoutMs = 4'000LL;
inline constexpr std::int64_t kSwitchingSettingsTimeoutMs = 6'000LL;

struct ScreenTransientClock {
    std::int64_t stillRunningUntilMs = 0;
    std::int64_t soundFailedUntilMs = 0;
    std::int64_t soundOffUntilMs = 0;
    std::int64_t applyingSettingsUntilMs = 0;
    std::int64_t switchingSettingsUntilMs = 0;
    std::string reconfigureNotice;
    std::int64_t reconfigureNoticeUntilMs = 0;

    void armStillRunning(std::int64_t curMs) noexcept {
        stillRunningUntilMs = curMs + kPlayPillTransientMs;
    }
    void armSoundFailed(std::int64_t curMs) noexcept {
        soundFailedUntilMs = curMs + kPlayPillTransientMs;
    }
    void armSoundOff(std::int64_t curMs) noexcept {
        soundOffUntilMs = curMs + kPlayPillTransientMs;
    }
    void armApplyingSettings(std::int64_t curMs) noexcept {
        applyingSettingsUntilMs = curMs + kApplyingSettingsTimeoutMs;
        switchingSettingsUntilMs = 0;
    }
    void armSwitchingSettings(std::int64_t curMs) noexcept {
        switchingSettingsUntilMs = curMs + kSwitchingSettingsTimeoutMs;
        applyingSettingsUntilMs = 0;
    }
    void setReconfigureNotice(std::string notice, std::int64_t curMs) {
        reconfigureNotice = std::move(notice);
        reconfigureNoticeUntilMs = reconfigureNotice.empty() ? 0 : (curMs + kPlayPillTransientMs);
    }

    void clearSettingsTransients() noexcept {
        applyingSettingsUntilMs = 0;
        switchingSettingsUntilMs = 0;
        reconfigureNotice.clear();
        reconfigureNoticeUntilMs = 0;
    }

    void clearPlayWindowTransients() noexcept { clearSettingsTransients(); }

    bool stillRunningActive(std::int64_t curMs) const noexcept {
        return curMs < stillRunningUntilMs;
    }
    bool soundFailedActive(std::int64_t curMs) const noexcept { return curMs < soundFailedUntilMs; }
    bool soundOffActive(std::int64_t curMs) const noexcept { return curMs < soundOffUntilMs; }
    bool applyingSettingsActive(std::int64_t curMs) const noexcept {
        return curMs < applyingSettingsUntilMs;
    }
    bool switchingSettingsActive(std::int64_t curMs) const noexcept {
        return curMs < switchingSettingsUntilMs;
    }
    std::string activeReconfigureNotice(std::int64_t curMs) const {
        return curMs < reconfigureNoticeUntilMs ? reconfigureNotice : std::string{};
    }

    // Expires any elapsed transient slots and returns true if any slot changed.
    bool expire(std::int64_t curMs) noexcept {
        bool moved = false;
        auto clearIfDue = [&](std::int64_t& until) {
            if (until > 0 && curMs >= until) {
                until = 0;
                moved = true;
            }
        };
        clearIfDue(stillRunningUntilMs);
        clearIfDue(soundFailedUntilMs);
        clearIfDue(soundOffUntilMs);
        clearIfDue(applyingSettingsUntilMs);
        clearIfDue(switchingSettingsUntilMs);
        if (reconfigureNoticeUntilMs > 0 && curMs >= reconfigureNoticeUntilMs) {
            reconfigureNoticeUntilMs = 0;
            reconfigureNotice.clear();
            moved = true;
        }
        return moved;
    }

    static bool isCloseAppTimedOut(std::int64_t startedMs, std::int64_t curMs) noexcept {
        return (curMs - startedMs) >= kCloseAppStillRunningTimeoutMs;
    }

    static bool isLocalEndingExpired(std::int64_t setMs, std::int64_t curMs) noexcept {
        return (curMs - setMs) >= kLocalEndingExpiryMs;
    }

    // Returns the shortest remaining delay (ms >= 1) among all active transient deadlines
    // and any extra caller-provided absolute deadlines, or std::nullopt when idle.
    std::optional<int> nextDelayMs(std::int64_t curMs, std::int64_t extraEarliestMs = 0) const {
        std::int64_t nextRemaining = 0;
        const auto consider = [&](std::int64_t deadlineMs) {
            if (deadlineMs <= 0) { return; }
            const std::int64_t rem = std::max<std::int64_t>(1, deadlineMs - curMs);
            nextRemaining = (nextRemaining == 0) ? rem : std::min(nextRemaining, rem);
        };
        for (const std::int64_t until :
             {stillRunningUntilMs, soundFailedUntilMs, soundOffUntilMs, applyingSettingsUntilMs,
              switchingSettingsUntilMs, reconfigureNoticeUntilMs}) {
            if (until > curMs) { consider(until); }
        }
        if (extraEarliestMs > 0) { consider(extraEarliestMs); }
        if (nextRemaining <= 0) { return std::nullopt; }
        return static_cast<int>(
            std::min<std::int64_t>(nextRemaining, std::numeric_limits<int>::max()));
    }
};

} // namespace dish::screen
