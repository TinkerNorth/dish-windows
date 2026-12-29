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

TEST_CASE("D-103 live apply classifier distinguishes Fast Path 1/2/3 including pacing & mode",
          "[d103][live]") {
    screen::DisplayProbeInfo d{};
    const auto base = screen::resolveStreamSettings({}, {}, {}, {}, d);

    // Identical settings -> None.
    CHECK(screen::classifyLiveSettingsChange(base, base) == screen::LiveApplyPath::None);

    // Pacing -> FastPath1 (RateTuning: sends live POST /api/screen { keep, quickSettings }).
    screen::StreamSettingsOverrides pacing;
    pacing.pacingMode = "smooth";
    const auto rPacing = screen::resolveStreamSettings({}, {}, {}, pacing, d);
    CHECK(screen::classifyLiveSettingsChange(base, rPacing) == screen::LiveApplyPath::FastPath1);

    // Bitrate only -> FastPath1 (silent ABR update).
    screen::StreamSettingsOverrides br;
    br.maxBitrateKbps = 50000;
    const auto rBr = screen::resolveStreamSettings({}, {}, {}, br, d);
    CHECK(screen::classifyLiveSettingsChange(base, rBr) == screen::LiveApplyPath::FastPath1);

    // Resolution / FPS / HDR / sessionMode -> FastPath2 ("Applying…").
    screen::StreamSettingsOverrides fps;
    fps.refreshRateHz = 144;
    const auto rFps = screen::resolveStreamSettings({}, {}, {}, fps, d);
    CHECK(screen::classifyLiveSettingsChange(base, rFps) == screen::LiveApplyPath::FastPath2);

    screen::StreamSettingsOverrides mode;
    mode.sessionMode = "desktop";
    const auto rMode = screen::resolveStreamSettings({}, {}, {}, mode, d);
    CHECK(screen::classifyLiveSettingsChange(base, rMode) == screen::LiveApplyPath::FastPath2);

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

TEST_CASE("D-103 sparse mergeFrom preserves untouched inheritance on live delta promotion",
          "[d103][settings][sparse]") {
    screen::DisplayProbeInfo d{};
    screen::StreamSettingsOverrides global;
    global.hdr = "on";
    global.pacingMode = "balanced";

    screen::StreamSettingsOverrides perPc;
    perPc.codec = "av1";

    screen::StreamSettingsOverrides perGame;
    perGame.maxBitrateKbps = 100000;

    // User taps ONLY 144 Hz in the live drawer.
    screen::StreamSettingsOverrides liveDelta;
    liveDelta.refreshRateHz = 144;

    // Promoting liveDelta to Per-Game must merge ONLY refreshRateHz and keep
    // hdr, pacingMode, and codec inheriting from Global / Per-PC.
    perGame.mergeFrom(liveDelta);
    CHECK(perGame.overrideCount() == 2);
    REQUIRE(perGame.maxBitrateKbps.has_value());
    CHECK(*perGame.maxBitrateKbps == 100000);
    REQUIRE(perGame.refreshRateHz.has_value());
    CHECK(*perGame.refreshRateHz == 144);
    CHECK_FALSE(perGame.hdr.has_value());
    CHECK_FALSE(perGame.codec.has_value());
    CHECK_FALSE(perGame.pacingMode.has_value());

    const auto resolved = screen::resolveStreamSettings(global, perPc, perGame, {}, d);
    CHECK(resolved.hdr == "on");
    CHECK(resolved.hdrSource == screen::StreamSettingSource::Global);
    CHECK(resolved.codec == "av1");
    CHECK(resolved.codecSource == screen::StreamSettingSource::PerPc);
    CHECK(resolved.refreshRateHz == 144);
    CHECK(resolved.refreshRateSource == screen::StreamSettingSource::PerGame);
}

TEST_CASE("D-103 host capabilities gate chroma 4:4:4 honestly and clamp virtual display envelope",
          "[d103][capabilities]") {
    screen::DisplayProbeInfo fiveK{};
    fiveK.width = 5120;
    fiveK.height = 2880;
    fiveK.refreshHz = 240;
    fiveK.refreshRateX100 = 24000;

    screen::HostStreamCapabilities caps{};
    caps.supportsChroma444 = false;
    caps.supportsVirtualDisplay = true;
    caps.virtualDisplayMaxWidth = 3840;
    caps.virtualDisplayMaxHeight = 2160;
    caps.virtualDisplayMaxRefreshHz = 120;
    caps.physicalMaxRefreshHz = 60;

    screen::StreamSettingsOverrides req;
    req.chroma = "444";
    const auto clamped = screen::resolveStreamSettings(req, {}, {}, {}, fiveK, caps);
    CHECK(clamped.effectiveChroma == "420");
    CHECK(clamped.effectiveWidth == 3840);
    CHECK(clamped.effectiveHeight == 2160);
    CHECK(clamped.effectiveFps == 120);
    CHECK(clamped.effectiveRefreshRateX100 == 12000);

    // Physical display strategy clamps against physicalMaxRefreshHz instead.
    req.displayStrategy = "physical";
    const auto phys = screen::resolveStreamSettings(req, {}, {}, {}, fiveK, caps);
    CHECK(phys.effectiveFps == 60);
    CHECK(phys.effectiveWidth == 5120);
    CHECK(phys.effectiveHeight == 2880);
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

    // Publish through ScreenVideoSink's lock-free Seqlock mailbox and verify
    // atomic tryReadHdrMetadata + clear().
    source::screen::ScreenVideoSink sink;
    CHECK_FALSE(sink.hdrMetadata().valid);
    screen::Hdr10MasteringMetadata initialMeta{};
    std::uint64_t epoch0 = 999ULL;
    REQUIRE(sink.tryReadHdrMetadata(initialMeta, epoch0));
    CHECK_FALSE(initialMeta.valid);

    screen::Hdr10MasteringMetadata meta{};
    meta.valid = true;
    meta.redPrimaryX = 34000U;
    meta.maxDisplayLuminance = 1000U;
    meta.maxContentLightLevel = 800U;
    sink.setHdrMetadata(meta);
    screen::Hdr10MasteringMetadata readBack{};
    std::uint64_t epoch1 = 0ULL;
    REQUIRE(sink.tryReadHdrMetadata(readBack, epoch1));
    CHECK(epoch1 > epoch0);
    CHECK(readBack == meta);
    CHECK(sink.hdrMetadata() == meta);

    sink.clear();
    screen::Hdr10MasteringMetadata clearedMeta{};
    std::uint64_t epoch2 = 0ULL;
    REQUIRE(sink.tryReadHdrMetadata(clearedMeta, epoch2));
    CHECK(epoch2 > epoch1);
    CHECK_FALSE(clearedMeta.valid);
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
    // ERR-WIRE-05: canonical wire HDR token is "hdr10" | "sdr" | "auto" (never "on" | "off").
    CHECK(qsObj.value(QStringLiteral("hdr")).toString() == QLatin1String("hdr10"));
    CHECK(qsObj.value(QStringLiteral("chroma")).toString() == QLatin1String("444"));
    CHECK(qsObj.value(QStringLiteral("displayStrategy")).toString() == QLatin1String("virtual"));
    // Untouched optional fields stay omitted (sparse).
    CHECK_FALSE(qsObj.contains(QStringLiteral("codec")));
    CHECK_FALSE(qsObj.contains(QStringLiteral("maxWidth")));

    // Resetting sessionMode back to "auto" must serialize explicitly.
    models::ScreenPostDto resetMode;
    resetMode.keep = 42U;
    resetMode.sessionMode = QStringLiteral("auto");
    CHECK(resetMode.toJson().value(QStringLiteral("sessionMode")).toString() ==
          QLatin1String("auto"));

    // ViewerVideoDto emits Satellite's chroma array (never chroma444) and
    // ViewerDto emits explicit liveCodecSwitch: false.
    models::ViewerDto viewer{};
    viewer.port = 55000;
    viewer.salt = QStringLiteral("00112233445566778899aabbccddeeff");
    models::ViewerVideoDto v420{};
    v420.codec = QStringLiteral("hevc");
    v420.maxWidth = 3840;
    v420.maxHeight = 2160;
    v420.maxFps = 120;
    v420.hdr10 = true;
    v420.chroma444 = false;
    models::ViewerVideoDto v444 = v420;
    v444.chroma444 = true;
    viewer.video = {v420, v444};
    viewer.display = models::ViewerDisplayDto{3840, 2160, 120, true, 1000};
    viewer.audio = models::ViewerAudioDto{{QStringLiteral("opus")}, 6};
    viewer.aead = {QStringLiteral("aes256gcm")};
    viewer.link = QStringLiteral("wifi");

    const QJsonObject vj = viewer.toJson();
    CHECK(vj.contains(QStringLiteral("liveCodecSwitch")));
    CHECK_FALSE(vj.value(QStringLiteral("liveCodecSwitch")).toBool(true));
    const QJsonArray vids = vj.value(QStringLiteral("video")).toArray();
    REQUIRE(vids.size() == 2);
    CHECK_FALSE(vids[0].toObject().contains(QStringLiteral("chroma444")));
    const QJsonArray c0 = vids[0].toObject().value(QStringLiteral("chroma")).toArray();
    REQUIRE(c0.size() == 1);
    CHECK(c0[0].toString() == QLatin1String("420"));
    const QJsonArray c1 = vids[1].toObject().value(QStringLiteral("chroma")).toArray();
    REQUIRE(c1.size() == 2);
    CHECK(c1[0].toString() == QLatin1String("420"));
    CHECK(c1[1].toString() == QLatin1String("444"));
}

TEST_CASE("D-103 HostScreenCapabilitiesDto parses Satellite D-103 capability fields",
          "[d103][models][capabilities]") {
    const QByteArray payload = R"json({
        "supported": true,
        "available": true,
        "hdr10Supported": true,
        "codecs": ["h264", "hevc", "av1"],
        "encoders": ["nvenc", "amf"],
        "chroma444": true,
        "pyrowave": true,
        "virtualDisplayMaxWidth": 3840,
        "virtualDisplayMaxHeight": 2160,
        "virtualDisplayMaxRefreshHz": 240,
        "physicalMaxRefreshHz": 165,
        "liveReconfigureSupported": false,
        "pacingModes": ["lowest_latency", "balanced", "smooth"],
        "maxAudioChannels": 8
    })json";

    const QJsonObject obj = QJsonDocument::fromJson(payload).object();
    const auto dto = models::HostScreenCapabilitiesDto::fromJson(obj);
    CHECK(dto.hasD103Capabilities);
    CHECK(dto.codecs ==
          QStringList{QStringLiteral("h264"), QStringLiteral("hevc"), QStringLiteral("av1")});
    CHECK(dto.encoders == QStringList{QStringLiteral("nvenc"), QStringLiteral("amf")});
    CHECK(dto.chroma444);
    CHECK(dto.pyrowave);
    CHECK(dto.virtualDisplayMaxWidth == 3840);
    CHECK(dto.virtualDisplayMaxHeight == 2160);
    CHECK(dto.virtualDisplayMaxRefreshHz == 240);
    CHECK(dto.physicalMaxRefreshHz == 165);
    CHECK(dto.hasLiveReconfigureField);
    CHECK_FALSE(dto.liveReconfigureSupported);
    CHECK(dto.pacingModes == QStringList{QStringLiteral("lowest_latency"),
                                         QStringLiteral("balanced"), QStringLiteral("smooth")});
    CHECK(dto.maxAudioChannels == 8);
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

