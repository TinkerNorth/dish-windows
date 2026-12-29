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
