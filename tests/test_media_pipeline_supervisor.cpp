// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/ScreenSessionRegistry.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeMediaViewerPort.h"
#include "fakes/FakeScreenControlTransport.h"
#include "source/screen/CastTargetPoller.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>

#include <memory>

using dish::composer::MediaPipelineSupervisor;
using dish::composer::ScreenSessionRegistry;
using dish::models::ScreenStateDto;
using dish::models::ScreenStreamDto;
using dish::models::StreamAudioDto;
using dish::models::StreamVideoDto;
using dish::source::screen::CastTargetPoller;
using dish::source::screen::MediaStopCause;
using dish::source::screen::MediaViewerPhase;
using dish::test::FakeClock;
using dish::test::FakeDisplayWakePort;
using dish::test::FakeMediaViewerPort;
using dish::test::FakeScreenControlTransport;
using dish::test::FakeSystemMediaControlsPort;
using dish::test::FakeTimerScheduler;

namespace {

ScreenStreamDto makeOffer(std::uint32_t id, const QString& tag, const QString& codec, int fps,
                          bool withAudio) {
    ScreenStreamDto s;
    s.id = id;
    s.port = 9880;
    s.salt = QStringLiteral("a0a1a2a3a4a5a6a7a8a9aaabacadaeaf");
    s.viewerTag = tag;
    s.aead = QStringLiteral("chacha20poly1305");
    s.reportEveryFrames = 4;
    s.maxFrameBytes = 4'194'304;
    StreamVideoDto vid;
    vid.codec = codec;
    vid.width = 2560;
    vid.height = 1440;
    vid.fps = fps;
    vid.displayMode = QStringLiteral("virtual");
    vid.hdr = QStringLiteral("sdr");
    s.video = vid;
    if (withAudio) {
        StreamAudioDto aud;
        aud.codec = QStringLiteral("opus");
        aud.channels = 2;
        aud.sampleRate = 48000;
        aud.frameUs = 5000;
        aud.soundStrategy = QStringLiteral("virtual_sink");
        s.audio = aud;
    }
    return s;
}

} // namespace

