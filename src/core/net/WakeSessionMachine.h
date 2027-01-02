// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-116 Wake-on-LAN session state machine (X-14):
//   - 90 s wake window polled at 1 Hz
//   - Transitions from Waking -> StillWaiting at 15 s
//   - Monotonic attemptToken prevents a cancelled wake's unwinding timer from
//     clobbering an immediate re-wake
//   - Late-answer policy: a PC answering after the 90 s timeout clears TimedOut
//     back to Idle cleanly without launching an expired queued app.
//
// Zero locks, zero Qt, zero IO.

#pragma once

#include "core/net/WakeOnLan.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace dish::net {

enum class WakePhase : std::uint8_t {
    Idle,
    Waking,
    StillWaiting,
    TimedOut,
};

inline std::string_view wakePhaseToken(WakePhase phase) noexcept {
    switch (phase) {
    case WakePhase::Idle:
        return "idle";
    case WakePhase::Waking:
        return "waking";
    case WakePhase::StillWaiting:
        return "stillWaiting";
    case WakePhase::TimedOut:
        return "timedOut";
    }
    return "idle";
}

inline bool isWakeActive(WakePhase phase) noexcept {
    return phase == WakePhase::Waking || phase == WakePhase::StillWaiting;
}

enum class WakeTickAction : std::uint8_t {
    Ignore,
    Poll,
    TimedOut,
};

struct WakeTickOutcome {
    WakeTickAction action = WakeTickAction::Ignore;
    bool phaseChanged = false;
};

struct WakeOnlineOutcome {
    bool phaseChanged = false;
    // Populated ONLY when the PC came online before the 90 s window expired.
    // Expired queued launches are never auto-started on a late answer.
    std::optional<std::string> launchAppId;
};

struct WakeSessionState {
    WakePhase phase = WakePhase::Idle;
    std::uint64_t attemptToken = 0U;
    std::int64_t startedAtMs = 0;
    std::optional<std::string> queuedAppId;

    // Starts (or restarts) a 90 s wake window, returning the attempt token that
    // every poll timer for this attempt must present.
    std::uint64_t start(std::int64_t nowMs, std::optional<std::string> appId = std::nullopt) {
        ++attemptToken;
        phase = WakePhase::Waking;
        startedAtMs = nowMs;
        if (appId.has_value() && !appId->empty()) {
            queuedAppId = std::move(appId);
        } else {
            queuedAppId.reset();
        }
        return attemptToken;
    }

    // Processes one 1 Hz wake poll tick for `token`. Stale tokens from a
    // cancelled or superseded wake are ignored without mutating state.
    WakeTickOutcome onTick(std::int64_t nowMs, std::uint64_t token) {
        if (token != attemptToken || !isWakeActive(phase)) { return {}; }
        const std::int64_t elapsedMs = nowMs >= startedAtMs ? (nowMs - startedAtMs) : 0;
        if (elapsedMs >= kWakePollTimeoutMs) {
            ++attemptToken;
            phase = WakePhase::TimedOut;
            queuedAppId.reset();
            return {WakeTickAction::TimedOut, true};
        }
        if (elapsedMs >= kWakeStillWaitingAfterMs && phase == WakePhase::Waking) {
            phase = WakePhase::StillWaiting;
            return {WakeTickAction::Poll, true};
        }
        return {WakeTickAction::Poll, false};
    }

    // Cancels an active wake (or clears a timed-out state) immediately, bumping
    // attemptToken so any in-flight timer callback becomes a no-op.
    bool cancel() {
        ++attemptToken;
        const bool changed = phase != WakePhase::Idle || queuedAppId.has_value();
        phase = WakePhase::Idle;
        queuedAppId.reset();
        return changed;
    }

    // Records that the PC answered on the network. Clears both active wakes and
    // expired TimedOut states; returns any queued app ONLY if still within the
    // active 90 s window.
    WakeOnlineOutcome onPcOnline() {
        if (phase == WakePhase::Idle) { return {}; }
        ++attemptToken;
        WakeOnlineOutcome out;
        out.phaseChanged = true;
        if (isWakeActive(phase)) { out.launchAppId = std::move(queuedAppId); }
        queuedAppId.reset();
        phase = WakePhase::Idle;
        return out;
    }

    bool onPcForgotten() { return cancel(); }
};

} // namespace dish::net
