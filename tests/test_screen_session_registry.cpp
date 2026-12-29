// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/ScreenSessionRegistry.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeScreenControlTransport.h"
#include "source/screen/CastTargetPoller.h"

#include <catch2/catch_test_macros.hpp>

using dish::composer::ScreenSessionRegistry;
using dish::composer::ScreenWritePurpose;
using dish::models::EndedViewingDto;
using dish::models::RememberedScreenGrant;
using dish::models::ScreenAppDto;
using dish::models::ScreenDisplayInfoDto;
using dish::models::ScreenDisplaysDto;
using dish::models::ScreenRosterEntryDto;
using dish::models::ScreenStateDto;
using dish::models::ScreenStreamsListDto;
using dish::source::screen::CastTargetPoller;
using dish::test::FakeClock;
using dish::test::FakeScreenControlTransport;
using dish::test::FakeTimerScheduler;

TEST_CASE("ScreenSessionRegistry seeds remembered grants, coalesces GETs, and handles close/expiry",
          "[composer][screen][registry]") {
    dish::test::ensureApp();
    FakeClock clock(100'000);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;

    RememberedScreenGrant grant;
    grant.id = QStringLiteral("pc-a");
    grant.granted = true;
    grant.apps.append(ScreenAppDto{QStringLiteral("steam"), QStringLiteral("steamBigPicture"),
                                   QStringLiteral("Steam"), false, false});
    transport.setPcGrant(QStringLiteral("pc-a"), grant);
    transport.addPc(QStringLiteral("pc-a"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.10"));

    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry reg(&transport, &castPoller, &clock, &scheduler);

    CHECK(reg.isVisibleInSession(QStringLiteral("pc-a")));
    CHECK(reg.speaksMultiStreamV8(QStringLiteral("pc-a")));

    // Pool sync requests initial GET /api/screen; a second request while in flight
    // coalesces rather than firing two concurrent GETs.
    transport.triggerPoolChanged();
    REQUIRE(transport.fetchScreenCalls_.size() == 1U);
    reg.requestScreenState(QStringLiteral("pc-a"));
    CHECK(transport.fetchScreenCalls_.size() == 1U);

    // Delivering the first GET automatically drains the coalesced second GET.
    ScreenStateDto reply;
    reply.reachable = true;
    reply.httpStatus = 200;
    reply.epoch = 3U;
    reply.apps = {ScreenAppDto{QStringLiteral("steam"), QStringLiteral("steamBigPicture"),
                               QStringLiteral("Steam"), true, false}};
    auto firstCb = std::move(transport.fetchScreenCalls_.back().second);
    transport.fetchScreenCalls_.pop_back();
    firstCb(reply);
    CHECK(transport.fetchScreenCalls_.size() == 1U);
    auto secondCb = std::move(transport.fetchScreenCalls_.back().second);
    transport.fetchScreenCalls_.pop_back();
    secondCb(reply);

    // Close app -> 8 s grace timeout -> stillRunning persists until dismissed.
    reg.closeApp(QStringLiteral("pc-a"), QStringLiteral("steam"), false);
    REQUIRE(transport.closeAppCalls_.size() == 1U);
    CHECK_FALSE(transport.closeAppCalls_.back().force);
    reply.apps[0].closing = true;
    transport.closeAppCalls_.back().cb(reply);
    CHECK(reg.snapshotFor(QStringLiteral("pc-a"), false).closingApp);

    clock.advanceMs(dish::screen::kCloseAppStillRunningTimeoutMs);
    scheduler.fireAllDue();
    const auto afterTimeout = reg.snapshotFor(QStringLiteral("pc-a"), false);
    CHECK_FALSE(afterTimeout.closingApp);
    CHECK(afterTimeout.appStillRunning);
    CHECK(afterTimeout.stillRunningAppId == QStringLiteral("steam"));
    CHECK(afterTimeout.stillRunningAppName == QStringLiteral("Steam"));

    reg.dismissStillRunningBanner(QStringLiteral("pc-a"));
    CHECK_FALSE(reg.snapshotFor(QStringLiteral("pc-a"), false).appStillRunning);

    // Local picture ending expires after 10 minutes via scheduler.
    reg.setLocalPictureEnding(QStringLiteral("pc-a"), dish::screen::EndReason::LaunchFailed);
    CHECK(reg.snapshotFor(QStringLiteral("pc-a"), false).localPictureEnding ==
          dish::screen::EndReason::LaunchFailed);
    clock.advanceMs(dish::screen::kLocalEndingExpiryMs);
    scheduler.fireAllDue();
    CHECK_FALSE(reg.snapshotFor(QStringLiteral("pc-a"), false).localPictureEnding.has_value());
}

TEST_CASE("ScreenSessionRegistry defers hidden sound notices, replaces v8 roster without ghosts, "
          "and exhausts restart backoff",
          "[composer][screen][registry]") {
    dish::test::ensureApp();
    FakeClock clock(200'000);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    transport.addPc(QStringLiteral("pc-a"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.10"));
    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry reg(&transport, &castPoller, &clock, &scheduler);
    transport.triggerPoolChanged();
    transport.fetchScreenCalls_.clear();

    // Deferred sound notice while main window is hidden fires when window returns within 10 min.
    int noticeCount = 0;
    int lastKind = 0;
    QObject::connect(&reg, &ScreenSessionRegistry::soundEndingNotice, &reg,
                     [&](const QString&, const QString&, int kind) {
                         ++noticeCount;
                         lastKind = kind;
                     });
    reg.setMainWindowVisible(false);
    ScreenStateDto endedState;
    endedState.reachable = true;
    endedState.httpStatus = 200;
    endedState.ended =
        EndedViewingDto{QStringLiteral("takenOver"), QStringLiteral("sound"), QString(), 9U};
    reg.applyScreenStateReply(QStringLiteral("pc-a"), endedState, ScreenWritePurpose::Generic,
                              QString(), QString(), 0U);
    CHECK(noticeCount == 0);
    reg.setMainWindowVisible(true);
    CHECK(noticeCount == 1);
    CHECK(lastKind == static_cast<int>(dish::screen::SoundEndingNotice::AnotherDeviceTookSound));

    // v8 display + roster merges drop leaving guests cleanly (no ghost entries).
    reg.refreshDisplays(QStringLiteral("pc-a"));
    REQUIRE(transport.displayCalls_.size() == 1U);
    ScreenDisplaysDto dispDto;
    dispDto.reachable = true;
    dispDto.httpStatus = 200;
    dispDto.canCreateVirtualDisplay = true;
    ScreenDisplayInfoDto dispInfo;
    dispInfo.id = QStringLiteral("disp-0");
    dispInfo.label = QStringLiteral("Primary");
    dispInfo.width = 2560;
    dispInfo.height = 1440;
    dispInfo.refreshHz = 144;
    dispInfo.hdr10 = true;
    dispInfo.primary = true;
    dispInfo.attachCount = 1;
    dispDto.displays.append(dispInfo);
    transport.displayCalls_.back().second(dispDto);
    CHECK(reg.snapshotFor(QStringLiteral("pc-a"), false).liveState.displays.size() == 1);

    reg.refreshRosterV8(QStringLiteral("pc-a"));
    REQUIRE(transport.rosterCalls_.size() == 1U);
    ScreenStreamsListDto rosterDto;
    rosterDto.reachable = true;
    rosterDto.httpStatus = 200;
    rosterDto.callerRole = QStringLiteral("admin");
    rosterDto.roster.append(ScreenRosterEntryDto{
        QStringLiteral("dish-test-dev"), QStringLiteral("Win"), QStringLiteral("admin"),
        QStringLiteral("s1"), QStringLiteral("interactive"), false, false, 1});
    transport.rosterCalls_.back().second(rosterDto);
    REQUIRE(reg.snapshotFor(QStringLiteral("pc-a"), false).liveState.roster.size() == 1);
    CHECK(reg.snapshotFor(QStringLiteral("pc-a"), false).liveState.roster.front().isSelf);

    // Next roster reply with empty roster clears prior viewer completely.
    reg.refreshRosterV8(QStringLiteral("pc-a"));
    ScreenStreamsListDto emptyRoster;
    emptyRoster.reachable = true;
    emptyRoster.httpStatus = 200;
    transport.rosterCalls_.back().second(emptyRoster);
    CHECK(reg.snapshotFor(QStringLiteral("pc-a"), false).liveState.roster.isEmpty());

    // Restart backoff exhaustion emits restartBackoffExhausted after 5 retries.
    int exhaustedCount = 0;
    QObject::connect(&reg, &ScreenSessionRegistry::restartBackoffExhausted, &reg,
                     [&](const QString&) { ++exhaustedCount; });
    reg.armRestartBackoff(QStringLiteral("pc-a"), 77U);
    for (int i = 0; i < 6; ++i) {
        clock.advanceMs(2'500);
        scheduler.fireAllDue();
    }
    CHECK(exhaustedCount == 1);
}
