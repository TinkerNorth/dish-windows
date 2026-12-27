// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-95 Virtual Display Strategies, additive Protocol 6 wire telemetry & HDR10
// flag, 0x07 CURSOR channel, P010/HDR10 color-space & tone-mapping math,
// lock-free ScreenTelemetryMailbox, additive capabilities/screen DTOs, Host
// pipeline derivation, and lock-free ScreenVideoSink stress tests.

#include "Models/Models.h"
#include "core/Bits.h"
#include "core/screen/FrameStore.h"
#include "core/screen/HdrColorMath.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "core/thread/Seqlock.h"
#include "core/thread/WorkerWake.h"
#include "source/screen/ScreenVideoFrame.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace scr = dish::screen;
namespace src = dish::source::screen;
namespace models = dish::models;

TEST_CASE("Protocol 6 VIDEO header parses additive capture10us, encode10us, and HDR10 flag while "
          "staying byte-identical for pre-D-95 packets",
          "[screen][wire][d95]") {
    // 1. Pre-D-95 baseline: capture10us == 0, encode10us == 0, hdr10 == false.
    scr::VideoHeader legacy{};
    legacy.keyframe = true;
    legacy.repair = false;
    legacy.hdr10 = false;
    legacy.capture10us = 0U;
    legacy.encode10us = 0U;
    legacy.frame = 42U;
    legacy.refFrame = 0U;
    legacy.frameBytes = 12345U;
    legacy.dataShards = 10U;
    legacy.parityShards = 2U;
    legacy.shard = 0U;
    legacy.sendTimeUs = 987'654U;
    legacy.captureAgeUs = 3'200U;

    std::array<std::uint8_t, scr::kVideoHeaderBytes + 4U> buf{};
    scr::encodeVideoHeader(buf.data(), legacy);
    buf[scr::kVideoHeaderBytes] = 0xABU;
    CHECK(buf[0] == scr::kKindVideo);
    CHECK((buf[1] & scr::kVideoFlagHdr10) == 0U);
    CHECK(buf[2] == 0U);
    CHECK(buf[3] == 0U);
    CHECK(buf[22] == 0U);
    CHECK(buf[23] == 0U);

    scr::VideoHeader decodedLegacy{};
    const std::uint8_t* shardPtr = nullptr;
    std::size_t shardLen = 0U;
    REQUIRE(scr::decodeVideo(buf.data(), buf.size(), decodedLegacy, shardPtr, shardLen));
    CHECK(decodedLegacy.keyframe);
    CHECK_FALSE(decodedLegacy.repair);
    CHECK_FALSE(decodedLegacy.hdr10);
    CHECK(decodedLegacy.capture10us == 0U);
    CHECK(decodedLegacy.encode10us == 0U);
    CHECK(decodedLegacy.frame == 42U);
    CHECK(decodedLegacy.captureAgeUs == 3'200U);
    CHECK(shardLen == 4U);

    // 2. D-95 packet with HDR10 (0x04), capture10us (bytes 2..3 BE), encode10us (bytes 22..23 BE).
    scr::VideoHeader hdr{};
    hdr.keyframe = true;
    hdr.repair = true;
    hdr.hdr10 = true;
    hdr.capture10us = 257U;   // 0x0101 -> 2,570 us
    hdr.encode10us = 65'535U; // 0xFFFF -> saturated 655,350 us
    hdr.frame = 1001U;
    hdr.refFrame = 1000U;
    hdr.frameBytes = 65'536U;
    hdr.dataShards = 50U;
    hdr.parityShards = 5U;
    hdr.shard = 3U;
    hdr.sendTimeUs = 12'345'678U;
    hdr.captureAgeUs = 9'500U;

    scr::encodeVideoHeader(buf.data(), hdr);
    CHECK(buf[0] == scr::kKindVideo);
    CHECK(buf[1] == (scr::kVideoFlagKeyframe | scr::kVideoFlagRepair | scr::kVideoFlagHdr10));
    CHECK(buf[2] == 0x01U);
    CHECK(buf[3] == 0x01U);
    CHECK(buf[22] == 0xFFU);
    CHECK(buf[23] == 0xFFU);

    scr::VideoHeader decoded{};
    REQUIRE(scr::decodeVideo(buf.data(), buf.size(), decoded, shardPtr, shardLen));
    CHECK(decoded.keyframe);
    CHECK(decoded.repair);
    CHECK(decoded.hdr10);
    CHECK(decoded.capture10us == 257U);
    CHECK(decoded.encode10us == 65'535U);
    CHECK(decoded.frame == 1001U);
    CHECK(decoded.refFrame == 1000U);
    CHECK(decoded.frameBytes == 65'536U);
    CHECK(decoded.dataShards == 50U);
    CHECK(decoded.parityShards == 5U);
    CHECK(decoded.shard == 3U);
    CHECK(decoded.sendTimeUs == 12'345'678U);
    CHECK(decoded.captureAgeUs == 9'500U);
}

TEST_CASE("Protocol 6 optional 0x07 CURSOR wire packet encodes and decodes position and shape",
          "[screen][wire][d95]") {
    // Position-only visible cursor.
    scr::CursorHeader pos{};
    pos.visible = true;
    pos.hasShape = false;
    pos.shapeGen = 5U;
    pos.x = -12;
    pos.y = 1079;
    pos.hotspotX = 4U;
    pos.hotspotY = 8U;

    std::array<std::uint8_t, 64> buf{};
    const std::size_t posLen = scr::encodeCursor(buf.data(), pos);
    REQUIRE(posLen == scr::kCursorHeaderBytes);
    CHECK(buf[0] == scr::kKindCursor);
    CHECK(buf[1] == scr::kCursorFlagVisible);

    scr::CursorHeader parsedPos{};
    REQUIRE(scr::decodeCursor(buf.data(), posLen, parsedPos));
    CHECK(parsedPos.visible);
    CHECK_FALSE(parsedPos.hasShape);
    CHECK(parsedPos.shapeGen == 5U);
    CHECK(parsedPos.x == -12);
    CHECK(parsedPos.y == 1079);
    CHECK(parsedPos.hotspotX == 4U);
    CHECK(parsedPos.hotspotY == 8U);
    CHECK(parsedPos.shapeData == nullptr);
    CHECK(parsedPos.shapeDataBytes == 0U);

    // Cursor with 2x2 RGBA shape.
    const std::array<std::uint8_t, 16> rgba{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    scr::CursorHeader shape{};
    shape.visible = true;
    shape.hasShape = true;
    shape.shapeGen = 6U;
    shape.x = 320;
    shape.y = 240;
    shape.hotspotX = 1U;
    shape.hotspotY = 0U;
    shape.width = 2U;
    shape.height = 2U;
    shape.chunkIdx = 0U;
    shape.chunkTotal = 1U;
    shape.shapeData = rgba.data();
    shape.shapeDataBytes = rgba.size();

    const std::size_t shapeLen = scr::encodeCursor(buf.data(), shape);
    REQUIRE(shapeLen == scr::kCursorHeaderBytes + scr::kCursorShapeHeaderBytes + rgba.size());

    scr::CursorHeader parsedShape{};
    REQUIRE(scr::decodeCursor(buf.data(), shapeLen, parsedShape));
    CHECK(parsedShape.visible);
    CHECK(parsedShape.hasShape);
    CHECK(parsedShape.shapeGen == 6U);
    CHECK(parsedShape.x == 320);
    CHECK(parsedShape.y == 240);
    CHECK(parsedShape.hotspotX == 1U);
    CHECK(parsedShape.hotspotY == 0U);
    CHECK(parsedShape.width == 2U);
    CHECK(parsedShape.height == 2U);
    CHECK(parsedShape.chunkIdx == 0U);
    CHECK(parsedShape.chunkTotal == 1U);
    REQUIRE(parsedShape.shapeData != nullptr);
    REQUIRE(parsedShape.shapeDataBytes == rgba.size());
    CHECK(std::equal(rgba.begin(), rgba.end(), parsedShape.shapeData));

    // Truncated shape header is rejected cleanly.
    CHECK_FALSE(scr::decodeCursor(
        buf.data(), scr::kCursorHeaderBytes + scr::kCursorShapeHeaderBytes - 1U, parsedShape));
    // Wrong kind byte is rejected cleanly.
    buf[0] = scr::kKindVideo;
    CHECK_FALSE(scr::decodeCursor(buf.data(), shapeLen, parsedShape));
}

TEST_CASE("LaneReceiver propagates D-95 stage timings, HDR10, hostQueueUs, and 0x07 CURSOR",
          "[screen][lane][d95]") {
    scr::ViewerIdentity identity;
    scr::StreamOffer offer{};
    offer.streamId = 0x11223344U;
    offer.cipher = scr::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 64U * 1024U;
    offer.reportEveryFrames = 1U;
    offer.fps = 60U;
    offer.hdr10 = true;

    std::array<std::uint8_t, scr::kMediaKeyBytes> pairingKey{};
    pairingKey.fill(0x5AU);
    scr::StreamSalt streamSalt{};
    streamSalt.fill(0xA5U);

    scr::StreamKeys keys{};
    REQUIRE(
        identity.deriveOnce(offer.streamId, pairingKey.data(), streamSalt, identity.tag(), keys));

    scr::MediaSeal downSeal;
    REQUIRE(downSeal.arm(offer.cipher, keys.down, offer.streamId));

    scr::DecoderLink decoderLink;
    scr::SoundLink soundLink;
    scr::ViewerCounters counters;
    scr::LanePort port{};
    port.send = [](void*, const std::uint8_t*, std::size_t) noexcept {};
    port.frameReady = [](void*) noexcept {};
    port.soundReady = [](void*) noexcept {};

    scr::LaneReceiver lane(offer, keys, decoderLink, soundLink, counters, port);
    REQUIRE(lane.isArmed());

    std::uint64_t pktNum = 1U;
    std::array<std::uint8_t, scr::kMediaDatagramMaxBytes> wire{};
    std::array<std::uint8_t, 128> plain{};

    auto sendVideo = [&](std::uint32_t frame, bool key, bool hdr10, std::uint16_t cap10,
                         std::uint16_t enc10, std::uint32_t ageUs, std::uint64_t recvUs) {
        scr::VideoHeader hdr{};
        hdr.keyframe = key;
        hdr.hdr10 = hdr10;
        hdr.capture10us = cap10;
        hdr.encode10us = enc10;
        hdr.captureAgeUs = ageUs;
        hdr.frame = frame;
        hdr.refFrame = key ? 0U : (frame - 1U);
        hdr.frameBytes = 16U;
        hdr.dataShards = 1U;
        hdr.parityShards = 0U;
        hdr.shard = 0U;
        hdr.sendTimeUs = frame * 16'666U;
        scr::encodeVideoHeader(plain.data(), hdr);
        std::fill_n(plain.data() + scr::kVideoHeaderBytes, 16U, static_cast<std::uint8_t>(frame));
        const std::size_t wireLen =
            downSeal.seal(pktNum++, plain.data(), scr::kVideoHeaderBytes + 16U, wire.data());
        REQUIRE(wireLen > 0U);
        lane.onDatagram(wire.data(), wireLen, recvUs);
    };

    // Frame 1: D-95 HDR10 frame with capture=2100 us, encode=4200 us, captureAge=8000 us ->
    // hostQueue=1700 us.
    sendVideo(1U, true, true, 210U, 420U, 8'000U, 100'000ULL);
    scr::ReadyFrame ready{};
    REQUIRE(decoderLink.ready.tryPop(ready));
    CHECK(ready.frame == 1U);
    CHECK(ready.hdr10);
    CHECK(counters.captureUs.load() == 2'100U);
    CHECK(counters.encodeUs.load() == 4'200U);
    CHECK(counters.hostQueueUs.load() == 1'700U);
    CHECK(counters.hdr10Active.load());
    decoderLink.givenBack.tryPush(ready.slot);
    decoderLink.decoded.tryPush(scr::DecodedFrame{1U, 103'500ULL, true});
    lane.settle(104'000ULL);
    CHECK(counters.pipelineUs.load() == 3'500U);

    // Frame 2: over-sum capture+encode clamps hostQueueUs to 0 cleanly.
    sendVideo(2U, false, true, 500U, 500U, 6'000U, 116'666ULL);
    REQUIRE(decoderLink.ready.tryPop(ready));
    CHECK(counters.captureUs.load() == 5'000U);
    CHECK(counters.encodeUs.load() == 5'000U);
    CHECK(counters.hostQueueUs.load() == 0U);
    decoderLink.givenBack.tryPush(ready.slot);

    // Frame 3: pre-D-95 style zero capture10us/encode10us and SDR flag -> hostQueueUs = 0
    // (unmeasured).
    sendVideo(3U, false, false, 0U, 0U, 8'000U, 133'333ULL);
    REQUIRE(decoderLink.ready.tryPop(ready));
    CHECK_FALSE(ready.hdr10);
    CHECK(counters.captureUs.load() == 0U);
    CHECK(counters.encodeUs.load() == 0U);
    CHECK(counters.hostQueueUs.load() == 0U);
    CHECK_FALSE(counters.hdr10Active.load());
    decoderLink.givenBack.tryPush(ready.slot);

    // 0x07 CURSOR packet with shape updates cursorShapeGen and coords.
    const std::array<std::uint8_t, 4> pixel{0xFFU, 0xFFU, 0xFFU, 0xFFU};
    scr::CursorHeader cur{};
    cur.visible = true;
    cur.hasShape = true;
    cur.shapeGen = 7U;
    cur.x = 1280;
    cur.y = 720;
    cur.width = 1U;
    cur.height = 1U;
    cur.hotspotX = 0U;
    cur.hotspotY = 0U;
    cur.chunkIdx = 0U;
    cur.chunkTotal = 1U;
    cur.shapeData = pixel.data();
    cur.shapeDataBytes = pixel.size();
    const std::size_t curLen = scr::encodeCursor(plain.data(), cur);
    const std::size_t wireLen = downSeal.seal(pktNum++, plain.data(), curLen, wire.data());
    REQUIRE(wireLen > 0U);
    lane.onDatagram(wire.data(), wireLen, 140'000ULL);
    CHECK(counters.cursorVisible.load());
    CHECK(counters.cursorX.load() == 1280);
    CHECK(counters.cursorY.load() == 720);
    CHECK(counters.cursorShapeGen.load() == 7U);
}

TEST_CASE("HdrColorMath selects render modes accurately and tone-maps BT.2020 PQ cleanly",
          "[screen][hdr][d95]") {
    // 1. shouldAdvertiseHdr10 requires all three D3D11/DXVA preconditions.
    CHECK(scr::shouldAdvertiseHdr10(true, true, true));
    CHECK_FALSE(scr::shouldAdvertiseHdr10(false, true, true));
    CHECK_FALSE(scr::shouldAdvertiseHdr10(true, false, true));
    CHECK_FALSE(scr::shouldAdvertiseHdr10(true, true, false));

    // 2. selectDisplayRenderMode full truth table.
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt709Sdr,
                                       scr::SwapChainColorSpace::Sdr,
                                       false) == scr::DisplayRenderMode::SdrDirect);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt709Sdr,
                                       scr::SwapChainColorSpace::Sdr,
                                       true) == scr::DisplayRenderMode::SdrDirect);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt709Sdr,
                                       scr::SwapChainColorSpace::Hdr10PqBt2020,
                                       true) == scr::DisplayRenderMode::SdrToHdr10Pq);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt709Sdr,
                                       scr::SwapChainColorSpace::ScRgbLinear,
                                       true) == scr::DisplayRenderMode::SdrToScRgbLinear);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt2020PqHdr10,
                                       scr::SwapChainColorSpace::Hdr10PqBt2020,
                                       true) == scr::DisplayRenderMode::Hdr10Passthrough);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt2020PqHdr10,
                                       scr::SwapChainColorSpace::ScRgbLinear,
                                       true) == scr::DisplayRenderMode::Hdr10ToScRgbLinear);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt2020PqHdr10,
                                       scr::SwapChainColorSpace::Sdr,
                                       false) == scr::DisplayRenderMode::Hdr10ToSdrToneMap);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt2020PqHdr10,
                                       scr::SwapChainColorSpace::Sdr,
                                       true) == scr::DisplayRenderMode::Hdr10ToSdrToneMap);
    CHECK(scr::selectDisplayRenderMode(scr::VideoColorSpace::Bt2020PqHdr10,
                                       scr::SwapChainColorSpace::Hdr10PqBt2020,
                                       false) == scr::DisplayRenderMode::Hdr10ToSdrToneMap);

    // 3. Limited-range NV12 and P010 black/white normalization.
    CHECK(scr::normalizeLimitedY(16.0F / 255.0F, false) == Catch::Approx(0.0F).margin(1e-5F));
    CHECK(scr::normalizeLimitedY(235.0F / 255.0F, false) == Catch::Approx(1.0F).margin(1e-5F));
    CHECK(scr::normalizeLimitedY(4096.0F / 65535.0F, true) == Catch::Approx(0.0F).margin(1e-5F));
    CHECK(scr::normalizeLimitedY(60160.0F / 65535.0F, true) == Catch::Approx(1.0F).margin(1e-5F));
    CHECK(scr::normalizeLimitedChroma(128.0F / 255.0F, false) == Catch::Approx(0.0F).margin(1e-5F));
    CHECK(scr::normalizeLimitedChroma(32768.0F / 65535.0F, true) ==
          Catch::Approx(0.0F).margin(1e-5F));

    // 4. PQ EOTF / OETF roundtrip across 0..10000 nits.
    for (const float nits : {0.0F, 1.0F, 10.0F, 100.0F, 203.0F, 1000.0F, 4000.0F, 10000.0F}) {
        const float pq = scr::linearNitsToPqOetf(nits);
        const float back = scr::pqEotfToLinearNits(pq);
        CHECK(back == Catch::Approx(nits).margin(std::max(0.05F, nits * 1e-4F)));
    }

    // 5. BT.2020 <-> BT.709 linear gamut roundtrip.
    const scr::RgbColor sample{0.42F, 0.65F, 0.19F};
    const scr::RgbColor rt = scr::bt2020ToBt709Linear(scr::bt709ToBt2020Linear(sample));
    CHECK(rt.r == Catch::Approx(sample.r).margin(1e-4F));
    CHECK(rt.g == Catch::Approx(sample.g).margin(1e-4F));
    CHECK(rt.b == Catch::Approx(sample.b).margin(1e-4F));

    // 6. Tone-mapping monotonicity, knee identity, and highlight compression.
    const scr::RgbColor belowKnee = scr::toneMapHdrToSdrLinear({0.5F, 0.5F, 0.5F});
    CHECK(belowKnee.r == Catch::Approx(0.5F).margin(1e-5F));

    float prevLuma = -1.0F;
    for (const float nits : {0.0F, 20.0F, 100.0F, 203.0F, 500.0F, 1000.0F, 4000.0F, 10000.0F}) {
        const float pq = scr::linearNitsToPqOetf(nits);
        const float yP010 = (4096.0F + (pq * 56064.0F)) / 65535.0F;
        const float uvMid = 32768.0F / 65535.0F;
        const scr::RgbColor sdr = scr::convertVideoPixel(yP010, uvMid, uvMid, true,
                                                         scr::DisplayRenderMode::Hdr10ToSdrToneMap);
        CHECK(std::isfinite(sdr.r));
        CHECK(sdr.r >= 0.0F);
        CHECK(sdr.r <= 1.0F);
        CHECK(sdr.r > prevLuma);
        prevLuma = sdr.r;
    }

    // 7. HDR10 passthrough preserves PQ signal directly; scRGB scales by 1/80 nits.
    const float pq1000 = scr::linearNitsToPqOetf(1000.0F);
    const float y1000 = (4096.0F + (pq1000 * 56064.0F)) / 65535.0F;
    const float uvMidP010 = 32768.0F / 65535.0F;
    const scr::RgbColor pass = scr::convertVideoPixel(y1000, uvMidP010, uvMidP010, true,
                                                      scr::DisplayRenderMode::Hdr10Passthrough);
    CHECK(pass.r == Catch::Approx(pq1000).margin(1e-4F));

    const scr::RgbColor sc = scr::convertVideoPixel(y1000, uvMidP010, uvMidP010, true,
                                                    scr::DisplayRenderMode::Hdr10ToScRgbLinear);
    CHECK(sc.r == Catch::Approx(1000.0F / 80.0F).margin(0.05F));

    // 8. SDR -> HDR10 PQ maps SDR white (235/255) to 203 nits PQ.
    const scr::RgbColor sdrToPq =
        scr::convertVideoPixel(235.0F / 255.0F, 128.0F / 255.0F, 128.0F / 255.0F, false,
                               scr::DisplayRenderMode::SdrToHdr10Pq);
    CHECK(scr::pqEotfToLinearNits(sdrToPq.r) == Catch::Approx(scr::kSdrWhiteNits).margin(1.0F));
}

