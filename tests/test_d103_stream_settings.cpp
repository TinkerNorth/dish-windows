// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unit tests for D-103 Global, Per-PC, Per-Game & Live Mid-Stream Video, HDR,
// Refresh, Codec, Audio, and Display Strategy settings; target-monitor Auto
// display resolution (ultrawide / 5K / 240 Hz / fractional refresh / HDR);
// FrameHdrTracker HDR10 -> SDR mid-stream revert; lock-free ScreenVideoSink
// Hdr10MasteringMetadata mailbox; dynamic LaneReceiver FPS late-threshold;
// Protocol 7 quickSettings JSON wire serialization; and sparse QSettings stores.

#include "Models/Models.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/screen/HdrColorMath.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/ScreenVideoFrame.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>

#include <array>
#include <cstdint>
#include <memory>

namespace {

using namespace dish;

} // namespace

TEST_CASE("D-103 4-layer settings cascade resolves Global -> Per-PC -> Per-Game -> Live cleanly",
          "[d103][settings]") {
    screen::DisplayProbeInfo display{};
    display.width = 3440;
    display.height = 1440;
    display.refreshRateX100 = 14386;
    display.refreshHz = 144;
    display.hdrCapable = true;
    display.hdrActive = true;
    display.audioChannels = 6;

    screen::HostStreamCapabilities hostCaps{};
    hostCaps.supportsHdr = true;
    hostCaps.supportsChroma444 = true;
    hostCaps.maxAudioChannels = 8;

    // 1. All-Auto matches the target display's exact ultrawide pixels, fractional
    //    refreshRateX100, HDR10, and WASAPI 5.1 mix channels.
    const auto allAuto = screen::resolveStreamSettings({}, {}, {}, {}, display, hostCaps);
    CHECK(allAuto.resolution == "auto");
    CHECK(allAuto.effectiveWidth == 3440);
    CHECK(allAuto.effectiveHeight == 1440);
    CHECK(allAuto.effectiveFps == 144);
    CHECK(allAuto.effectiveRefreshRateX100 == 14386);
    CHECK(allAuto.effectiveHdr10);
    CHECK(allAuto.effectiveAudioChannels == 6);
    CHECK(allAuto.effectivePacingMode == "lowest_latency");
    CHECK(allAuto.resolutionSource == screen::StreamSettingSource::Auto);
    CHECK(allAuto.refreshRateSource == screen::StreamSettingSource::Auto);
    CHECK(allAuto.hdrSource == screen::StreamSettingSource::Auto);
    CHECK(allAuto.audioChannelsSource == screen::StreamSettingSource::Auto);

    // 2. Sparse cascade: Global sets 120 Hz + balanced pacing, Per-PC sets AV1 +
    //    80 Mbps, Per-Game overrides HDR off + 240 Hz, Live temporarily sets
    //    resolution 1080p AND overrides maxBitrateKbps explicitly back to 0 (Auto).
    screen::StreamSettingsOverrides global;
    global.refreshRateHz = 120;
    global.pacingMode = "balanced";

    screen::StreamSettingsOverrides perPc;
    perPc.codec = "av1";
    perPc.maxBitrateKbps = 80000;

    screen::StreamSettingsOverrides perGame;
    perGame.hdr = "off";
    perGame.refreshRateHz = 240;

    screen::StreamSettingsOverrides live;
    live.resolution = "1080p";
    live.maxBitrateKbps = 0; // explicit override back to Auto!

    const auto r = screen::resolveStreamSettings(global, perPc, perGame, live, display, hostCaps);
    CHECK(r.resolution == "1080p");
    CHECK(r.effectiveWidth == 1920);
    CHECK(r.effectiveHeight == 1080);
    CHECK(r.resolutionSource == screen::StreamSettingSource::Live);

    CHECK(r.refreshRateHz == 240);
    CHECK(r.effectiveFps == 240);
    CHECK(r.effectiveRefreshRateX100 == 24000);
    CHECK(r.refreshRateSource == screen::StreamSettingSource::PerGame);

    CHECK(r.hdr == "off");
    CHECK_FALSE(r.effectiveHdr10);
    CHECK(r.hdrSource == screen::StreamSettingSource::PerGame);

    CHECK(r.maxBitrateKbps == 0);
    CHECK(r.maxBitrateSource == screen::StreamSettingSource::Live);

    CHECK(r.codec == "av1");
    CHECK(r.codecSource == screen::StreamSettingSource::PerPc);

    CHECK(r.pacingMode == "balanced");
    CHECK(r.effectivePacingMode == "balanced");
    CHECK(r.pacingModeSource == screen::StreamSettingSource::Global);

    CHECK(r.audioChannels == 0);
    CHECK(r.effectiveAudioChannels == 6);
    CHECK(r.audioChannelsSource == screen::StreamSettingSource::Auto);
}

