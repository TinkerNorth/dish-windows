// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/ScreenSessionRegistry.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeMediaViewerPort.h"
#include "fakes/FakeScreenControlTransport.h"
#include "qml/PlayViewModel.h"
#include "source/screen/CastTargetPoller.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using dish::composer::AutoBindResult;
using dish::composer::MediaPipelineSupervisor;
using dish::composer::MultiStreamController;
using dish::composer::ScreenSessionRegistry;
using dish::models::CastTargetDto;
using dish::models::ScreenStateDto;
using dish::models::ScreenStreamDto;
using dish::models::ScreenStreamResponseDto;
using dish::models::StreamAudioDto;
using dish::models::StreamVideoDto;
using dish::source::screen::CastTargetPoller;
using dish::test::FakeClock;
using dish::test::FakeMediaViewerPort;
using dish::test::FakeScreenControlTransport;
using dish::test::FakeSystemMediaControlsPort;
using dish::test::FakeTimerScheduler;

TEST_CASE("MultiStreamController orchestrates v6 play/cast/auto-bind and v8 multi-stream actions",
          "[composer][screen][multistream]") {
    dish::test::ensureApp();
    FakeClock clock(100'000, 1'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    transport.addPc(QStringLiteral("pc-a"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.10"),
                    true, true, true, true);
    transport.addPc(QStringLiteral("pc-b"), QStringLiteral("Living PC"),
                    QStringLiteral("10.0.0.11"), true, true, true, true);

    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);
    auto viewerOwned = std::make_unique<FakeMediaViewerPort>();
    auto* viewer = viewerOwned.get();
    MediaPipelineSupervisor media(&transport, std::move(viewerOwned),
                                  std::make_unique<FakeSystemMediaControlsPort>(), nullptr, nullptr,
                                  &clock, &scheduler);
    MultiStreamController ctrl(&transport, &registry, &media, &castPoller);
    transport.fetchScreenCalls_.clear();

    // 1. Auto-bind callback fires when Play starts on pc-a.
    int autoBindSignals = 0;
    ctrl.setAutoBindCallback([](const QString&) {
        AutoBindResult r;
        r.slotIds = {QStringLiteral("slot-1")};
        r.slotNames = {QStringLiteral("DualSense")};
        r.slotBuiltInKinds = {dish::models::BuiltInPadKind::None};
        return r;
    });
    QObject::connect(&ctrl, &MultiStreamController::autoBindCompleted, &ctrl,
                     [&](const QString&, const QString&, const QStringList& ids, const QStringList&,
                         const QList<dish::models::BuiltInPadKind>& kinds, bool picHere) {
                         CHECK(ids.size() == 1);
                         CHECK(kinds.size() == 1);
                         CHECK(picHere);
                         ++autoBindSignals;
                     });

    ctrl.playApp(QStringLiteral("pc-a"), QStringLiteral("desktop"));
    CHECK(autoBindSignals == 1);
    CHECK(media.playWindowOpen());
    REQUIRE(transport.postCalls_.size() == 1U);
    CHECK(transport.postCalls_.back().write.app == QStringLiteral("desktop"));

    // 2. Least-privilege default role is "guest" when live state is empty.
    const auto emptyInfo = ctrl.multiStreamInfoFor(QStringLiteral("pc-a"), false);
    CHECK(emptyInfo.myRole == QStringLiteral("guest"));

    // 3. v8 createStreamV8 (virtual display) -> adopts v8 stream id and opens viewer.
    ctrl.startVirtualDisplayStream(QStringLiteral("pc-a"), QStringLiteral("game-1"));
    REQUIRE(transport.createV8Calls_.size() == 1U);
    CHECK(transport.createV8Calls_.back().create.mode == QStringLiteral("create_virtual"));

    ScreenStreamResponseDto createResp;
    createResp.reachable = true;
    createResp.httpStatus = 200;
    createResp.streamId = QStringLiteral("v8-stream-9");
    ScreenStateDto screenState;
    screenState.reachable = true;
    screenState.httpStatus = 200;
    screenState.multiStream = true;
    screenState.myStreamId = QStringLiteral("v8-stream-9");
    screenState.myRole = QStringLiteral("admin");
    screenState.video.on = QStringLiteral("self");
    screenState.audio.on = QStringLiteral("self");
    screenState.audio.route = QStringLiteral("picture");
    ScreenStreamDto offer;
    offer.id = 900U;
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
    screenState.stream = offer;
    createResp.stream = offer;
    createResp.screen = screenState;
    transport.createV8Calls_.back().cb(createResp);

    CHECK(ctrl.activeV8PcId() == QStringLiteral("pc-a"));
    CHECK(ctrl.activeV8StreamId() == QStringLiteral("v8-stream-9"));
    CHECK(media.activeStreamId() == 900U);

    // 4. v8 audio route PATCH updates stream and sends canonical audioRoute.
    ctrl.setAudioRoute(QStringLiteral("pc-a"), QStringLiteral("device_only"),
                       QStringLiteral("system_default"));
    REQUIRE(transport.patchV8Calls_.size() == 1U);
    CHECK(transport.patchV8Calls_.back().streamId == QStringLiteral("v8-stream-9"));
    CHECK(transport.patchV8Calls_.back().patch.audioRoute == QStringLiteral("device_only"));

    // 5. v8 input policy, panic mute, and remove viewer dispatch cleanly.
    ctrl.setViewerInputPolicy(QStringLiteral("pc-a"), QStringLiteral("v8-guest"),
                              QStringLiteral("gamepad_only"));
    REQUIRE(transport.inputPolicyCalls_.size() == 1U);
    CHECK(transport.inputPolicyCalls_.back().inputPolicy == QStringLiteral("gamepad_only"));

    ctrl.setRosterPanicMute(QStringLiteral("pc-a"), true);
    REQUIRE(transport.panicCalls_.size() == 1U);
    CHECK(transport.panicCalls_.back().paused);

    ctrl.removeViewerFromStream(QStringLiteral("pc-a"), QStringLiteral("v8-guest"));
    REQUIRE(transport.deleteV8Calls_.size() == 1U);
    CHECK(transport.deleteV8Calls_.back().streamId == QStringLiteral("v8-guest"));

    // 6. Deduped cast targets hide Chromecast duplicate when native Dish TV is present.
    CastTargetDto tv1;
    tv1.id = QStringLiteral("cast:tv1");
    tv1.kind = QStringLiteral("cast");
    tv1.name = QStringLiteral("Living TV");
    tv1.model = QStringLiteral("Chromecast");
    tv1.nativeDish = true;
    tv1.nativeDishName = QStringLiteral("Living TV");
    tv1.nativeDishOnline = true;
    tv1.nativeDishPlatform = QStringLiteral("android_tv");
    tv1.capabilityTier = QStringLiteral("ultra");
    tv1.deviceId = QStringLiteral("tv-1");
    CastTargetDto tv2;
    tv2.id = QStringLiteral("cast:tv2");
    tv2.kind = QStringLiteral("cast");
    tv2.name = QStringLiteral("Bedroom TV");
    tv2.model = QStringLiteral("Chromecast");
    tv2.capabilityTier = QStringLiteral("cast-os");
    castPoller.setTargetsForTest(QStringLiteral("pc-a"), {tv1, tv2});
    const auto deduped = ctrl.dedupedCastTargetsFor(QStringLiteral("pc-a"), false);
    REQUIRE(deduped.size() == 2U);
    CHECK(deduped[0].nativeDish);

    // 7. Leaving own v8 stream while audioRoute == device_only keeps Sound Alone alive on the
    //    same v8 stream; switching audioRoute back to with_stream and leaving clears v8 state.
    ctrl.leaveOwnStream(QStringLiteral("pc-a"));
    REQUIRE(transport.deleteV8Calls_.size() == 2U);
    CHECK(transport.deleteV8Calls_.back().streamId == QStringLiteral("v8-stream-9"));
    CHECK(ctrl.activeV8StreamId() == QStringLiteral("v8-stream-9"));

    ctrl.setAudioRoute(QStringLiteral("pc-a"), QStringLiteral("with_stream"),
                       QStringLiteral("system_default"));
    ctrl.leaveOwnStream(QStringLiteral("pc-a"));
    REQUIRE(transport.deleteV8Calls_.size() == 3U);
    CHECK(ctrl.activeV8StreamId().isEmpty());
}

TEST_CASE("PlayViewModel formats single-slot auto-bind toast with built-in handheld labels (B1)",
          "[composer][screen][multistream][i18n]") {
    dish::test::ensureApp();
    FakeClock clock;
    FakeTimerScheduler scheduler;
    FakeScreenControlTransport transport;
    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);
    MediaPipelineSupervisor media(&transport, std::make_unique<FakeMediaViewerPort>(),
                                  std::make_unique<FakeSystemMediaControlsPort>(), nullptr, nullptr,
                                  &clock, &scheduler);
    MultiStreamController ctrl(&transport, &registry, &media, &castPoller);

    QString lastToast;
    dish::qml::PlayViewModelPorts ports;
    ports.multiStream = &ctrl;
    ports.postActionToast = [&](const QString& msg, const QString&, const QString&,
                                std::function<void()>) { lastToast = msg; };
    dish::qml::PlayViewModel playVm(std::move(ports));

    emit ctrl.autoBindCompleted(QStringLiteral("pc-a"), QStringLiteral("Desk PC"),
                                {QStringLiteral("sdl:0")},
                                {QStringLiteral("Steam Virtual Gamepad")},
                                {dish::models::BuiltInPadKind::SteamDeck}, false);
    CHECK(lastToast == QStringLiteral("This Steam Deck's controls bound to Desk PC"));

    emit ctrl.autoBindCompleted(QStringLiteral("pc-a"), QStringLiteral("Desk PC"),
                                {QStringLiteral("sdl:1")}, {QStringLiteral("Xbox 360 Controller")},
                                {dish::models::BuiltInPadKind::Handheld}, false);
    CHECK(lastToast == QStringLiteral("This handheld's controls bound to Desk PC"));

    emit ctrl.autoBindCompleted(QStringLiteral("pc-a"), QStringLiteral("Desk PC"),
                                {QStringLiteral("sdl:2")}, {QStringLiteral("DualSense")},
                                {dish::models::BuiltInPadKind::None}, false);
    CHECK(lastToast == QStringLiteral("DualSense bound to Desk PC"));
}