TEST_CASE("ScreenTelemetryMailbox publishes canonical 14-field snapshots lock-free without tearing",
          "[screen][telemetry][d95]") {
    CHECK(scr::computeHostQueueUs(8'000U, 2'100U, 4'200U) == 1'700U);
    CHECK(scr::computeHostQueueUs(8'000U, 0U, 0U) == 0U);
    CHECK(scr::computeHostQueueUs(3'000U, 2'000U, 2'000U) == 0U);

    scr::ScreenTelemetryMailbox mailbox;
    const scr::ScreenTelemetrySnapshot initial = mailbox.read();
    CHECK_FALSE(initial.lossPerMillion.has_value());
    CHECK(initial.captureUs == 0U);
    CHECK(initial.encoderBackend.empty());

    std::atomic<bool> done{false};
    std::atomic<int> readersReady{0};
    std::atomic<std::uint64_t> reads{0U};
    std::atomic<std::uint64_t> torn{0U};

    auto readerFn = [&] {
        readersReady.fetch_add(1, std::memory_order_release);
        while (!done.load(std::memory_order_acquire)) {
            const scr::ScreenTelemetrySnapshot s = mailbox.read();
            if (s.fps == 0U) {
                std::this_thread::yield();
                continue;
            }
            const std::uint32_t g = s.fps;
            const bool coherent =
                s.captureUs == g * 10U && s.encodeUs == g * 20U && s.hostQueueUs == g * 5U &&
                s.networkRttUs == g * 100U && s.clientDecodeUs == g * 15U &&
                s.decodeUs == s.clientDecodeUs && s.clientPipelineUs == g * 25U &&
                s.renderUs == g * 10U && s.bitrateBps == static_cast<std::uint64_t>(g) * 1000ULL &&
                s.lossPerMillion.has_value() && *s.lossPerMillion == g * 3U &&
                s.codec == ((g % 2U) == 0U ? scr::ScreenCodec::Hevc : scr::ScreenCodec::H264) &&
                s.hdr ==
                    ((g % 2U) == 0U ? scr::ScreenHdrProfile::Hdr10 : scr::ScreenHdrProfile::Sdr) &&
                s.hdrActive == ((g % 2U) == 0U) && s.softwareEncoder == ((g % 3U) == 0U) &&
                s.encoderBackend == ((g % 2U) == 0U ? "nvenc" : "x264");
            if (!coherent) { torn.fetch_add(1U, std::memory_order_relaxed); }
            reads.fetch_add(1U, std::memory_order_relaxed);
        }
    };

    std::thread r1(readerFn);
    std::thread r2(readerFn);
    while (readersReady.load(std::memory_order_acquire) < 2) { std::this_thread::yield(); }
    for (std::uint32_t g = 1U; g <= 10'000U; ++g) {
        scr::ScreenTelemetryPod pod{};
        pod.fps = g;
        pod.captureUs = g * 10U;
        pod.encodeUs = g * 20U;
        pod.hostQueueUs = g * 5U;
        pod.networkRttUs = g * 100U;
        pod.clientDecodeUs = g * 15U;
        pod.clientPipelineUs = g * 25U;
        pod.renderUs = g * 10U;
        pod.bitrateBps = static_cast<std::uint64_t>(g) * 1000ULL;
        pod.lossPerMillionRaw = static_cast<std::int32_t>(g * 3U);
        pod.codec = (g % 2U) == 0U ? scr::ScreenCodec::Hevc : scr::ScreenCodec::H264;
        pod.hdr = (g % 2U) == 0U ? scr::ScreenHdrProfile::Hdr10 : scr::ScreenHdrProfile::Sdr;
        pod.displayMode = scr::HostDisplayStrategy::VirtualDriverEncode;
        pod.strategyActive = scr::HostDisplayStrategy::VirtualDriverEncode;
        pod.soundStrategyActive = scr::HostSoundStrategy::VirtualSink;
        pod.hdrActive = (g % 2U) == 0U ? 1U : 0U;
        pod.softwareEncoder = (g % 3U) == 0U ? 1U : 0U;
        pod.setEncoderName((g % 2U) == 0U ? "nvenc" : "x264");
        mailbox.publish(pod);
    }
    while (reads.load(std::memory_order_acquire) < 64U) { std::this_thread::yield(); }
    done.store(true, std::memory_order_release);
    r1.join();
    r2.join();

    CHECK(torn.load() == 0U);
    CHECK(reads.load() > 0U);

    const scr::ScreenTelemetrySnapshot finalSnap = mailbox.read();
    CHECK(finalSnap.rttMs() == Catch::Approx(1000.0));
    CHECK(finalSnap.lossPct() == Catch::Approx(3.0));
    CHECK(finalSnap.bitrateKbps() == Catch::Approx(10'000.0));
    CHECK(finalSnap.codecName() == "hevc");
    CHECK(finalSnap.hdrName() == "hdr10");
    CHECK(finalSnap.displayModeName() == "virtual_driver_encode");
    CHECK(finalSnap.strategyActiveName() == "virtual_driver_encode");
    CHECK(finalSnap.soundStrategyActiveName() == "virtual_sink");
}

TEST_CASE("Additive D-95 capabilities, screen stream, and viewer DTOs preserve legacy fallback",
          "[screen][models][d95]") {
    // 1. Full D-95 capabilities response.
    const QJsonObject fullCapsObj = QJsonDocument::fromJson(R"({
        "protocolVersion": 6,
        "serverVersion": "3.1.0",
        "maxControllers": 16,
        "host": {
            "screen": {
                "supported": true,
                "available": true,
                "strategyConfigured": "auto",
                "strategyActive": "virtual_driver_encode",
                "strategies": [
                    { "id": "virtual_driver_encode", "supported": true, "available": true },
                    { "id": "physical_mirror", "supported": true, "available": true }
                ],
                "virtualDisplayDriver": {
                    "id": "satellite",
                    "installed": true,
                    "version": "1.2.0",
                    "bundledVersion": "1.2.0",
                    "versionState": "current",
                    "inDriverEncode": true,
                    "maxRefreshHz": 240
                },
                "hdrMode": "auto",
                "hdr10Supported": true,
                "hdrActive": true,
                "matchClientMode": true,
                "refreshMultiplier": "2x",
                "blankPhysicalSupported": true,
                "blankPhysicalEnabled": false,
                "encoderName": "nvenc_hevc",
                "softwareEncoder": false,
                "displays": [
                    { "id": "disp0", "label": "Primary", "width": 2560, "height": 1440,
                      "refreshHz": 144, "hdr10": true, "primary": true, "isVirtual": false }
                ]
            },
            "sound": {
                "supported": true,
                "available": true,
                "strategyConfigured": "auto",
                "strategyActive": "virtual_sink",
                "virtualAudioActive": true,
                "periodMs": 5.0
            }
        }
    })")
                                        .object();
    const models::CapabilitiesDto caps = models::CapabilitiesDto::fromJson(fullCapsObj);
    CHECK(caps.hasHostScreen);
    CHECK(caps.hostScreen.supported);
    CHECK(caps.hostScreenDetail.hasStrategyMetadata);
    CHECK(caps.hostScreenDetail.strategyConfigured == QStringLiteral("auto"));
    CHECK(caps.hostScreenDetail.strategyActive == QStringLiteral("virtual_driver_encode"));
    CHECK(caps.hostScreenDetail.strategies.size() == 2);
    REQUIRE(caps.hostScreenDetail.virtualDisplayDriver.has_value());
    CHECK(caps.hostScreenDetail.virtualDisplayDriver->id == QStringLiteral("satellite"));
    CHECK(caps.hostScreenDetail.virtualDisplayDriver->installed);
    CHECK(caps.hostScreenDetail.virtualDisplayDriver->inDriverEncode);
    CHECK(caps.hostScreenDetail.virtualDisplayDriver->maxRefreshHz == 240);
    CHECK(caps.hostScreenDetail.hdr10Supported);
    REQUIRE(caps.hostScreenDetail.hdrActive.has_value());
    CHECK(*caps.hostScreenDetail.hdrActive);
    CHECK(caps.hostScreenDetail.encoderName == QStringLiteral("nvenc_hevc"));
    CHECK_FALSE(caps.hostScreenDetail.softwareEncoder);
    CHECK(caps.hostScreenDetail.displays.size() == 1);
    CHECK(caps.hostScreenDetail.displays[0].hdr10);

    CHECK(caps.hasHostSound);
    CHECK(caps.hostSoundDetail.hasStrategyMetadata);
    CHECK(caps.hostSoundDetail.strategyActive == QStringLiteral("virtual_sink"));
    REQUIRE(caps.hostSoundDetail.virtualAudioActive.has_value());
    CHECK(*caps.hostSoundDetail.virtualAudioActive);
    CHECK(caps.hostSoundDetail.periodMs == Catch::Approx(5.0));

    // 2. Legacy pre-D-95 capabilities response omits new fields cleanly.
    const QJsonObject legacyCapsObj = QJsonDocument::fromJson(R"({
        "protocolVersion": 6,
        "host": {
            "screen": { "supported": true, "available": true },
            "sound": { "supported": true }
        }
    })")
                                          .object();
    const models::CapabilitiesDto legacyCaps = models::CapabilitiesDto::fromJson(legacyCapsObj);
    CHECK(legacyCaps.hasHostScreen);
    CHECK_FALSE(legacyCaps.hostScreenDetail.hasStrategyMetadata);
    CHECK_FALSE(legacyCaps.hostSoundDetail.hasStrategyMetadata);
    CHECK_FALSE(legacyCaps.hostScreenDetail.softwareEncoder);

    // 3. GET /api/screen with D-95 stream.video, stream.audio, and stream.telemetry.
    const QJsonObject stateObj = QJsonDocument::fromJson(R"({
        "epoch": 9,
        "apps": [],
        "video": { "on": "self" },
        "audio": { "on": "self", "route": "picture" },
        "stream": {
            "id": 77,
            "port": 9878,
            "salt": "00112233445566778899aabbccddeeff",
            "viewerTag": "0102030405060708",
            "aead": "aes256gcm",
            "video": {
                "codec": "hevc",
                "width": 3840,
                "height": 2160,
                "fps": 120,
                "hdr": "hdr10",
                "bitDepth": 10,
                "colorSpace": "bt2020pq",
                "displayMode": "virtual_driver_encode",
                "virtualRefreshHz": 240,
                "cursorChannel": true
            },
            "audio": {
                "codec": "opus",
                "channels": 2,
                "sampleRate": 48000,
                "frameUs": 5000,
                "soundStrategy": "virtual_sink"
            },
            "telemetry": {
                "captureUs": 900,
                "encodeUs": 1800,
                "hostQueueUs": 300,
                "networkRttUs": 2400,
                "clientDecodeUs": 1100,
                "clientPipelineUs": 2200,
                "fps": 120,
                "bitrateBps": 35000000,
                "targetBitrateBps": 40000000,
                "lossPerMillion": 150,
                "codec": "hevc",
                "hdr": "hdr10",
                "displayMode": "virtual_driver_encode",
                "strategyActive": "virtual_driver_encode",
                "soundStrategyActive": "virtual_sink",
                "encoderName": "x265",
                "softwareEncoder": true
            }
        }
    })")
                                     .object();
    const models::ScreenStateDto st = models::ScreenStateDto::fromJson(stateObj);
    REQUIRE(st.stream.has_value());
    REQUIRE(st.stream->video.has_value());
    CHECK(st.stream->video->isHdr10());
    CHECK(st.stream->video->bitDepth == 10);
    CHECK(st.stream->video->colorSpace == QStringLiteral("bt2020pq"));
    CHECK(st.stream->video->displayMode == QStringLiteral("virtual_driver_encode"));
    CHECK(st.stream->video->virtualRefreshHz == 240);
    CHECK(st.stream->video->cursorChannel);
    REQUIRE(st.stream->audio.has_value());
    CHECK(st.stream->audio->soundStrategy == QStringLiteral("virtual_sink"));
    REQUIRE(st.stream->telemetry.has_value());
    CHECK(st.stream->telemetry->captureUs == 900U);
    CHECK(st.stream->telemetry->encodeUs == 1800U);
    CHECK(st.stream->telemetry->hostQueueUs == 300U);
    CHECK(st.stream->telemetry->bitrateBps == 35'000'000ULL);
    REQUIRE(st.stream->telemetry->lossPerMillion.has_value());
    CHECK(*st.stream->telemetry->lossPerMillion == 150U);
    CHECK(st.stream->telemetry->hasSoftwareEncoder);
    CHECK(st.stream->telemetry->softwareEncoder);

    // 4. ViewerDto serialization emits hdr10 on every video entry and display, plus optional
    // cursor.
    models::ViewerDto viewer{};
    viewer.port = 55000;
    viewer.salt = QStringLiteral("00112233445566778899aabbccddeeff");
    viewer.video.push_back(models::ViewerVideoDto{QStringLiteral("hevc"), 3840, 2160, 120, true});
    viewer.video.push_back(models::ViewerVideoDto{QStringLiteral("h264"), 3840, 2160, 120, false});
    viewer.display = models::ViewerDisplayDto{3840, 2160, 120, true, 1000};
    viewer.audio = models::ViewerAudioDto{{QStringLiteral("opus")}, 2};
    viewer.aead = {QStringLiteral("aes256gcm")};
    viewer.link = QStringLiteral("ethernet");
    viewer.cursor = true;

    const QJsonObject vj = viewer.toJson();
    CHECK(vj.value(QStringLiteral("cursor")).toBool());
    const QJsonArray vids = vj.value(QStringLiteral("video")).toArray();
    REQUIRE(vids.size() == 2);
    CHECK(vids[0].toObject().value(QStringLiteral("hdr10")).toBool());
    CHECK(vids[1].toObject().contains(QStringLiteral("hdr10")));
    CHECK_FALSE(vids[1].toObject().value(QStringLiteral("hdr10")).toBool());
    const QJsonObject dispObj = vj.value(QStringLiteral("display")).toObject();
    CHECK(dispObj.value(QStringLiteral("hdr10")).toBool());
    CHECK(dispObj.value(QStringLiteral("maxLuminanceNits")).toInt() == 1000);
}

TEST_CASE("D-95 Host pipeline derivation and formatting match design rules and omit older hosts",
          "[screen][decisions][d95]") {
    // 1. Pre-D-95 Satellite with no strategy metadata omits the Host pipeline row.
    scr::HostPipelineInput legacy{};
    legacy.hasHostMetadata = false;
    const scr::HostPipelineDecision legacyDec = scr::deriveHostPipeline(legacy);
    CHECK_FALSE(legacyDec.visible);
    CHECK(scr::formatHostPipelineSummary(legacyDec).empty());

    // 2. Virtual driver encode + HDR10 + virtual sink.
    scr::HostPipelineInput virtualHdr{};
    virtualHdr.hasHostMetadata = true;
    virtualHdr.capsDisplayStrategyActive = "virtual_driver_encode";
    virtualHdr.capsHdr10Supported = true;
    virtualHdr.capsHdrActive = true;
    virtualHdr.capsSoundStrategyActive = "virtual_sink";
    virtualHdr.capsHostSoundSupported = true;
    const scr::HostPipelineDecision vhDec = scr::deriveHostPipeline(virtualHdr);
    CHECK(vhDec.visible);
    CHECK(vhDec.displayKind == scr::PipelineDisplayKind::VirtualDisplay);
    CHECK(vhDec.dynamicRange == scr::PipelineDynamicRange::Hdr10);
    CHECK(vhDec.soundKind == scr::PipelineSoundKind::VirtualSound);
    CHECK_FALSE(vhDec.softwareEncoder);
    CHECK(scr::formatHostPipelineSummary(vhDec) == "Virtual display · HDR10 · Virtual sound");

    // 3. Virtual capture + SDR + shared speakers + software encoder note.
    scr::HostPipelineInput swInput{};
    swInput.hasHostMetadata = true;
    swInput.capsDisplayStrategyActive = "virtual_capture";
    swInput.capsHdrActive = false;
    swInput.capsSoundStrategyActive = "loopback_shared";
    swInput.capsSoftwareEncoder = true;
    const scr::HostPipelineDecision swDec = scr::deriveHostPipeline(swInput);
    CHECK(swDec.visible);
    CHECK(swDec.softwareEncoder);
    CHECK(scr::formatHostPipelineSummary(swDec) == "Virtual display · SDR · Shared speakers");

    // 4. Live stream fields override capabilities, and unsupported host sound omits sound token.
    scr::HostPipelineInput overrideIn = virtualHdr;
    overrideIn.capsHostSoundSupported = false;
    overrideIn.streamDisplayMode = "physical_mirror";
    overrideIn.streamHdr = "sdr";
    overrideIn.streamSoftwareEncoder = true;
    const scr::HostPipelineDecision ovDec = scr::deriveHostPipeline(overrideIn);
    CHECK(ovDec.visible);
    CHECK(ovDec.displayKind == scr::PipelineDisplayKind::PhysicalMonitor);
    CHECK(ovDec.dynamicRange == scr::PipelineDynamicRange::Sdr);
    CHECK(ovDec.soundKind == scr::PipelineSoundKind::Unknown);
    CHECK(ovDec.softwareEncoder);
    CHECK(scr::formatHostPipelineSummary(ovDec) == "Physical monitor · SDR");
}

TEST_CASE(
    "ScreenVideoSink wait-free triple buffer and GraceEpoch callback survive concurrent stress",
    "[screen][windows][sink][d95]") {
    src::ScreenVideoSink sink;
    std::atomic<bool> stop{false};
    std::atomic<bool> consumerReady{false};
    std::atomic<std::uint64_t> cbCount{0U};
    std::atomic<std::uint64_t> consumed{0U};
    std::atomic<std::uint64_t> maxSerialSeen{0U};
    std::atomic<std::uint64_t> errors{0U};

    sink.setFrameReadyCallback([&] { cbCount.fetch_add(1U, std::memory_order_relaxed); });

    std::thread consumer([&] {
        consumerReady.store(true, std::memory_order_release);
        std::uint64_t prevSerial = 0U;
        while (!stop.load(std::memory_order_acquire)) {
            src::PresentedVideoFrame out{};
            std::uint64_t serial = 0U;
            if (sink.takePending(out, serial)) {
                if (serial <= prevSerial) { errors.fetch_add(1U, std::memory_order_relaxed); }
                prevSerial = serial;
                maxSerialSeen.store(serial, std::memory_order_relaxed);
                if (out.kind == src::PresentedVideoFrame::Kind::CpuNv12 && out.cpu != nullptr) {
                    if (out.cpu->width != 64U || out.cpu->height != 64U ||
                        out.isHdr10() != out.cpu->isP010) {
                        errors.fetch_add(1U, std::memory_order_relaxed);
                    }
                }
                consumed.fetch_add(1U, std::memory_order_relaxed);
            } else {
                std::this_thread::yield();
            }
        }
        src::PresentedVideoFrame tail{};
        std::uint64_t serial = 0U;
        if (sink.takePending(tail, serial)) {
            if (serial <= prevSerial) { errors.fetch_add(1U, std::memory_order_relaxed); }
            maxSerialSeen.store(serial, std::memory_order_relaxed);
            consumed.fetch_add(1U, std::memory_order_relaxed);
        }
    });

    while (!consumerReady.load(std::memory_order_acquire)) { std::this_thread::yield(); }

    std::thread producer([&] {
        for (std::uint32_t i = 1U; i <= 4'000U; ++i) {
            src::PresentedVideoFrame frame{};
            frame.kind = src::PresentedVideoFrame::Kind::CpuNv12;
            frame.frameNumber = i;
            frame.presentedUs = static_cast<std::uint64_t>(i) * 1000ULL;
            auto cpu = std::make_shared<src::CpuVideoFrame>();
            cpu->width = 64U;
            cpu->height = 64U;
            cpu->isP010 = (i % 2U) == 0U;
            cpu->isHdr10 = (i % 2U) == 0U;
            frame.cpu = std::move(cpu);
            static_cast<void>(sink.publish(frame));
        }
        stop.store(true, std::memory_order_release);
    });

    // Periodically swap the frame-ready callback while producer publishes.
    for (int k = 0; k < 20 && !stop.load(std::memory_order_acquire); ++k) {
        sink.setFrameReadyCallback([&] { cbCount.fetch_add(1U, std::memory_order_relaxed); });
        std::this_thread::yield();
    }

    producer.join();
    consumer.join();

    CHECK(errors.load() == 0U);
    CHECK(consumed.load() > 0U);
    CHECK(maxSerialSeen.load() == 4'000U);
    CHECK(cbCount.load() > 0U);
    sink.clear();
    CHECK_FALSE(sink.hasFrame());
}

TEST_CASE("ScreenVideoSink clears recycled slot immediately so 3-slot CpuVideoFrame pool never "
          "overflows",
          "[screen][windows][sink][d95][hotpath]") {
    src::ScreenVideoSink sink;
    std::array<std::shared_ptr<src::CpuVideoFrame>, 3> pool{
        std::make_shared<src::CpuVideoFrame>(),
        std::make_shared<src::CpuVideoFrame>(),
        std::make_shared<src::CpuVideoFrame>(),
    };

    // Simulate MediaDecode overwriting unconsumed frames faster than the renderer
    // (1 frame held by renderer + 1 pending in sink => at least 1 pool slot must
    // always remain idle with use_count() == 1!).
    std::shared_ptr<const src::CpuVideoFrame> rendererHeld;
    for (std::uint32_t i = 1U; i <= 120U; ++i) {
        std::shared_ptr<src::CpuVideoFrame> chosen;
        for (auto& slot : pool) {
            if (slot.use_count() == 1L) {
                chosen = slot;
                break;
            }
        }
        REQUIRE(chosen != nullptr);
        chosen->width = 1920U;
        chosen->height = 1080U;
        chosen->isP010 = true;
        chosen->isHdr10 = true;

        src::PresentedVideoFrame f{};
        f.kind = src::PresentedVideoFrame::Kind::CpuNv12;
        f.frameNumber = i;
        f.presentedUs = static_cast<std::uint64_t>(i) * 8'333ULL;
        f.cpu = chosen;
        chosen.reset();
        static_cast<void>(sink.publish(std::move(f)));
        CHECK(sink.hasPending());

        // Renderer consumes only every 3rd frame (forcing 2 overwrites per take).
        if ((i % 3U) == 0U) {
            src::PresentedVideoFrame taken{};
            std::uint64_t serial = 0U;
            REQUIRE(sink.takePending(taken, serial));
            rendererHeld = std::move(taken.cpu);
        }
    }

    // clear() releases the pending slot immediately as well.
    rendererHeld.reset();
    sink.clear();
    src::PresentedVideoFrame empty{};
    std::uint64_t serial = 0U;
    REQUIRE(sink.takePending(empty, serial));
    CHECK(empty.kind == src::PresentedVideoFrame::Kind::Empty);
    for (const auto& slot : pool) { CHECK(slot.use_count() == 1L); }
}

TEST_CASE("ScreenVideoWakeGate posts zero per-frame wakes in steady state and never strands a "
          "frame on re-arm",
          "[screen][windows][sink][d95][hotpath]") {
    src::ScreenVideoSink sink;
    src::ScreenVideoWakeGate gate;

    CHECK(gate.isArmed());
    // First produced frame wakes the GUI thread once.
    CHECK(gate.consumeWakeOnProduce());
    CHECK_FALSE(gate.isArmed());

    // Steady-state 120 Hz streaming: producer publishes frames while vsync ticks
    // pull them -> zero additional cross-thread wakes!
    std::uint64_t extraWakes = 0U;
    for (std::uint32_t i = 1U; i <= 240U; ++i) {
        src::PresentedVideoFrame f{};
        f.kind = src::PresentedVideoFrame::Kind::Empty;
        f.frameNumber = i;
        static_cast<void>(sink.publish(f));
        if (gate.consumeWakeOnProduce()) { ++extraWakes; }

        CHECK(gate.onVsyncTick(true, [&] { return sink.hasPending(); }));
        src::PresentedVideoFrame out{};
        std::uint64_t serial = 0U;
        CHECK(sink.takePending(out, serial));
    }
    CHECK(extraWakes == 0U);
    CHECK_FALSE(gate.isArmed());

    // After kIdleFramesBeforeDisarm consecutive idle vsyncs, gate re-arms cleanly.
    for (int t = 0; t < src::ScreenVideoWakeGate::kIdleFramesBeforeDisarm - 1; ++t) {
        CHECK(gate.onVsyncTick(true, [&] { return sink.hasPending(); }));
        CHECK_FALSE(gate.isArmed());
    }
    CHECK_FALSE(gate.onVsyncTick(true, [&] { return sink.hasPending(); }));
    CHECK(gate.isArmed());

    // Dekker safety: if a frame arrives right as the final idle tick re-arms,
    // onVsyncTick catches it and stays disarmed rather than stranding it.
    CHECK(gate.consumeWakeOnProduce());
    for (int t = 0; t < src::ScreenVideoWakeGate::kIdleFramesBeforeDisarm - 1; ++t) {
        CHECK(gate.onVsyncTick(true, [] { return false; }));
    }
    int checks = 0;
    const bool caught = gate.onVsyncTick(true, [&] { return ++checks >= 2; });
    CHECK(caught);
    CHECK_FALSE(gate.isArmed());

    // Hidden window immediately disarms vsync polling and re-arms wake gate.
    CHECK_FALSE(gate.onVsyncTick(false, [] { return true; }));
    CHECK(gate.isArmed());
}

TEST_CASE("DisplayHdrState propagates GUI-thread HDR toggles atomically to render mode selection",
          "[screen][hdr][d95][hotpath]") {
    scr::DisplayHdrState hdrState;
    CHECK_FALSE(hdrState.isActive());
    CHECK_FALSE(hdrState.update(false));

    // Toggle HDR on -> update reports transition and HDR10 swapchain passes through.
    CHECK(hdrState.update(true));
    CHECK(hdrState.isActive());
    CHECK_FALSE(hdrState.update(true));
    CHECK(scr::selectDisplayRenderMode(
              scr::VideoColorSpace::Bt2020PqHdr10, scr::SwapChainColorSpace::Hdr10PqBt2020,
              hdrState.isActive()) == scr::DisplayRenderMode::Hdr10Passthrough);
    CHECK(scr::selectDisplayRenderMode(
              scr::VideoColorSpace::Bt2020PqHdr10, scr::SwapChainColorSpace::ScRgbLinear,
              hdrState.isActive()) == scr::DisplayRenderMode::Hdr10ToScRgbLinear);

    // Toggle HDR off -> update reports transition and mode drops back to PQ->SDR tone-map.
    CHECK(hdrState.update(false));
    CHECK_FALSE(hdrState.isActive());
    CHECK(scr::selectDisplayRenderMode(
              scr::VideoColorSpace::Bt2020PqHdr10, scr::SwapChainColorSpace::Hdr10PqBt2020,
              hdrState.isActive()) == scr::DisplayRenderMode::Hdr10ToSdrToneMap);
}

TEST_CASE("Seqlock::readWithGeneration returns exact verified even generation and rejects races",
          "[thread][d95][hotpath]") {
    dish::thread::Seqlock seq;
    int value = 42;
    std::uint32_t gen = 999U;

    int out = 0;
    REQUIRE(seq.readWithGeneration([&] { out = value; }, gen));
    CHECK(out == 42);
    CHECK(gen == 0U);

    seq.beginWrite();
    value = 100;
    std::uint32_t raceGen = 999U;
    CHECK_FALSE(seq.readWithGeneration([&] { out = value; }, raceGen));
    CHECK(raceGen == 999U);
    seq.endWrite();

    REQUIRE(seq.readWithGeneration([&] { out = value; }, gen));
    CHECK(out == 100);
    CHECK(gen == 2U);

    // Verify WorkerWake::sleepUnless drains an owed token when notify wins before hasWork().
    dish::thread::WorkerWake wake;
    std::atomic<bool> workReady{false};
    wake.sleepUnless([&] {
        // Producer notifies while sleeping_ is true, right before hasWork returns true.
        workReady.store(true, std::memory_order_seq_cst);
        wake.notify();
        return workReady.load(std::memory_order_seq_cst);
    });
    // Subsequent sleepUnlessFor with false work must actually wait (not immediately
    // consume a leaked token from the prior call).
    const auto t0 = std::chrono::steady_clock::now();
    wake.sleepUnlessFor([] { return false; }, 15U);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    CHECK(elapsedMs >= 5);
}
