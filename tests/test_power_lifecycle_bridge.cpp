// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/ScreenSessionRegistry.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeMediaViewerPort.h"
#include "fakes/FakeScreenControlTransport.h"
#include "source/screen/CastTargetPoller.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using dish::composer::MediaPipelineSupervisor;
using dish::composer::MultiStreamController;
using dish::composer::PowerLifecycleBridge;
using dish::composer::ScreenSessionRegistry;
using dish::models::ScreenStateDto;
using dish::models::ScreenStreamDto;
using dish::models::StreamAudioDto;
using dish::models::StreamVideoDto;
using dish::source::screen::CastTargetPoller;
using dish::test::FakeClock;
using dish::test::FakeMediaViewerPort;
using dish::test::FakeScreenControlTransport;
using dish::test::FakeSystemMediaControlsPort;
using dish::test::FakeTimerScheduler;

TEST_CASE("PowerLifecycleBridge handles Win+L lock/unlock, sleep/resume within 15 s, expiry past "
          "15 s, and bounded quit flush",
          "[composer][power]") {
    dish::test::ensureApp();
    FakeClock clock(100'000, 1'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    transport.addPc(QStringLiteral("pc-a"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.10"),
                    true, true, false, true);

    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);
    auto viewerOwned = std::make_unique<FakeMediaViewerPort>();
    auto* viewer = viewerOwned.get();
    MediaPipelineSupervisor media(&transport, std::move(viewerOwned),
                                  std::make_unique<FakeSystemMediaControlsPort>(), nullptr, nullptr,
                                  &clock, &scheduler);
    MultiStreamController multiStream(&transport, &registry, &media, &castPoller);
    PowerLifecycleBridge bridge(&transport, &registry, &media, &multiStream, &castPoller, nullptr,
                                &clock, &scheduler);
    transport.fetchScreenCalls_.clear();

    // 1. Session lock/unlock both release desktop input to clear stale modifiers.
    int releaseCount = 0;
    QObject::connect(&bridge, &PowerLifecycleBridge::releaseDesktopInputRequested, &bridge,
                     [&] { ++releaseCount; });
    bridge.onSessionLocked();
    bridge.onSessionUnlocked();
    CHECK(releaseCount == 2);

    // 2. Open active picture stream, pause for sleep, and resume within 15 s -> sends showHere.
    ScreenStreamDto offer;
    offer.id = 401U;
    offer.port = 9880;
    offer.salt = QStringLiteral("a0a1a2a3a4a5a6a7a8a9aaabacadaeaf");
    offer.viewerTag = QString::fromStdString(viewer->tag);
    offer.aead = QStringLiteral("chacha20poly1305");
    StreamVideoDto vid;
    vid.codec = QStringLiteral("hevc");
    vid.width = 1920;
    vid.height = 1080;
    vid.fps = 60;
    offer.video = vid;
    StreamAudioDto aud;
    aud.codec = QStringLiteral("opus");
    aud.channels = 2;
    aud.sampleRate = 48000;
    aud.frameUs = 5000;
    offer.audio = aud;
    ScreenStateDto st;
    st.reachable = true;
    st.httpStatus = 200;
    st.video.on = QStringLiteral("self");
    st.audio.on = QStringLiteral("self");
    st.audio.route = QStringLiteral("picture");
    st.stream = offer;
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-a"), offer, true, true, &st));
    CHECK(media.playWindowOpen());

    bridge.pauseForSleep();
    CHECK_FALSE(media.playWindowOpen());
    REQUIRE(transport.postCalls_.size() == 1U);
    CHECK(transport.postCalls_.back().write.video == QStringLiteral("none"));

    // Simulate link offline during wake, then coming back online 5 s later -> auto-resumes!
    transport.setPcLive(QStringLiteral("pc-a"), false, true);
    bridge.resumeFromSleep();
    CHECK(transport.postCalls_.size() == 1U);

    clock.advanceMs(5'000);
    transport.setPcLive(QStringLiteral("pc-a"), true, true);
    bridge.tryResumePendingSleepSession(QStringLiteral("pc-a"));
    REQUIRE(transport.postCalls_.size() == 2U);
    CHECK(transport.postCalls_.back().write.video == QStringLiteral("self"));

    // 3. Pause again, wake past 15 s window -> expired, does NOT auto-resume.
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-a"), offer, true, true, &st));
    bridge.pauseForSleep();
    const std::size_t postsAfterPause = transport.postCalls_.size();
    transport.setPcLive(QStringLiteral("pc-a"), false, true);
    bridge.resumeFromSleep();
    clock.advanceMs(PowerLifecycleBridge::kSleepResumeWindowMs + 1);
    transport.setPcLive(QStringLiteral("pc-a"), true, true);
    bridge.tryResumePendingSleepSession(QStringLiteral("pc-a"));
    CHECK(transport.postCalls_.size() == postsAfterPause);

    // 4. prepareQuitStopScreen sends stop delta and completes via 400 ms timer if host never
    // replies.
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-a"), offer, true, true, &st));
    int doneCalls = 0;
    bridge.prepareQuitStopScreen([&] { ++doneCalls; });
    CHECK(bridge.isShutDown());
    CHECK(doneCalls == 0); // waiting for reply or 400 ms bound
    REQUIRE(transport.postCalls_.size() == postsAfterPause + 1U);
    CHECK(transport.postCalls_.back().write.video == QStringLiteral("none"));

    clock.advanceMs(PowerLifecycleBridge::kQuitFlushTimeoutMs);
    scheduler.fireAllDue();
    CHECK(doneCalls == 1);

    // Idempotent second call completes immediately without re-sending HTTP.
    bridge.prepareQuitStopScreen([&] { ++doneCalls; });
    CHECK(doneCalls == 2);
    CHECK(transport.postCalls_.size() == postsAfterPause + 1U);
}

TEST_CASE("PowerLifecycleBridge handles Wake-on-LAN and remote Satellite sleep via HostPowerPort",
          "[composer][power]") {
    dish::test::ensureApp();
    FakeClock clock(100'000, 1'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);
    MediaPipelineSupervisor media(&transport, std::make_unique<FakeMediaViewerPort>(),
                                  std::make_unique<FakeSystemMediaControlsPort>(), nullptr, nullptr,
                                  &clock, &scheduler);
    MultiStreamController multiStream(&transport, &registry, &media, &castPoller);
    PowerLifecycleBridge bridge(&transport, &registry, &media, &multiStream, &castPoller, nullptr,
                                &clock, &scheduler);

    std::vector<std::pair<std::string, std::string>> wolSent;
    std::vector<QString> probedMoon;
    std::vector<QString> reconnectedSat;
    int sleepStatus = 200;
    bool sleepReachable = true;
    int sleepCalls = 0;

    dish::composer::HostPowerPort port;
    port.macAddressForPc = [](const QString& pcId) -> QString {
        if (pcId == QLatin1String("sat-1")) { return QStringLiteral("AA:BB:CC:DD:EE:FF"); }
        if (pcId == QLatin1String("moon-1")) { return QStringLiteral("11:22:33:44:55:66"); }
        if (pcId == QLatin1String("bad-mac")) { return QStringLiteral("not-a-mac"); }
        return {};
    };
    port.lastIpForPc = [](const QString& pcId) -> QString {
        return pcId == QLatin1String("sat-1") ? QStringLiteral("192.168.1.50")
                                              : QStringLiteral("192.168.1.60");
    };
    port.isMoonlightHost = [](const QString& pcId) { return pcId == QLatin1String("moon-1"); };
    port.sendWakeOnLan = [&](const std::string& mac, const std::string& ip) {
        wolSent.emplace_back(mac, ip);
        return true;
    };
    port.probeMoonlightHost = [&](const QString& pcId) { probedMoon.push_back(pcId); };
    port.reconnectSatellite = [&](const QString& pcId) { reconnectedSat.push_back(pcId); };
    port.requestSatelliteSleep = [&](const QString&,
                                     std::function<void(int, bool, const QString&)> cb) {
        ++sleepCalls;
        if (cb) { cb(sleepStatus, sleepReachable, QString()); }
    };
    bridge.setHostPowerPort(std::move(port));

    CHECK(bridge.canWakePc(QStringLiteral("sat-1")));
    CHECK(bridge.canWakePc(QStringLiteral("moon-1")));
    CHECK_FALSE(bridge.canWakePc(QStringLiteral("bad-mac")));
    CHECK_FALSE(bridge.canWakePc(QStringLiteral("unknown")));

    REQUIRE(bridge.wakePc(QStringLiteral("sat-1")));
    REQUIRE(reconnectedSat.size() == 1U);
    CHECK(reconnectedSat[0] == QStringLiteral("sat-1"));
    CHECK(probedMoon.empty());

    REQUIRE(bridge.wakePc(QStringLiteral("moon-1")));
    REQUIRE(probedMoon.size() == 1U);
    CHECK(probedMoon[0] == QStringLiteral("moon-1"));
    CHECK(wolSent.size() == 2U);

    // Remote sleep: succeeds on 2xx Satellite, reports false on failure, ignores Moonlight.
    bool gotOk = false;
    bridge.putPcToSleep(QStringLiteral("sat-1"), [&](bool ok) { gotOk = ok; });
    CHECK(sleepCalls == 1);
    CHECK(gotOk);

    sleepStatus = 500;
    bridge.putPcToSleep(QStringLiteral("sat-1"), [&](bool ok) { gotOk = ok; });
    CHECK(sleepCalls == 2);
    CHECK_FALSE(gotOk);

    bridge.putPcToSleep(QStringLiteral("moon-1"),
                        [&](bool) { FAIL("Moonlight should not sleep"); });
    CHECK(sleepCalls == 2);
}

TEST_CASE("PowerLifecycleBridge destructor cancels pending 400 ms quit-flush timer cleanly",
          "[composer][power][lifecycle]") {
    dish::test::ensureApp();
    FakeClock clock(100'000, 1'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    transport.addPc(QStringLiteral("pc-a"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.10"),
                    true, true, false, true);

    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);
    auto viewerOwned = std::make_unique<FakeMediaViewerPort>();
    auto* viewer = viewerOwned.get();
    MediaPipelineSupervisor media(&transport, std::move(viewerOwned),
                                  std::make_unique<FakeSystemMediaControlsPort>(), nullptr, nullptr,
                                  &clock, &scheduler);
    MultiStreamController multiStream(&transport, &registry, &media, &castPoller);

    ScreenStreamDto offer;
    offer.id = 402U;
    offer.port = 9880;
    offer.salt = QStringLiteral("a0a1a2a3a4a5a6a7a8a9aaabacadaeaf");
    offer.viewerTag = QString::fromStdString(viewer->tag);
    offer.aead = QStringLiteral("chacha20poly1305");
    StreamVideoDto vid;
    vid.codec = QStringLiteral("hevc");
    vid.width = 1920;
    vid.height = 1080;
    vid.fps = 60;
    offer.video = vid;
    ScreenStateDto st;
    st.reachable = true;
    st.httpStatus = 200;
    st.video.on = QStringLiteral("self");
    st.stream = offer;
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-a"), offer, true, false, &st));

    int doneCalls = 0;
    {
        PowerLifecycleBridge bridge(&transport, &registry, &media, &multiStream, &castPoller,
                                    nullptr, &clock, &scheduler);
        bridge.prepareQuitStopScreen([&] { ++doneCalls; });
        CHECK(doneCalls == 0);
    }

    // Bridge was destroyed before the 400 ms quit timer fired: timer was cancelled and callback
    // must NOT fire after destruction.
    clock.advanceMs(PowerLifecycleBridge::kQuitFlushTimeoutMs + 100);
    scheduler.fireAllDue();
    CHECK(doneCalls == 0);
}

TEST_CASE("PowerLifecycleBridge D-116 90 s wake window: 15 s StillWaiting, Cancel, re-wake race, "
          "and late-answer policy",
          "[composer][power][wol][d116]") {
    dish::test::ensureApp();
    FakeClock clock(100'000, 1'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);
    MediaPipelineSupervisor media(&transport, std::make_unique<FakeMediaViewerPort>(),
                                  std::make_unique<FakeSystemMediaControlsPort>(), nullptr, nullptr,
                                  &clock, &scheduler);
    MultiStreamController multiStream(&transport, &registry, &media, &castPoller);
    PowerLifecycleBridge bridge(&transport, &registry, &media, &multiStream, &castPoller, nullptr,
                                &clock, &scheduler);

    int reconnectCalls = 0;
    std::vector<std::pair<QString, QString>> launchedApps;
    dish::composer::HostPowerPort port;
    port.macAddressForPc = [](const QString&) { return QStringLiteral("AA:BB:CC:DD:EE:FF"); };
    port.lastIpForPc = [](const QString&) { return QStringLiteral("192.168.1.50"); };
    port.isMoonlightHost = [](const QString&) { return false; };
    port.sendWakeOnLan = [](const std::string&, const std::string&) { return true; };
    port.reconnectSatellite = [&](const QString&) { ++reconnectCalls; };
    port.launchQueuedApp = [&](const QString& pcId, const QString& appId) {
        launchedApps.emplace_back(pcId, appId);
    };
    bridge.setHostPowerPort(std::move(port));

    int stateChanges = 0;
    int timeouts = 0;
    QObject::connect(&bridge, &PowerLifecycleBridge::wakeStateChanged, &bridge,
                     [&](const QString&) { ++stateChanges; });
    QObject::connect(&bridge, &PowerLifecycleBridge::wakeTimedOut, &bridge,
                     [&](const QString&) { ++timeouts; });

    const QString pc = QStringLiteral("sat-1");
    REQUIRE(bridge.wakePc(pc, QStringLiteral("steam:100")));
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::Waking);
    CHECK(bridge.isWakingPc(pc));
    CHECK(reconnectCalls == 1);

    // Advance 14 s at 1 Hz: still Waking, keeps polling.
    for (int s = 0; s < 14; ++s) {
        clock.advanceMs(1'000);
        scheduler.fireAllDue();
    }
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::Waking);
    CHECK(reconnectCalls == 15);

    // 15th second transitions to StillWaiting.
    clock.advanceMs(1'000);
    scheduler.fireAllDue();
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::StillWaiting);
    CHECK(timeouts == 0);

    // Cancel immediately stops polling and drops queued app.
    bridge.cancelWakePc(pc);
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::Idle);
    CHECK_FALSE(bridge.isWakingPc(pc));
    const int pollsAtCancel = reconnectCalls;
    clock.advanceMs(5'000);
    scheduler.fireAllDue();
    CHECK(reconnectCalls == pollsAtCancel);

    // Immediate re-wake starts a clean 90 s window and times out at 90 s.
    REQUIRE(bridge.wakePc(pc, QStringLiteral("steam:200")));
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::Waking);
    for (int s = 0; s < 89; ++s) {
        clock.advanceMs(1'000);
        scheduler.fireAllDue();
    }
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::StillWaiting);
    CHECK(timeouts == 0);

    clock.advanceMs(1'000);
    scheduler.fireAllDue();
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::TimedOut);
    CHECK(timeouts == 1);

    // Late answer after 90 s clears TimedOut -> Idle WITHOUT launching expired queued app.
    bridge.notifyPcOnline(pc);
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::Idle);
    CHECK(launchedApps.empty());

    // Online BEFORE 90 s launches queued app and stops polling.
    REQUIRE(bridge.wakePc(pc, QStringLiteral("steam:300")));
    clock.advanceMs(20'000);
    bridge.notifyPcOnline(pc);
    CHECK(bridge.wakePhase(pc) == dish::net::WakePhase::Idle);
    REQUIRE(launchedApps.size() == 1U);
    CHECK(launchedApps[0].second == QStringLiteral("steam:300"));
    CHECK(stateChanges > 0);
}
