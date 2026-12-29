// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeScreenControlTransport.h"
#include "source/screen/CastTargetPoller.h"

#include <catch2/catch_test_macros.hpp>

using dish::models::CastTargetDto;
using dish::models::CastTargetsDto;
using dish::source::screen::CastTargetPoller;
using dish::test::FakeClock;
using dish::test::FakeScreenControlTransport;
using dish::test::FakeTimerScheduler;

TEST_CASE(
    "CastTargetPoller polls only while picker is open, evicts 404 targets, and writes overlay",
    "[source][screen][cast]") {
    dish::test::ensureApp();
    FakeClock clock(50'000);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    transport.addPc(QStringLiteral("pc-1"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.5"));

    CastTargetPoller poller(&transport, &scheduler);
    CHECK_FALSE(poller.isPolling());
    CHECK(scheduler.activeCount() == 0U);

    // Opening picker starts 2 s repeating poll and fires immediate fetch.
    poller.setTargetPickerOpen(QStringLiteral("pc-1"), true);
    CHECK(poller.isPolling());
    CHECK(poller.activePickerPcId() == QStringLiteral("pc-1"));
    REQUIRE(transport.castPolls_.size() == 1U);

    CastTargetsDto dto;
    dto.reachable = true;
    dto.httpStatus = 200;
    dto.searching = true;
    dto.targets = {
        CastTargetDto{QStringLiteral("cast:1"), QStringLiteral("cast"), QStringLiteral("Living TV"),
                      QStringLiteral("Chromecast")},
        CastTargetDto{QStringLiteral("cast:2"), QStringLiteral("cast"),
                      QStringLiteral("Bedroom TV"), QStringLiteral("Chromecast")},
    };
    transport.castPolls_.back().cb(dto);
    CHECK(poller.searchingFor(QStringLiteral("pc-1")));
    REQUIRE(poller.targetsFor(QStringLiteral("pc-1")).size() == 2);

    // Advancing 2 s fires the repeating poll.
    clock.advanceMs(CastTargetPoller::kPollIntervalMs);
    CHECK(scheduler.fireAllDue() == 1);
    CHECK(transport.castPolls_.size() == 2U);

    // Evicting stale target returns its display name, removes it, and immediately re-polls.
    const QString evictedName =
        poller.evictTarget(QStringLiteral("pc-1"), QStringLiteral("cast:1"));
    CHECK(evictedName == QStringLiteral("Living TV"));
    REQUIRE(poller.targetsFor(QStringLiteral("pc-1")).size() == 1);
    CHECK(poller.targetsFor(QStringLiteral("pc-1")).front().id == QStringLiteral("cast:2"));
    CHECK(transport.castPolls_.size() == 3U);

    // Overlay mode normalizes unknown values to "intro" and sends target id when provided.
    poller.setTvOverlayMode(QStringLiteral("pc-1"), QStringLiteral("pinned"),
                            QStringLiteral("cast:2"));
    CHECK(poller.tvOverlayModeFor(QStringLiteral("pc-1")) == QStringLiteral("pinned"));
    REQUIRE(transport.overlayCalls_.size() == 1U);
    CHECK(transport.overlayCalls_.back().dto.mode == QStringLiteral("pinned"));
    CHECK(transport.overlayCalls_.back().dto.target == QStringLiteral("cast:2"));

    poller.setTvOverlayMode(QStringLiteral("pc-1"), QStringLiteral("bogus"));
    CHECK(poller.tvOverlayModeFor(QStringLiteral("pc-1")) == QStringLiteral("intro"));

    // Closing picker cancels timer cleanly.
    poller.setTargetPickerOpen(QStringLiteral("pc-1"), false);
    CHECK_FALSE(poller.isPolling());
    CHECK(scheduler.activeCount() == 0U);

    // clearPc drops state cleanly.
    poller.clearPc(QStringLiteral("pc-1"));
    CHECK(poller.targetsFor(QStringLiteral("pc-1")).isEmpty());
}