TEST_CASE("D-103 Auto display summary, 5K/ultrawide preservation, HDR-capable vs active, bitrate",
          "[d103][display]") {
    screen::DisplayProbeInfo fiveK{};
    fiveK.width = 5120;
    fiveK.height = 2880;
    fiveK.refreshHz = 120;
    fiveK.refreshRateX100 = 12000;
    fiveK.hdrCapable = true;
    fiveK.hdrActive = false; // capable hardware, but Windows HDR currently off
    fiveK.audioChannels = 8;

    const auto dims = screen::resolveResolutionDimensions("native", fiveK);
    CHECK(dims.width == 5120);
    CHECK(dims.height == 2880);

    // HDR Auto stays SDR while Windows HDR is inactive, while HDR On requests HDR10.
    const auto autoRes = screen::resolveStreamSettings({}, {}, {}, {}, fiveK);
    CHECK_FALSE(autoRes.effectiveHdr10);
    CHECK(autoRes.effectiveAudioChannels == 8);

    screen::StreamSettingsOverrides forceHdr;
    forceHdr.hdr = "on";
    const auto forcedRes = screen::resolveStreamSettings(forceHdr, {}, {}, {}, fiveK);
    CHECK(forcedRes.effectiveHdr10);

    // Summary string distinguishes HDR10, HDR ready, and SDR cleanly with zero em dashes.
    CHECK(screen::formatAutoDisplaySummary(fiveK).find("5120") != std::string::npos);
    CHECK(screen::formatAutoDisplaySummary(fiveK).find("HDR ready") != std::string::npos);
    CHECK(screen::formatAutoDisplaySummary(fiveK).find("\xE2\x80\x94") == std::string::npos);

    fiveK.hdrActive = true;
    CHECK(screen::formatAutoDisplaySummary(fiveK).find("HDR10") != std::string::npos);

    fiveK.hdrCapable = false;
    fiveK.hdrActive = false;
    CHECK(screen::formatAutoDisplaySummary(fiveK).find("SDR") != std::string::npos);

    // Smart Moonlight Auto bitrate scales monotonically with resolution, FPS, HDR10, and 4:4:4.
    const int br1080p60 = screen::autoMoonlightBitrateKbps(1920, 1080, 60, false, false);
    const int br4k120 = screen::autoMoonlightBitrateKbps(3840, 2160, 120, false, false);
    const int br4k120Hdr = screen::autoMoonlightBitrateKbps(3840, 2160, 120, true, false);
    const int br4k120Hdr444 = screen::autoMoonlightBitrateKbps(3840, 2160, 120, true, true);
    CHECK(br1080p60 >= 15000);
    CHECK(br4k120 > br1080p60);
    CHECK(br4k120Hdr > br4k120);
    CHECK(br4k120Hdr444 >= br4k120Hdr);
    CHECK(br4k120Hdr444 <= 150000);
}

