// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-116 Wake-on-LAN session state machine tests (X-14). Runs in both
// DishCoreTests (zero Qt) and DishTests.

#include "core/net/WakeSessionMachine.h"

#include <catch2/catch_test_macros.hpp>

using dish::net::isWakeActive;
using dish::net::kWakePollIntervalMs;
using dish::net::kWakePollTimeoutMs;
using dish::net::kWakeStillWaitingAfterMs;
using dish::net::WakePhase;
using dish::net::wakePhaseToken;
using dish::net::WakeSessionState;
using dish::net::WakeTickAction;

TEST_CASE("wake session: D-116 timing constants match canonical contract", "[wol][d116]") {
    CHECK(kWakePollTimeoutMs == 90'000);
    CHECK(kWakePollIntervalMs == 1'000);
    CHECK(kWakeStillWaitingAfterMs == 15'000);
    CHECK(wakePhaseToken(WakePhase::Idle) == "idle");
    CHECK(wakePhaseToken(WakePhase::Waking) == "waking");
    CHECK(wakePhaseToken(WakePhase::StillWaiting) == "stillWaiting");
    CHECK(wakePhaseToken(WakePhase::TimedOut) == "timedOut");
}

TEST_CASE("wake session: Waking -> StillWaiting at 15 s -> TimedOut at 90 s", "[wol][d116]") {
    WakeSessionState s;
    const std::uint64_t tok = s.start(10'000, "steam:100");
    CHECK(s.phase == WakePhase::Waking);
    CHECK(isWakeActive(s.phase));

    // At 14.999 s: still Waking, keeps polling.
    const auto before15 = s.onTick(24'999, tok);
    CHECK(before15.action == WakeTickAction::Poll);
    CHECK_FALSE(before15.phaseChanged);
    CHECK(s.phase == WakePhase::Waking);

    // At 15.000 s: transitions once to StillWaiting and keeps polling.
    const auto at15 = s.onTick(25'000, tok);
    CHECK(at15.action == WakeTickAction::Poll);
    CHECK(at15.phaseChanged);
    CHECK(s.phase == WakePhase::StillWaiting);
    CHECK(isWakeActive(s.phase));

    // At 89.999 s: stays StillWaiting without re-firing phaseChanged.
    const auto before90 = s.onTick(99'999, tok);
    CHECK(before90.action == WakeTickAction::Poll);
    CHECK_FALSE(before90.phaseChanged);
    CHECK(s.phase == WakePhase::StillWaiting);

    // At 90.000 s: times out and drops expired queued app.
    const auto at90 = s.onTick(100'000, tok);
    CHECK(at90.action == WakeTickAction::TimedOut);
    CHECK(at90.phaseChanged);
    CHECK(s.phase == WakePhase::TimedOut);
    CHECK_FALSE(isWakeActive(s.phase));
    CHECK_FALSE(s.queuedAppId.has_value());

    // Further stale ticks after timeout are ignored.
    const auto afterTimeout = s.onTick(101'000, tok);
    CHECK(afterTimeout.action == WakeTickAction::Ignore);
    CHECK_FALSE(afterTimeout.phaseChanged);
}

TEST_CASE("wake session: cancel then immediate re-wake cannot be clobbered by stale timer token",
          "[wol][d116]") {
    WakeSessionState s;
    const std::uint64_t firstTok = s.start(1'000, "game-1");
    REQUIRE(s.cancel());
    CHECK(s.phase == WakePhase::Idle);
    CHECK_FALSE(s.queuedAppId.has_value());

    // Re-wake immediately with a new attempt token.
    const std::uint64_t secondTok = s.start(2'000, "game-2");
    REQUIRE(secondTok != firstTok);
    CHECK(s.phase == WakePhase::Waking);

    // Stale unwinding tick from the cancelled attempt (even past 90 s!) MUST be ignored.
    const auto stale = s.onTick(200'000, firstTok);
    CHECK(stale.action == WakeTickAction::Ignore);
    CHECK_FALSE(stale.phaseChanged);
    CHECK(s.phase == WakePhase::Waking);
    CHECK(s.queuedAppId == std::optional<std::string>("game-2"));

    // The active attempt still advances normally on its own token.
    const auto live = s.onTick(17'000, secondTok);
    CHECK(live.action == WakeTickAction::Poll);
    CHECK(live.phaseChanged);
    CHECK(s.phase == WakePhase::StillWaiting);
}

TEST_CASE("wake session: online within 90 s launches queued app, late answer after 90 s clears "
          "failure without launching expired app",
          "[wol][d116]") {
    SECTION("answering within 90 s returns queued app and clears wake") {
        WakeSessionState s;
        const std::uint64_t tok = s.start(1'000, "steam:730");
        CHECK(s.onTick(20'000, tok).action == WakeTickAction::Poll);
        CHECK(s.phase == WakePhase::StillWaiting);

        const auto online = s.onPcOnline();
        CHECK(online.phaseChanged);
        CHECK(online.launchAppId == std::optional<std::string>("steam:730"));
        CHECK(s.phase == WakePhase::Idle);
        CHECK(s.onTick(95'000, tok).action == WakeTickAction::Ignore);
    }

    SECTION("late answer after 90 s timeout clears TimedOut without launching expired queued app") {
        WakeSessionState s;
        const std::uint64_t tok = s.start(1'000, "steam:730");
        CHECK(s.onTick(91'000, tok).action == WakeTickAction::TimedOut);
        REQUIRE(s.phase == WakePhase::TimedOut);

        const auto lateOnline = s.onPcOnline();
        CHECK(lateOnline.phaseChanged);
        CHECK_FALSE(lateOnline.launchAppId.has_value());
        CHECK(s.phase == WakePhase::Idle);
    }

    SECTION("online while already idle is a quiet no-op") {
        WakeSessionState s;
        const auto idleOnline = s.onPcOnline();
        CHECK_FALSE(idleOnline.phaseChanged);
        CHECK_FALSE(idleOnline.launchAppId.has_value());
    }
}