TEST_CASE("MediaPipelineSupervisor builds offers, tracks 2 s loss window, display wake, and SMTC",
          "[composer][screen][media]") {
    dish::test::ensureApp();
    FakeClock clock(50'000, 5'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeScreenControlTransport transport;
    transport.addPc(QStringLiteral("pc-1"), QStringLiteral("Desk PC"), QStringLiteral("10.0.0.5"));
    CastTargetPoller castPoller(&transport, &scheduler);
    ScreenSessionRegistry registry(&transport, &castPoller, &clock, &scheduler);

    auto viewerOwned = std::make_unique<FakeMediaViewerPort>();
    auto* viewer = viewerOwned.get();
    auto smtcOwned = std::make_unique<FakeSystemMediaControlsPort>();
    auto* smtc = smtcOwned.get();
    FakeDisplayWakePort displayWake;

    MediaPipelineSupervisor media(&transport, std::move(viewerOwned), std::move(smtcOwned),
                                  &displayWake, nullptr, &clock, &scheduler);

    // 1. buildViewerDto binds viewer lazily, caches probed video caps, and fills display/link info.
    const auto dto = media.buildViewerDto(QStringLiteral("pc-1"));
    REQUIRE(dto.has_value());
    CHECK(dto->port == viewer->boundPort);
    CHECK(dto->link == QStringLiteral("ethernet"));
    CHECK(dto->video.size() == 2);
    CHECK(viewer->probeCapsCalls == 1);
    CHECK(media.buildViewerDto(QStringLiteral("pc-1")).has_value());
    CHECK(viewer->probeCapsCalls == 1); // probed once

    // 2. Open stream from offer and verify 4 Hz poll -> first frame, 2 s loss window, 2 Hz
    // statsTick.
    int firstFrameCount = 0;
    int statsTicks = 0;
    QObject::connect(&media, &MediaPipelineSupervisor::firstFrameClearedSettingsTransients, &media,
                     [&] { ++firstFrameCount; });
    QObject::connect(&media, &MediaPipelineSupervisor::statsTick, &media, [&] { ++statsTicks; });

    const auto offer =
        makeOffer(500U, QString::fromStdString(viewer->tag), QStringLiteral("hevc"), 120, true);
    ScreenStateDto state;
    state.video.on = QStringLiteral("self");
    state.audio.on = QStringLiteral("self");
    state.audio.route = QStringLiteral("picture");
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-1"), offer, true, true, &state));
    CHECK(media.activeStreamId() == 500U);
    CHECK(media.playWindowOpen());
    CHECK(viewer->openCalls == 1);

    // Visible unminimized Play window holds display awake while frames are arriving.
    media.setPlayWindowState(true, false);
    CHECK(displayWake.held);

    // First reading establishes baseline loss sample and firstFrame signal.
    viewer->reading.phase = MediaViewerPhase::Streaming;
    viewer->reading.framesShown = 10U;
    viewer->reading.framesLost = 0U;
    viewer->reading.videoWidth = 2560U;
    viewer->reading.videoHeight = 1440U;
    viewer->reading.shownPerSecond = 120U;
    viewer->reading.latencyUs = 6'500ULL;
    viewer->reading.lastFrameUs = clock.steadyNowUs();
    clock.advanceMs(250);
    media.pollViewerOnceForTest();
    CHECK(firstFrameCount == 1);
    CHECK(statsTicks == 1);

    // Second reading 500 ms later with 2 lost out of 20 frames -> 10.0% loss.
    clock.advanceMs(500);
    viewer->reading.framesShown = 28U;
    viewer->reading.framesLost = 2U;
    viewer->reading.lastFrameUs = clock.steadyNowUs();
    media.pollViewerOnceForTest();
    const auto view = media.playWindowView(registry, QString(), QString(), QString(), QString());
    CHECK(view.hasFirstFrame);
    CHECK(view.hasLossSample);
    CHECK(view.lossPercent > 9.9);
    CHECK(view.lossPercent < 10.1);
    CHECK(statsTicks == 2);

    // 3. Reconfiguring the same stream id updates decoder codec/HDR without reopening UDP viewer.
    auto hdrOffer =
        makeOffer(500U, QString::fromStdString(viewer->tag), QStringLiteral("av1"), 144, true);
    hdrOffer.video->hdr = QStringLiteral("hdr10");
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-1"), hdrOffer, true, true, &state));
    CHECK(viewer->openCalls == 1);
    CHECK(viewer->reconfigureCalls == 1);
    CHECK(viewer->lastCodec == "av1");
    CHECK(viewer->lastHdr10);
    CHECK(viewer->lastTargetFps == 144U);

    // 4. Sound-alone drives SMTC playing state and reports soundAlonePcId.
    REQUIRE(media.openOrUpdateFromOffer(QStringLiteral("pc-1"), offer, false, true, &state));
    media.updateSmtcState();
    CHECK(media.soundAlonePcId() == QStringLiteral("pc-1"));
    CHECK(smtc->active);
    CHECK(smtc->playing);

    // 5. DecoderSpent & Silent signals emit cleanly; closeForQuit releases display wake & SMTC.
    int endedSignals = 0;
    int silentSignals = 0;
    QObject::connect(&media, &MediaPipelineSupervisor::streamEnded, &media,
                     [&](const QString&, std::uint32_t, std::uint8_t) { ++endedSignals; });
    QObject::connect(&media, &MediaPipelineSupervisor::streamSilent, &media,
                     [&](const QString&) { ++silentSignals; });

    viewer->reading.phase = MediaViewerPhase::Silent;
    clock.advanceMs(250);
    media.pollViewerOnceForTest();
    CHECK(silentSignals == 1);
    // Cooldown suppresses immediate repeat within 3 s.
    clock.advanceMs(500);
    media.pollViewerOnceForTest();
    CHECK(silentSignals == 1);

    viewer->reading.phase = MediaViewerPhase::Ended;
    viewer->reading.endReason = 4U;
    media.pollViewerOnceForTest();
    CHECK(endedSignals == 1);

    media.closeForQuit();
    CHECK_FALSE(displayWake.held);
    CHECK(smtc->detachCalls >= 1);
    CHECK(viewer->closeCalls == 1);
}