TEST_CASE("D-103 live apply classifier distinguishes ClientOnly and Fast Path 1/2/3",
          "[d103][live]") {
    screen::DisplayProbeInfo d{};
    const auto base = screen::resolveStreamSettings({}, {}, {}, {}, d);

    // Identical settings -> None.
    CHECK(screen::classifyLiveSettingsChange(base, base) == screen::LiveApplyPath::None);

    // Pacing / sessionMode only -> ClientOnly.
    screen::StreamSettingsOverrides pacing;
    pacing.pacingMode = "smooth";
    const auto rPacing = screen::resolveStreamSettings({}, {}, {}, pacing, d);
    CHECK(screen::classifyLiveSettingsChange(base, rPacing) == screen::LiveApplyPath::ClientOnly);

    // Bitrate only -> FastPath1 (silent ABR update).
    screen::StreamSettingsOverrides br;
    br.maxBitrateKbps = 50000;
    const auto rBr = screen::resolveStreamSettings({}, {}, {}, br, d);
    CHECK(screen::classifyLiveSettingsChange(base, rBr) == screen::LiveApplyPath::FastPath1);

    // Resolution / FPS / HDR -> FastPath2 ("Applying…").
    screen::StreamSettingsOverrides fps;
    fps.refreshRateHz = 144;
    const auto rFps = screen::resolveStreamSettings({}, {}, {}, fps, d);
    CHECK(screen::classifyLiveSettingsChange(base, rFps) == screen::LiveApplyPath::FastPath2);

    // Codec / chroma / audio / displayStrategy -> FastPath3 ("Switching…").
    screen::StreamSettingsOverrides strat;
    strat.displayStrategy = "physical";
    const auto rStrat = screen::resolveStreamSettings({}, {}, {}, strat, d);
    CHECK(screen::classifyLiveSettingsChange(base, rStrat) == screen::LiveApplyPath::FastPath3);

    screen::StreamSettingsOverrides chroma;
    chroma.chroma = "444";
    const auto rChroma = screen::resolveStreamSettings({}, {}, {}, chroma, d);
    CHECK(screen::classifyLiveSettingsChange(base, rChroma) == screen::LiveApplyPath::FastPath3);
}

TEST_CASE("P0 FrameHdrTracker reverts HDR10 -> SDR cleanly mid-stream without sticky latch",
          "[p0][d103][hdr]") {
    screen::FrameHdrTracker tracker(false);
    CHECK_FALSE(tracker.preferHdr10());

    // Stream starts in HDR10.
    tracker.recordFrame(1U, true);
    CHECK(tracker.preferHdr10());
    CHECK(tracker.resolveFrameHdr(1U, false));

    // Mid-stream switch back to SDR: preferHdr10 MUST immediately revert to false
    // AND must NOT be overridden by a stale P010 formatReportedHdr10 flag!
    tracker.recordFrame(2U, false);
    CHECK_FALSE(tracker.preferHdr10());
    CHECK_FALSE(tracker.resolveFrameHdr(2U, true));
    // Unseen future frame inherits current SDR state even if decoder format lags.
    CHECK_FALSE(tracker.resolveFrameHdr(3U, true));

    // Switching back to HDR10 later works cleanly too.
    tracker.recordFrame(4U, true);
    CHECK(tracker.preferHdr10());
    CHECK(tracker.resolveFrameHdr(4U, false));
}

TEST_CASE("P1 ScreenVideoSink lock-free Hdr10MasteringMetadata mailbox & 0x010E decode",
          "[p1][d103][hdr]") {
    // Moonlight 0x010E HDR_MODE packet with full 24-byte mastering metadata payload.
    std::array<std::uint8_t, 29> pkt{};
    pkt[0] = 0x0EU;
    pkt[1] = 0x01U; // type = 0x010E LE
    pkt[2] = 25U;
    pkt[3] = 0U; // payload len = 25 (1 enabled + 24 metadata)
    pkt[4] = 1U; // enabled = true
    // displayPrimaries[0..2] (x, y) + whitePoint (x, y) + maxLum + minLum + maxCLL + maxFALL
    auto putLe16 = [&](std::size_t off, std::uint16_t v) {
        pkt[off] = static_cast<std::uint8_t>(v & 0xFFU);
        pkt[off + 1U] = static_cast<std::uint8_t>(v >> 8U);
    };
    putLe16(5U, 34000U);  // red X
    putLe16(7U, 16000U);  // red Y
    putLe16(9U, 13250U);  // green X
    putLe16(11U, 34500U); // green Y
    putLe16(13U, 7500U);  // blue X
    putLe16(15U, 3000U);  // blue Y
    putLe16(17U, 15635U); // white X
    putLe16(19U, 16450U); // white Y
    putLe16(21U, 1000U);  // maxDisplayLuminance (nits)
    putLe16(23U, 50U);    // minDisplayLuminance (0.005 nits)
    putLe16(25U, 800U);   // maxContentLightLevel
    putLe16(27U, 400U);   // maxFrameAverageLightLevel

    const auto ev = moonlight::decodeServerEvent(pkt.data(), pkt.size());
    REQUIRE(ev.has_value());
    CHECK(ev->type == moonlight::ServerEventType::HdrMode);
    CHECK(ev->hdrMode.enabled);
    CHECK(ev->hdrMode.hasMetadata);
    CHECK(ev->hdrMode.metadata.maxDisplayLuminance == 1000U);
    CHECK(ev->hdrMode.metadata.maxContentLightLevel == 800U);

    // Publish through ScreenVideoSink's lock-free Seqlock mailbox and verify clear().
    source::screen::ScreenVideoSink sink;
    CHECK_FALSE(sink.hdrMetadata().valid);
    const std::uint32_t epoch0 = sink.hdrMetadataEpoch();

    screen::Hdr10MasteringMetadata meta{};
    meta.valid = true;
    meta.redPrimaryX = 34000U;
    meta.maxDisplayLuminance = 1000U;
    meta.maxContentLightLevel = 800U;
    sink.setHdrMetadata(meta);
    CHECK(sink.hdrMetadataEpoch() != epoch0);
    const auto readBack = sink.hdrMetadata();
    CHECK(readBack == meta);

    sink.clear();
    CHECK_FALSE(sink.hdrMetadata().valid);
}