TEST_CASE("Audio stream soundStrategy cascade, FastPath1 classification, JSON wire, and Satellite "
          "Auto bitrate estimate",
          "[d103][audio][bitrate]") {
    screen::DisplayProbeInfo display{};
    display.width = 2560;
    display.height = 1440;
    display.refreshHz = 120;
    display.refreshRateX100 = 12000;

    screen::HostStreamCapabilities caps{};
    caps.supportsAv1 = false;
    caps.supportsHevc = true;

    const auto base = screen::resolveStreamSettings({}, {}, {}, {}, display, caps);
    CHECK(base.soundStrategy == "auto");
    CHECK(base.effectiveSatelliteAutoBitrate.floorMbps == 2);
    CHECK(base.effectiveSatelliteAutoBitrate.startMbps > 2);
    CHECK(base.effectiveSatelliteAutoBitrate.ceilingMbps <= 150);
    CHECK(base.effectiveSatelliteAutoBitrate.ceilingMbps >=
          base.effectiveSatelliteAutoBitrate.startMbps);

    screen::StreamSettingsOverrides liveSound;
    liveSound.soundStrategy = "loopback_shared";
    const auto next = screen::resolveStreamSettings({}, {}, {}, liveSound, display, caps);
    CHECK(next.soundStrategy == "loopback_shared");
    CHECK(next.soundStrategySource == screen::StreamSettingSource::Live);
    CHECK(screen::classifyLiveSettingsChange(base, next) == screen::LiveApplyPath::FastPath1);

    models::ScreenQuickSettingsPostDto dto;
    dto.soundStrategy = QStringLiteral("virtual_sink");
    CHECK_FALSE(dto.isEmpty());
    const QJsonObject json = dto.toJson();
    CHECK(json.value(QStringLiteral("soundStrategy")).toString() == QLatin1String("virtual_sink"));

    QTemporaryDir tmpDir;
    REQUIRE(tmpDir.isValid());
    auto settings = std::make_shared<QSettings>(tmpDir.filePath(QStringLiteral("sound.ini")),
                                                QSettings::IniFormat);
    source::PerPcStreamSettingsStore perPc(settings);
    perPc.saveOverrides(QStringLiteral("pc-1"), liveSound);
    const auto loaded = perPc.overridesFor(QStringLiteral("pc-1"));
    REQUIRE(loaded.soundStrategy.has_value());
    CHECK(*loaded.soundStrategy == "loopback_shared");

    // Handheld refresh presets (40/45/48 Hz) and canonical SDR wire emission.
    for (const int hz : {40, 45, 48}) {
        screen::StreamSettingsOverrides handheldFps;
        handheldFps.refreshRateHz = hz;
        const auto resolved = screen::resolveStreamSettings(handheldFps, {}, {}, {}, display, caps);
        CHECK(resolved.effectiveFps == hz);
        CHECK(resolved.effectiveRefreshRateX100 == hz * 100);
    }
    models::ScreenQuickSettingsPostDto sdrDto;
    sdrDto.hdr = QStringLiteral("off");
    CHECK(sdrDto.toJson().value(QStringLiteral("hdr")).toString() == QLatin1String("sdr"));
}