TEST_CASE("P1 LaneReceiver updates lateThresholdUs dynamically when stream FPS changes",
          "[p1][d103][screen]") {
    REQUIRE(screen::initMediaCrypto());
    screen::StreamOffer offer{};
    offer.streamId = 1U;
    offer.cipher = screen::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 1024U * 1024U;
    offer.fps = 60U;

    screen::StreamKeys keys{};
    keys.up.data()[0] = 0x11U;
    keys.down.data()[0] = 0x22U;

    screen::DecoderLink decoder;
    screen::SoundLink sound;
    screen::ViewerCounters counters;
    screen::LanePort port{};

    screen::LaneReceiver receiver(offer, keys, decoder, sound, counters, port);
    REQUIRE(receiver.isArmed());
    CHECK(receiver.frameIntervalUs() == 16'666ULL);
    CHECK(receiver.lateThresholdUs() == 16'666ULL);

    // Switch live to 30 fps -> lateThresholdUs rises to 33333 us on settle().
    receiver.setTargetFps(30U);
    receiver.settle(1'000ULL);
    CHECK(receiver.frameIntervalUs() == 33'333ULL);
    CHECK(receiver.lateThresholdUs() == 33'333ULL);

    // Switch live to 240 fps -> frameIntervalUs drops to 4166 us, lateThresholdUs clamps at 10 ms.
    receiver.setTargetFps(240U);
    receiver.settle(2'000ULL);
    CHECK(receiver.frameIntervalUs() == 4'166ULL);
    CHECK(receiver.lateThresholdUs() == screen::LaneReceiver::kLateMinUs);
}

TEST_CASE("D-103 Protocol 7 ScreenPostDto serializes maxBitrateKbps=0 and audioChannels=0 cleanly",
          "[d103][models][wire]") {
    models::ScreenQuickSettingsPostDto qs;
    qs.maxBitrateKbps = 0; // explicit Auto reset must NOT be stripped!
    qs.audioChannels = 0;  // explicit Auto reset must NOT be stripped!
    qs.maxFps = 144;
    qs.hdr = QStringLiteral("on");
    qs.chroma = QStringLiteral("444");
    qs.displayStrategy = QStringLiteral("virtual");

    models::ScreenPostDto post;
    post.keep = 42U;
    post.sessionMode = QStringLiteral("desktop");
    post.quickSettings = qs;

    const QJsonObject json = post.toJson();
    CHECK(json.value(QStringLiteral("keep")).toInt() == 42);
    CHECK(json.value(QStringLiteral("sessionMode")).toString() == QLatin1String("desktop"));
    REQUIRE(json.contains(QStringLiteral("quickSettings")));
    const QJsonObject qsObj = json.value(QStringLiteral("quickSettings")).toObject();
    CHECK(qsObj.contains(QStringLiteral("maxBitrateKbps")));
    CHECK(qsObj.value(QStringLiteral("maxBitrateKbps")).toInt(-1) == 0);
    CHECK(qsObj.contains(QStringLiteral("audioChannels")));
    CHECK(qsObj.value(QStringLiteral("audioChannels")).toInt(-1) == 0);
    CHECK(qsObj.value(QStringLiteral("maxFps")).toInt() == 144);
    CHECK(qsObj.value(QStringLiteral("hdr")).toString() == QLatin1String("on"));
    CHECK(qsObj.value(QStringLiteral("chroma")).toString() == QLatin1String("444"));
    CHECK(qsObj.value(QStringLiteral("displayStrategy")).toString() == QLatin1String("virtual"));
    // Untouched optional fields stay omitted (sparse).
    CHECK_FALSE(qsObj.contains(QStringLiteral("codec")));
    CHECK_FALSE(qsObj.contains(QStringLiteral("maxWidth")));
}

TEST_CASE("D-103 sparse Global, Per-PC (with legacy migration), and Per-Game QSettings stores",
          "[d103][store]") {
    QTemporaryDir tmpDir;
    REQUIRE(tmpDir.isValid());
    auto settings = std::make_shared<QSettings>(tmpDir.filePath(QStringLiteral("d103.ini")),
                                                QSettings::IniFormat);

    // 1. Global store strips redundant Auto values and round-trips overrides.
    source::GlobalStreamSettingsStore globalStore(settings);
    CHECK(globalStore.load().isEmpty());
    screen::StreamSettingsOverrides g;
    g.resolution = "auto"; // redundant at Global
    g.refreshRateHz = 165;
    g.hdr = "on";
    globalStore.save(g);
    const auto gLoaded = globalStore.load();
    CHECK_FALSE(gLoaded.resolution.has_value());
    REQUIRE(gLoaded.refreshRateHz.has_value());
    CHECK(*gLoaded.refreshRateHz == 165);
    REQUIRE(gLoaded.hdr.has_value());
    CHECK(*gLoaded.hdr == "on");
    globalStore.reset();
    CHECK(globalStore.load().isEmpty());

    // 2. Per-PC store migrates legacy D-101 stream_quick_settings/ transparently.
    source::StreamQuickSettingsStore legacyStore(settings);
    screen::StreamQuickSettings legacyQs;
    legacyQs.maxWidth = 2560;
    legacyQs.maxHeight = 1440;
    legacyQs.maxFps = 120;
    legacyQs.codec = "hevc";
    legacyStore.saveSettings(QStringLiteral("mid:den/1"), legacyQs);

    source::PerPcStreamSettingsStore perPcStore(settings);
    const auto migrated = perPcStore.overridesFor(QStringLiteral("mid:den/1"));
    REQUIRE(migrated.resolution.has_value());
    CHECK(*migrated.resolution == "1440p");
    REQUIRE(migrated.refreshRateHz.has_value());
    CHECK(*migrated.refreshRateHz == 120);
    REQUIRE(migrated.codec.has_value());
    CHECK(*migrated.codec == "hevc");

    // 3. Per-Game store safely handles special characters in pcId/appId and lists customized IDs.
    source::PerGameStreamSettingsStore perGameStore(settings);
    const QString pcId = QStringLiteral("mid:pc/alpha:1");
    const QString appId = QStringLiteral("steam:1091500/cyberpunk");
    screen::StreamSettingsOverrides gameOv;
    gameOv.hdr = "off";
    gameOv.refreshRateHz = 0; // explicit Auto override MUST survive at Per-Game tier!
    perGameStore.saveOverrides(pcId, appId, gameOv);
    CHECK(perGameStore.hasOverrides(pcId, appId));
    const auto gameLoaded = perGameStore.overridesFor(pcId, appId);
    REQUIRE(gameLoaded.hdr.has_value());
    CHECK(*gameLoaded.hdr == "off");
    REQUIRE(gameLoaded.refreshRateHz.has_value());
    CHECK(*gameLoaded.refreshRateHz == 0);
    const QSet<QString> customIds = perGameStore.customizedAppIdsForPc(pcId);
    CHECK(customIds.contains(appId));

    perGameStore.resetOverrides(pcId, appId);
    CHECK_FALSE(perGameStore.hasOverrides(pcId, appId));
    CHECK(perGameStore.customizedAppIdsForPc(pcId).isEmpty());
}
