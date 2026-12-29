// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free unit tests for the Protocol 6 media core: ReplayWindow,
// WindowedMinimum, DecoderLoad (M6 BEHIND + M7 decode10us), StreamClock,
// ViewerIdentity, FrameStore, LaneReceiver (M7 & M8 triggers), SoundDecoder +
// PlaybackBuffer (real Opus 5 ms encode/decode + REDUNDANT loss recovery),
// and ScreenDecisions (every row of play-states.md).

#include "core/screen/AspectFit.h"
#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/DecoderLoad.h"
#include "core/screen/FrameStore.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ReplayWindow.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardRebuild.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/WindowedMinimum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <opus.h>
#include <opus_multistream.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace scr = dish::screen;

namespace {

scr::StreamKeys testKeys() {
    REQUIRE(scr::initMediaCrypto());
    std::array<std::uint8_t, scr::kMediaKeyBytes> pairing{};
    for (std::size_t i = 0; i < pairing.size(); ++i) {
        pairing[i] = static_cast<std::uint8_t>(0x10U + i);
    }
    scr::StreamSalt streamSalt{};
    streamSalt.fill(0xA5U);
    scr::ViewerSalt viewerSalt;
    std::array<std::uint8_t, scr::kMediaSaltBytes> vs{};
    vs.fill(0x5AU);
    viewerSalt.copyFrom(vs.data());
    scr::StreamKeys keys;
    scr::deriveMediaKeys(pairing.data(), streamSalt, viewerSalt, 0x12345678U, keys);
    return keys;
}

std::vector<std::uint8_t> encodeOpus5msTone(OpusEncoder* enc, double freqHz, std::uint32_t step) {
    constexpr std::size_t kPacketSamples =
        static_cast<std::size_t>(scr::kSoundPacketFrames) * scr::kSoundChannels;
    std::array<std::int16_t, kPacketSamples> pcm{};
    constexpr double kTwoPi = 6.283185307179586;
    for (std::size_t i = 0U; i < scr::kSoundPacketFrames; ++i) {
        const double t =
            static_cast<double>((static_cast<std::size_t>(step) * scr::kSoundPacketFrames) + i) /
            static_cast<double>(scr::kSoundRateHz);
        const auto s = static_cast<std::int16_t>(12000.0 * std::sin(kTwoPi * freqHz * t));
        pcm[i * 2U] = s;
        pcm[(i * 2U) + 1U] = s;
    }
    std::vector<std::uint8_t> out(256U, 0U);
    const int n = opus_encode(enc, pcm.data(), static_cast<int>(scr::kSoundPacketFrames),
                              out.data(), static_cast<opus_int32>(out.size()));
    REQUIRE(n > 0);
    out.resize(static_cast<std::size_t>(n));
    return out;
}

} // namespace

TEST_CASE("ReplayWindow accepts reordered packets in 16384 window and tracks longest gap",
          "[screen][replay]") {
    scr::ReplayWindow w;
    CHECK_FALSE(w.any());
    CHECK(w.mayAccept(0ULL));
    w.accept(0ULL);
    CHECK(w.any());
    CHECK_FALSE(w.mayAccept(0ULL));

    // Gap at 1, 2, 3 -> longest gap = 3.
    CHECK(w.mayAccept(4ULL));
    w.accept(4ULL);
    CHECK(w.longestGapSince(0ULL) == 3U);

    // Out-of-order fill of packet 2 splits gap into runs of 1 and 1.
    CHECK(w.mayAccept(2ULL));
    w.accept(2ULL);
    CHECK(w.longestGapSince(0ULL) == 1U);
    CHECK_FALSE(w.mayAccept(2ULL));

    // Advance far past window -> old packets rejected.
    w.accept(20'000ULL);
    CHECK_FALSE(w.mayAccept(20'000ULL - scr::ReplayWindow::kWindow));
    CHECK(w.mayAccept(20'000ULL - scr::ReplayWindow::kWindow + 1ULL));
}

TEST_CASE("ReplayWindow::longestGapSince terminates cleanly at UINT64_MAX boundary",
          "[screen][replay]") {
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    scr::ReplayWindow w;

    w.accept(kMax - 5ULL);
    w.accept(kMax);
    CHECK(w.highest() == kMax);
    // Packets kMax-4, kMax-3, kMax-2, kMax-1 are missing -> gap of 4.
    CHECK(w.longestGapSince(kMax - 5ULL) == 4U);
    CHECK(w.longestGapSince(kMax) == 0U);

    // Fill kMax-3 -> splits gap into 1 (kMax-4) and 2 (kMax-2, kMax-1).
    REQUIRE(w.mayAccept(kMax - 3ULL));
    w.accept(kMax - 3ULL);
    CHECK(w.longestGapSince(kMax - 5ULL) == 2U);

    // Accepting UINT64_MAX as the very first packet must also terminate.
    scr::ReplayWindow firstAtMax;
    firstAtMax.accept(kMax);
    CHECK(firstAtMax.longestGapSince(kMax - 10ULL) == 9U);
    CHECK(firstAtMax.longestGapSince(kMax) == 0U);
}

TEST_CASE("FrameStore::oldestGap ignores stale lateThrough after a >= 2^31 sequence jump",
          "[screen][framestore]") {
    scr::FrameStore store(4096U);
    const std::array<std::uint8_t, 64> payload{};

    auto placeSingle = [&](std::uint32_t frame, bool keyframe, std::uint64_t nowUs) {
        scr::VideoHeader hdr{};
        hdr.keyframe = keyframe;
        hdr.frame = frame;
        hdr.refFrame = keyframe ? 0U : (frame - 1U);
        hdr.frameBytes = static_cast<std::uint32_t>(payload.size());
        hdr.dataShards = 1U;
        hdr.parityShards = 0U;
        hdr.shard = 0U;
        hdr.sendTimeUs = static_cast<std::uint32_t>(nowUs);
        hdr.captureAgeUs = 0U;
        return store.place(hdr, payload.data(), payload.size(), nowUs);
    };

    // Establish reference at frame 10 and advance lateThrough_ to 10.
    REQUIRE(placeSingle(10U, true, 0ULL) == scr::Placed::Completed);
    scr::ReadyFrame rf{};
    REQUIRE(store.nextReady(rf));
    store.giveBack(rf.slot);
    store.sawIdle(10U, 0ULL);
    static_cast<void>(store.advanceLate(scr::FrameStore::kLateAfterUs + 1ULL));

    // Jump settled_ forward by > 2^31 in two legal steps (each < 2^31) within kLateAfterUs
    // so settled_ overtakes lateThrough_ past the half-space boundary while lateThrough_
    // remains at 10.
    const std::uint32_t mid = 10U + 0x50000000U;
    const std::uint32_t far = mid + 0x50000000U;
    REQUIRE(placeSingle(mid, true, 100ULL) == scr::Placed::Completed);
    REQUIRE(store.nextReady(rf));
    store.giveBack(rf.slot);
    REQUIRE(placeSingle(far, true, 200ULL) == scr::Placed::Completed);
    REQUIRE(store.nextReady(rf));
    store.giveBack(rf.slot);

    // lateThrough_ (10) is behind settled_ (far); oldestGap must NOT wrap and report a bogus gap.
    scr::Gap gap{};
    CHECK_FALSE(store.oldestGap(gap));
}

TEST_CASE("WindowedMinimum tracks 10 s sliding minimum and evicts expired buckets",
          "[screen][m8]") {
    scr::WindowedMinimum minWin;
    CHECK_FALSE(minWin.value(0ULL).has_value());

    minWin.add(500, 0ULL);
    minWin.add(800, 1'000'000ULL);
    CHECK(minWin.value(1'000'000ULL) == 500);

    // At 9.9 s, bucket 0 (t=0) is still inside the 10-bucket window.
    CHECK(minWin.value(9'900'000ULL) == 500);

    // At 10.0 s (slot 11), bucket 0 (slot 1) has expired -> minimum becomes 800.
    minWin.add(1200, 10'000'000ULL);
    CHECK(minWin.value(10'000'000ULL) == 800);

    // At 11.0 s, bucket 1 (t=1 s) also expires -> minimum becomes 1200.
    CHECK(minWin.value(11'000'000ULL) == 1200);
}

TEST_CASE("DecoderLoad detects M6 BEHIND, 100 ms hold-back learning, 2 s stall, and M7 decode10us",
          "[screen][decoder-load][m7]") {
    scr::DecoderLoad load;
    CHECK_FALSE(load.isBehind());
    CHECK_FALSE(load.returnsPictures());
    CHECK(load.decode10us(0ULL) == 0U);

    // First frame given and returned immediately -> keepsUpWith = 0.
    load.given(1U, 10'000ULL);
    load.left(1U);
    load.judge(0U, 15'000ULL);
    CHECK(load.returnsPictures());
    CHECK_FALSE(load.isBehind());
    CHECK(load.decode10us(15'000ULL) == 0U);

    // Pile up 3 frames: frame 2 leaves while frames 3 & 4 are waiting -> BEHIND turns on!
    load.given(2U, 20'000ULL);
    load.given(3U, 36'000ULL);
    load.given(4U, 52'000ULL);
    load.left(2U);
    load.judge(0U, 60'000ULL);
    CHECK(load.isBehind());
    // Prior picture (frame 1) had 0 waiting when it left, so decode10us is not measured yet.
    CHECK(load.decode10us(60'000ULL) == 0U);

    // Frame 3 leaves 21.5 ms later while frame 4 was waiting -> M7 records 21500 us = 2150 (10 us).
    load.left(3U);
    load.judge(0U, 81'500ULL);
    CHECK_FALSE(load.isBehind()); // only 1 waiting -> stops being behind
    CHECK(load.decode10us(81'500ULL) == 2150U);

    // Frame 4 leaves 18.5 ms later while frame 4 had been waiting -> mean(21500, 18500) = 20000 us
    // = 2000.
    load.left(4U);
    load.judge(0U, 100'000ULL);
    CHECK(load.decode10us(100'000ULL) == 2000U);

    // Samples expire after 2 seconds.
    CHECK(load.decode10us(2'100'000ULL) == 0U);

    // 4 frames waiting at any time triggers BEHIND even before a picture leaves.
    load.given(5U, 3'000'000ULL);
    load.given(6U, 3'016'000ULL);
    load.given(7U, 3'032'000ULL);
    load.given(8U, 3'048'000ULL);
    load.judge(0U, 3'050'000ULL);
    CHECK(load.isBehind());

    // After 100 ms without a picture leaving, hold-back teaching clears BEHIND.
    load.judge(0U, 3'160'000ULL);
    CHECK_FALSE(load.isBehind());

    // After 2 s with no picture leaving, hasStopped becomes true.
    CHECK_FALSE(load.hasStopped(4'999'999ULL));
    CHECK(load.hasStopped(5'000'000ULL));
}

TEST_CASE("ViewerIdentity mints unique salt, checks tag, and enforces at-most-once stream open",
          "[screen][identity]") {
    scr::ViewerIdentity idA;
    scr::ViewerIdentity idB;
    CHECK(idA.saltHex().size() == 32U);
    CHECK(idA.tagHex().size() == 16U);
    CHECK(idA.saltHex() != idB.saltHex());

    std::array<std::uint8_t, scr::kMediaKeyBytes> pairing{};
    pairing.fill(0x33U);
    scr::StreamSalt streamSalt{};
    streamSalt.fill(0x77U);

    scr::StreamKeys keys;
    // Wrong tag refused.
    CHECK_FALSE(idA.deriveOnce(42U, pairing, streamSalt, idB.tag(), keys));
    CHECK_FALSE(idA.hasOpened(42U));
    // Matching tag opens once.
    CHECK(idA.deriveOnce(42U, pairing, streamSalt, idA.tag(), keys));
    CHECK(idA.hasOpened(42U));
    // Second open of same streamId refused.
    CHECK_FALSE(idA.deriveOnce(42U, pairing, streamSalt, idA.tag(), keys));
}

TEST_CASE("ClockOffset keeps shortest RTT exchange and maps client clock to host clock",
          "[screen][clock]") {
    scr::ClockOffset offset;
    CHECK_FALSE(offset.isKnown());

    // RTT = (10000 - 1000) - (5005000 - 5004000) = 9000 - 1000 = 8000 us.
    offset.take(scr::Pong{1U, 1000ULL, 5'004'000ULL, 5'005'000ULL}, 10'000ULL);
    REQUIRE(offset.isKnown());
    CHECK(offset.shortestRoundTripUs() == 8000ULL);

    // Shorter RTT = 2000 us updates offset (host is +5,000,000 us ahead of client).
    offset.take(scr::Pong{2U, 20'000ULL, 5'021'000ULL, 5'021'000ULL}, 22'000ULL);
    CHECK(offset.shortestRoundTripUs() == 2000ULL);
    CHECK(offset.onHost(100'000ULL) == 5'100'000U);

    // Worse RTT does not overwrite shortest offset.
    offset.take(scr::Pong{3U, 30'000ULL, 9'030'000ULL, 9'030'000ULL}, 50'000ULL);
    CHECK(offset.shortestRoundTripUs() == 2000ULL);
    CHECK(offset.onHost(100'000ULL) == 5'100'000U);
}

TEST_CASE("LaneReceiver sends opening PINGs, PROBE_ACK, M7 decode10us/BEHIND, and M8 late reports",
          "[screen][lane][m7][m8]") {
    const scr::StreamKeys keys = testKeys();
    constexpr std::uint32_t kStreamId = 0x12345678U;
    scr::StreamOffer offer{};
    offer.streamId = kStreamId;
    offer.cipher = scr::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 65'536U;
    offer.reportEveryFrames = 4U;
    offer.fps = 60U; // frameInterval = 16,666 us

    scr::DecoderLink decoderLink;
    scr::SoundLink soundLink;
    scr::ViewerCounters counters;

    struct Capture {
        scr::MediaSeal upOpen;
        std::vector<std::vector<std::uint8_t>> sentInner;
        int frameWakes = 0;
        int soundWakes = 0;
        int sendErrors = 0;
    } cap;
    REQUIRE(cap.upOpen.arm(scr::MediaCipher::ChaCha20Poly1305, keys.up, kStreamId));

    scr::LanePort port{};
    port.context = &cap;
    port.send = [](void* ctx, const std::uint8_t* dgram, std::size_t len) noexcept {
        auto* c = static_cast<Capture*>(ctx);
        try {
            std::vector<std::uint8_t> copy(dgram, dgram + len);
            const std::uint8_t* inner = nullptr;
            std::size_t innerLen = 0U;
            if (c->upOpen.open(copy.data(), copy.size(), inner, innerLen)) {
                c->sentInner.emplace_back(inner, inner + innerLen);
            }
        } catch (...) { ++c->sendErrors; }
    };
    port.frameReady = [](void* ctx) noexcept { ++static_cast<Capture*>(ctx)->frameWakes; };
    port.soundReady = [](void* ctx) noexcept { ++static_cast<Capture*>(ctx)->soundWakes; };

    scr::LaneReceiver rx(offer, keys, decoderLink, soundLink, counters, port);
    REQUIRE(rx.isArmed());

    scr::MediaSeal downSeal;
    REQUIRE(downSeal.arm(scr::MediaCipher::ChaCha20Poly1305, keys.down, kStreamId));
    std::uint64_t downPkt = 0ULL;

    auto sendHost = [&](const std::vector<std::uint8_t>& inner, std::uint64_t nowUs) {
        std::array<std::uint8_t, scr::kMediaDatagramMaxBytes> buf{};
        const std::size_t n = downSeal.seal(downPkt++, inner.data(), inner.size(), buf.data());
        REQUIRE(n > 0U);
        rx.onDatagram(buf.data(), n, nowUs);
    };

    // 1. Opening PING at t=0.
    rx.settle(0ULL);
    REQUIRE(cap.sentInner.size() == 1U);
    CHECK(cap.sentInner.back()[0] == scr::kKindPing);

    // 2. Host PROBE -> immediate PROBE_ACK + first report with nothing-to-echo!
    std::vector<std::uint8_t> probeInner(12U, 0U);
    probeInner[0] = scr::kKindProbe;
    dish::bits::storeBe16(probeInner.data() + 2, 7U);
    for (std::size_t i = 0; i < scr::kProbeTokenBytes; ++i) {
        probeInner[4U + i] = static_cast<std::uint8_t>(0xD0U + i);
    }
    sendHost(probeInner, 10'000ULL);
    rx.settle(10'000ULL);
    REQUIRE(cap.sentInner.size() == 3U);
    CHECK(cap.sentInner[1][0] == scr::kKindProbeAck);
    CHECK(cap.sentInner[2][0] == scr::kKindReport);
    scr::Report firstReport{};
    REQUIRE(scr::decodeReport(cap.sentInner[2].data(), cap.sentInner[2].size(), firstReport));
    CHECK(firstReport.needKeyframe);
    CHECK(firstReport.echoSendTimeUs == 0U);
    CHECK(firstReport.echoArrivalUs == 0U);
    CHECK(firstReport.holdUs == scr::kReportFieldSaturated);

    // 3. Deliver a 1-shard keyframe at t=20,000 us with sendTimeUs=15,000 -> establishes baseline.
    auto makeSingleShardFrame = [](std::uint32_t frame, bool keyframe, std::uint32_t sendTimeUs) {
        std::vector<std::uint8_t> inner(scr::kVideoHeaderBytes + 64U, 0xABU);
        scr::VideoHeader hdr{};
        hdr.keyframe = keyframe;
        hdr.frame = frame;
        hdr.refFrame = keyframe ? 0U : (frame - 1U);
        hdr.frameBytes = 64U;
        hdr.dataShards = 1U;
        hdr.parityShards = 0U;
        hdr.shard = 0U;
        hdr.sendTimeUs = sendTimeUs;
        hdr.captureAgeUs = 500U;
        scr::encodeVideoHeader(inner.data(), hdr);
        return inner;
    };

    cap.sentInner.clear();
    sendHost(makeSingleShardFrame(1U, true, 15'000U), 20'000ULL);
    rx.settle(20'000ULL);
    CHECK(cap.frameWakes == 1);
    CHECK_FALSE(rx.isPathLate());

    // 4. Decoder publishes BEHIND + decode10us = 2150 -> immediate report carries both!
    decoderLink.behind.store(true, std::memory_order_release);
    decoderLink.decode10us.store(2150U, std::memory_order_release);
    decoderLink.decoded.push(scr::DecodedFrame{1U, 25'000ULL, true});
    rx.settle(26'000ULL);
    REQUIRE(cap.sentInner.size() == 1U);
    scr::Report behindReport{};
    REQUIRE(
        scr::decodeReport(cap.sentInner.back().data(), cap.sentInner.back().size(), behindReport));
    CHECK(behindReport.behind);
    CHECK(behindReport.decode10us == 2150U);
    CHECK(behindReport.ackFrame == 1U);
    CHECK(behindReport.echoSendTimeUs == 15'000U);
    CHECK(behindReport.echoArrivalUs == 20'000U);
    CHECK(behindReport.holdUs == 6'000U);

    // 5. M8 late datagram: arrives 25 ms late (> frameInterval 16.67 ms and > 10 ms) -> reports
    // immediately!
    cap.sentInner.clear();
    sendHost(makeSingleShardFrame(2U, false, 30'000U), 60'000ULL); // delay = +25 ms over baseline
    rx.settle(60'000ULL);
    CHECK(rx.isPathLate());
    REQUIRE(cap.sentInner.size() == 1U);
    scr::Report lateReport{};
    REQUIRE(
        scr::decodeReport(cap.sentInner.back().data(), cap.sentInner.back().size(), lateReport));
    CHECK(lateReport.echoSendTimeUs == 30'000U);
    CHECK(lateReport.echoArrivalUs == 60'000U);

    // 6. First non-late datagram clears pathLate and triggers an immediate report!
    cap.sentInner.clear();
    sendHost(makeSingleShardFrame(3U, false, 65'000U), 70'000ULL); // back to baseline delay
    rx.settle(70'000ULL);
    CHECK_FALSE(rx.isPathLate());
    REQUIRE(cap.sentInner.size() == 1U);

    // 7. END message marks stream ended with exact reason.
    std::vector<std::uint8_t> endInner{
        scr::kKindEnd, static_cast<std::uint8_t>(scr::EndReason::TakenOver), 0U, 0U};
    sendHost(endInner, 80'000ULL);
    CHECK(rx.isEnded());
    CHECK(counters.ended.load());
    CHECK(counters.endReason.load() == static_cast<std::uint8_t>(scr::EndReason::TakenOver));
}

TEST_CASE(
    "SoundDecoder decodes 5 ms Opus packets, recovers 1-packet loss via REDUNDANT, and adapts",
    "[screen][sound]") {
    int err = OPUS_OK;
    OpusEncoder* enc = opus_encoder_create(static_cast<opus_int32>(scr::kSoundRateHz),
                                           static_cast<int>(scr::kSoundChannels),
                                           OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(err == OPUS_OK);
    REQUIRE(enc != nullptr);

    scr::PlaybackBuffer buffer;
    scr::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());

    // Encode 4 consecutive 5 ms packets (20 ms total -> fills 15 ms prime target).
    const auto p1 = encodeOpus5msTone(enc, 440.0, 0U);
    const auto p2 = encodeOpus5msTone(enc, 440.0, 1U);
    const auto p3 = encodeOpus5msTone(enc, 440.0, 2U);
    const auto p4 = encodeOpus5msTone(enc, 440.0, 3U);

    auto makePkt = [](std::uint32_t seq, std::uint32_t sendUs, const std::vector<std::uint8_t>& pri,
                      const std::vector<std::uint8_t>* prev = nullptr) {
        scr::SoundPacket sp{};
        sp.seq = seq;
        sp.sendTimeUs = sendUs;
        sp.primaryBytes = static_cast<std::uint16_t>(pri.size());
        std::memcpy(sp.bytes.data(), pri.data(), pri.size());
        if (prev != nullptr) {
            sp.previousBytes = static_cast<std::uint16_t>(prev->size());
            std::memcpy(sp.bytes.data() + pri.size(), prev->data(), prev->size());
        }
        return sp;
    };

    // Deliver p1, DROP p2, deliver p3 carrying p2 as REDUNDANT -> zero concealment!
    decoder.take(makePkt(1U, 5'000U, p1));
    decoder.take(makePkt(3U, 15'000U, p3, &p2));
    decoder.take(makePkt(4U, 20'000U, p4, &p3));

    CHECK(decoder.concealedPackets() == 0ULL);
    CHECK(decoder.redundantRecovered() == 1ULL);
    CHECK(buffer.waitingFrames() == 4U * scr::kSoundPacketFrames);

    // Consumer pulls 240 frames (5 ms) -> buffer is primed, audio comes out non-zero.
    constexpr std::size_t kOutSamples =
        static_cast<std::size_t>(scr::kSoundPacketFrames) * scr::kSoundChannels;
    std::array<std::int16_t, kOutSamples> out{};
    const std::uint32_t read = buffer.take(out.data(), scr::kSoundPacketFrames);
    CHECK(read == scr::kSoundPacketFrames);
    bool nonZero = false;
    for (const std::int16_t s : out) {
        if (s != 0) {
            nonZero = true;
            break;
        }
    }
    CHECK(nonZero);

    // Multi-packet gap without REDUNDANT triggers PLC concealment.
    const auto p7 = encodeOpus5msTone(enc, 440.0, 6U);
    decoder.take(makePkt(7U, 35'000U, p7));
    CHECK(decoder.concealedPackets() == 2ULL);

    opus_encoder_destroy(enc);
}

TEST_CASE("PlaybackBuffer SPSC flush generation discards only pre-flush PCM and keeps wantedFrames",
          "[screen][sound][spsc]") {
    scr::PlaybackBuffer buffer;
    buffer.want(960U);

    // Producer writes 960 frames of value 1000.
    std::vector<std::int16_t> oldPcm(std::size_t{960U} * scr::kSoundChannels, 1000);
    REQUIRE(buffer.add(oldPcm.data(), 960U) == 960U);

    // Consumer reads 240 frames (primes and starts consuming).
    std::vector<std::int16_t> out(std::size_t{240U} * scr::kSoundChannels, 0);
    REQUIRE(buffer.take(out.data(), 240U) == 240U);
    CHECK(out[0] == 1000);

    // Producer requests flush (sound toggled off), then toggles back on and writes
    // 960 new frames of value 2000 BEFORE consumer runs again.
    buffer.requestFlush();
    CHECK(buffer.waitingFrames() == 0U);
    CHECK(buffer.wantedFrames() == 960U);

    std::vector<std::int16_t> newPcm(std::size_t{960U} * scr::kSoundChannels, 2000);
    REQUIRE(buffer.add(newPcm.data(), 960U) == 960U);
    CHECK(buffer.waitingFrames() == 960U);
    CHECK(buffer.wantedFrames() == 960U);

    // Consumer's next take applies the flush (discarding the remaining 720 old frames)
    // and immediately reads the new post-flush frames because 960 >= wantedFrames.
    REQUIRE(buffer.take(out.data(), 240U) == 240U);
    CHECK(out[0] == 2000);
    CHECK(out[1] == 2000);
    CHECK(buffer.wantedFrames() == 960U);

    // Consumer stop/reprime preserves wantedFrames_ and discards nothing written post-flush.
    buffer.reprimeConsumer();
    CHECK(buffer.wantedFrames() == 960U);
    // Only 720 frames left (< 960 wanted), so next take outputs priming silence.
    CHECK(buffer.take(out.data(), 240U) == 0U);
    CHECK(out[0] == 0);
}

TEST_CASE("AudioRenderFeeder::fillResampled pulls whole input blocks per callback",
          "[screen][sound][resample]") {
    for (const std::uint32_t sampleRate : {44100U, 96000U, 192000U}) {
        scr::PlaybackBuffer buffer;
        buffer.want(scr::PlaybackBuffer::kMinDepthFrames);

        // Fill buffer with 2400 frames (~50 ms) of a linear ramp so interpolation is verifiable.
        constexpr std::uint32_t kSeedFrames = 2400U;
        std::vector<std::int16_t> pcm(static_cast<std::size_t>(kSeedFrames) * scr::kSoundChannels);
        for (std::uint32_t i = 0U; i < kSeedFrames; ++i) {
            const auto v = static_cast<std::int16_t>(1000 + static_cast<std::int32_t>(i * 5U));
            pcm[static_cast<std::size_t>(i) * 2U] = v;
            pcm[(static_cast<std::size_t>(i) * 2U) + 1U] = static_cast<std::int16_t>(-v);
        }
        REQUIRE(buffer.add(pcm.data(), kSeedFrames) == kSeedFrames);

        scr::AudioRenderFeeder feeder;
        feeder.configure(scr::MixFormatInfo{scr::MixSampleFormat::Float32, sampleRate, 2U});

        // 10 ms render quantum at target sample rate.
        const std::uint32_t outFrames = sampleRate / 100U;
        std::vector<float> out(static_cast<std::size_t>(outFrames) * 2U, 0.0F);
        feeder.fill(buffer, reinterpret_cast<std::uint8_t*>(out.data()), outFrames);

        // mostAskedFrames must reflect the real ~480-frame 10 ms burst, NEVER 1!
        CHECK(buffer.mostAskedFrames() >= 470U);
        CHECK(buffer.mostAskedFrames() <= 490U);
        CHECK(buffer.timesDry() == 0U);

        // Output must be monotonically increasing on L and mirrored on R.
        CHECK(out.front() > 0.0F);
        CHECK(out.back() < 0.0F);
        CHECK(out[(static_cast<std::size_t>(outFrames - 1U) * 2U)] > out[0]);
        CHECK(out[1] == Catch::Approx(-out[0]).margin(1e-5F));

        // Second consecutive 10 ms callback continues smoothly without phase discontinuity.
        const float prevLastL = out[static_cast<std::size_t>(outFrames - 1U) * 2U];
        feeder.fill(buffer, reinterpret_cast<std::uint8_t*>(out.data()), outFrames);
        CHECK(out[0] >= prevLastL);
        CHECK(buffer.timesDry() == 0U);
    }

    // Underrun during a 10 ms resampled callback increments timesDry() ONCE, not per sample.
    {
        scr::PlaybackBuffer dryBuf;
        dryBuf.want(scr::PlaybackBuffer::kMinDepthFrames);
        // Prime with 1200 frames, run one normal 10 ms callback (960 frames at 96 kHz -> consumes
        // ~480 frames, leaving ~720), then ask for 20 ms (1920 frames -> needs ~960 > 720 -> dry!).
        std::vector<std::int16_t> pcm(std::size_t{1200U} * scr::kSoundChannels, 4096);
        REQUIRE(dryBuf.add(pcm.data(), 1200U) == 1200U);

        scr::AudioRenderFeeder feeder;
        feeder.configure(scr::MixFormatInfo{scr::MixSampleFormat::Int16, 96000U, 2U});
        std::vector<std::int16_t> primeOut(std::size_t{960U} * 2U, 0);
        feeder.fill(dryBuf, reinterpret_cast<std::uint8_t*>(primeOut.data()), 960U);
        CHECK(dryBuf.timesDry() == 0U);

        std::vector<std::int16_t> out(std::size_t{1920U} * 2U, 0);
        feeder.fill(dryBuf, reinterpret_cast<std::uint8_t*>(out.data()), 1920U);
        CHECK(dryBuf.timesDry() == 1U);
        CHECK(dryBuf.mostAskedFrames() >= 955U);
    }
}

TEST_CASE(
    "ScreenDecisions matches play-states.md status priority, actions, writes, and wake policy",
    "[screen][decisions]") {
    scr::ScreenGrantInput granted{};
    granted.protocolSpeaksScreen = true;
    granted.hostScreenSupported = true;
    granted.hostSoundSupported = true;
    granted.grantAsked = true;
    granted.granted = true;

    // A1/A2: Ready.
    {
        scr::ScreenStateInput st{};
        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(card.status == scr::CardStatus::Ready);
        CHECK(card.tilesEnabled);
        CHECK_FALSE(card.showSoundHere);
        CHECK_FALSE(card.showStop);
    }

    // A5 / A6 / A29 / A32: On another device / Cast + Sound here / Sound off / Sound not supported.
    {
        scr::ScreenStateInput st{};
        st.videoOn = scr::PlaceKind::Cast;
        st.castTargetName = "Living room TV";
        st.audioOn = scr::PlaceKind::None;
        st.audioRoute = scr::AudioRoute::None;
        // An earlier ending NEVER hides where the picture is now.
        st.hasEnded = true;
        st.endedWhat = scr::EndedWhat::Picture;
        st.endedReason = scr::EndReason::TakenOver;

        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(card.status == scr::CardStatus::OnCastTarget);
        CHECK(card.castTargetName == "Living room TV");
        CHECK(card.showSoundHere);
        CHECK_FALSE(card.soundHereOn);
        CHECK(card.soundHereEnabled);
        CHECK(card.soundOff);
        CHECK(card.showStop);
        CHECK(card.stopEnabled);

        // A29: PC cannot give sound -> Sound here disabled with soundNotSupported.
        scr::ScreenGrantInput noSound = granted;
        noSound.hostSoundSupported = false;
        const auto a29 = scr::derivePlayCard(scr::PcLinkStatus::Connected, noSound, st, false);
        CHECK(a29.showSoundHere);
        CHECK_FALSE(a29.soundHereEnabled);
        CHECK(a29.soundNotSupported);
        CHECK(a29.showStop);
        CHECK(a29.stopEnabled);

        // A25: Faltering while on TV -> tiles & actions disabled, actions stay in place.
        const auto a25 = scr::derivePlayCard(scr::PcLinkStatus::Faltering, granted, st, false);
        CHECK(a25.status == scr::CardStatus::StoppedResponding);
        CHECK_FALSE(a25.tilesEnabled);
        CHECK(a25.showSoundHere);
        CHECK_FALSE(a25.soundHereEnabled);
        CHECK(a25.showStop);
        CHECK_FALSE(a25.stopEnabled);
    }

    // A17: Sound here alone, picture nowhere.
    {
        scr::ScreenStateInput st{};
        st.videoOn = scr::PlaceKind::None;
        st.audioOn = scr::PlaceKind::Self;
        st.audioRoute = scr::AudioRoute::Device;
        st.holdsViewer = true;
        const auto desktop = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(desktop.status == scr::CardStatus::Ready);
        CHECK(desktop.showSoundHere);
        CHECK(desktop.soundHereOn);
        CHECK_FALSE(desktop.showStop);

        // TV never holds sound alone.
        const auto tv = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false, true);
        CHECK_FALSE(tv.showSoundHere);
    }

    // A8..A13: Picture endings; sound ending never becomes card status.
    {
        scr::ScreenStateInput st{};
        st.hasEnded = true;
        st.endedWhat = scr::EndedWhat::Picture;
        st.endedReason = scr::EndReason::LaunchFailed;
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false).status ==
              scr::CardStatus::CouldNotStart);

        st.endedReason = scr::EndReason::EncoderFailed;
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false).status ==
              scr::CardStatus::CouldNotShowScreen);

        st.endedReason = scr::EndReason::ViewerLost;
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false).status ==
              scr::CardStatus::StreamConnectionLost);

        st.endedReason = scr::EndReason::AppExited;
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false).status ==
              scr::CardStatus::AppClosed);

        st.endedReason = scr::EndReason::Stopped;
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false).status ==
              scr::CardStatus::Stopped);

        st.endedWhat = scr::EndedWhat::Sound;
        st.endedReason = scr::EndReason::TakenOver;
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false).status ==
              scr::CardStatus::Ready);
        CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Sound, scr::EndReason::TakenOver) ==
              scr::SoundEndingNotice::AnotherDeviceTookSound);
        CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Sound, scr::EndReason::CaptureFailed) ==
              scr::SoundEndingNotice::CouldNotPlaySound);
        CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Sound, scr::EndReason::ViewerLost) ==
              scr::SoundEndingNotice::SoundConnectionLost);
        CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Sound, scr::EndReason::Stopped) ==
              scr::SoundEndingNotice::SoundStopped);
        CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Sound, scr::EndReason::TakenOver, true) ==
              scr::SoundEndingNotice::None);
    }

    // A22..A24: Grant denials disable tiles.
    {
        scr::ScreenGrantInput off = granted;
        off.granted = false;
        off.denyReason = "disabledByHost";
        const auto a22 = scr::derivePlayCard(scr::PcLinkStatus::Connected, off, {}, false);
        CHECK(a22.status == scr::CardStatus::ScreenOffOnPc);
        CHECK_FALSE(a22.tilesEnabled);

        off.denyReason = "notSupported";
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, off, {}, false).status ==
              scr::CardStatus::ScreenNotSupported);

        off.denyReason = "futureUnknownReason";
        CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, off, {}, false).status ==
              scr::CardStatus::ScreenNotAvailable);
    }

    // A9, A26, A33: NotConnected / Connecting keep tiles live and flip to Starting on press.
    {
        const auto a9 = scr::derivePlayCard(scr::PcLinkStatus::NotConnected, granted, {}, false);
        CHECK(a9.status == scr::CardStatus::NotConnected);
        CHECK(a9.tilesEnabled);
        const auto a33 = scr::derivePlayCard(scr::PcLinkStatus::Connecting, granted, {}, true);
        CHECK(a33.status == scr::CardStatus::Starting);
        CHECK(a33.tilesEnabled);
    }

    // Orphaned "self" from a prior process reads Ready with cleanup flag.
    {
        scr::ScreenStateInput st{};
        st.videoOn = scr::PlaceKind::Self;
        st.audioOn = scr::PlaceKind::Self;
        st.audioRoute = scr::AudioRoute::Picture;
        st.holdsViewer = false;
        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(card.status == scr::CardStatus::Ready);
        CHECK(card.orphanSelfNeedsCleanup);
        CHECK_FALSE(card.showSoundHere);
        CHECK_FALSE(card.showStop);
    }

    // Sparse delta POST writes (play-states.md §From an act to the wire).
    {
        scr::ScreenWriteContext ctx{};
        ctx.videoOn = scr::PlaceKind::Cast;
        ctx.audioRoute = scr::AudioRoute::Picture;
        // Tile while picture shows on TV -> only `app`, never hijacks video!
        const auto tileOnTv = scr::writeForUserAct(scr::UserAct::PlayAppTile, ctx, "playnite");
        CHECK(tileOnTv.app == "playnite");
        CHECK_FALSE(tileOnTv.video.has_value());
        CHECK_FALSE(tileOnTv.audio.has_value());
        CHECK_FALSE(tileOnTv.needsViewer);

        // Tile while picture is nowhere and sound route was none -> app + video=self +
        // audio=picture.
        ctx.videoOn = scr::PlaceKind::None;
        ctx.audioRoute = scr::AudioRoute::None;
        const auto tileFromMuted =
            scr::writeForUserAct(scr::UserAct::PlayAppTile, ctx, "steamBigPicture");
        CHECK(tileFromMuted.app == "steamBigPicture");
        CHECK(tileFromMuted.video == "self");
        CHECK(tileFromMuted.audio == "picture");
        CHECK(tileFromMuted.needsViewer);

        // System stopped sound (headphone unplug / SMTC pause) -> audio="none", NEVER "picture"!
        const auto unplugged = scr::writeForUserAct(scr::UserAct::SystemStoppedSound, ctx);
        CHECK_FALSE(unplugged.app.has_value());
        CHECK_FALSE(unplugged.video.has_value());
        CHECK(unplugged.audio == "none");

        // Orphaned self with route==picture -> video="none" alone.
        scr::ScreenWriteContext orphan{};
        orphan.videoOn = scr::PlaceKind::Self;
        orphan.audioOn = scr::PlaceKind::Self;
        orphan.audioRoute = scr::AudioRoute::Picture;
        orphan.holdsViewer = false;
        const auto cleanup = scr::writeForUserAct(scr::UserAct::ReconcileOrphanedSelf, orphan);
        CHECK(cleanup.video == "none");
        CHECK_FALSE(cleanup.audio.has_value());

        // AnotherPcTookMedia (switch PC or quit):
        // 1. Picture shown here with sound following picture -> video="none" ONLY.
        scr::ScreenWriteContext picWithSound{};
        picWithSound.videoOn = scr::PlaceKind::Self;
        picWithSound.audioOn = scr::PlaceKind::Self;
        picWithSound.audioRoute = scr::AudioRoute::Picture;
        const auto stopPicOnly =
            scr::writeForUserAct(scr::UserAct::AnotherPcTookMedia, picWithSound);
        CHECK(stopPicOnly.video == "none");
        CHECK_FALSE(stopPicOnly.audio.has_value());

        // 2. Picture shown here + sound held on device -> both video="none" and audio="none".
        scr::ScreenWriteContext picAndDeviceSound{};
        picAndDeviceSound.videoOn = scr::PlaceKind::Self;
        picAndDeviceSound.audioOn = scr::PlaceKind::Self;
        picAndDeviceSound.audioRoute = scr::AudioRoute::Device;
        const auto stopBoth =
            scr::writeForUserAct(scr::UserAct::AnotherPcTookMedia, picAndDeviceSound);
        CHECK(stopBoth.video == "none");
        CHECK(stopBoth.audio == "none");

        // 3. Standalone sound held here -> audio="none" ONLY.
        scr::ScreenWriteContext soundAlone{};
        soundAlone.videoOn = scr::PlaceKind::None;
        soundAlone.audioOn = scr::PlaceKind::Self;
        soundAlone.audioRoute = scr::AudioRoute::Device;
        const auto stopSoundOnly =
            scr::writeForUserAct(scr::UserAct::AnotherPcTookMedia, soundAlone);
        CHECK_FALSE(stopSoundOnly.video.has_value());
        CHECK(stopSoundOnly.audio == "none");

        // 4. Nothing held here -> empty write.
        scr::ScreenWriteContext nothingHeld{};
        CHECK(scr::writeForUserAct(scr::UserAct::AnotherPcTookMedia, nothingHeld).empty());
    }

    // A9: IdentityChanged maps to error cross + tonal Pair again with tiles disabled.
    {
        const auto a9 = scr::derivePlayCard(scr::PcLinkStatus::IdentityChanged, granted, {}, false);
        CHECK(a9.status == scr::CardStatus::IdentityChanged);
        CHECK(a9.mark == scr::CardMark::Cross);
        CHECK(a9.tone == scr::CardTone::Error);
        CHECK(a9.fix == scr::CardFix::PairAgainTonal);
        CHECK_FALSE(a9.tilesEnabled);
    }

    // Unknown enum values degrade cleanly.
    CHECK(scr::parsePlaceKind("vrHeadset") == scr::PlaceKind::None);
    CHECK(scr::parseAudioRoute("spatial") == scr::AudioRoute::Unknown);
    CHECK(scr::parseEndedWhat("haptics") == scr::EndedWhat::Unknown);
    CHECK(scr::endReasonFromName("brandNewReason") == scr::EndReason::Stopped);

    // 10-minute still-picture wake policy; never for sound alone.
    CHECK(scr::shouldHoldDisplayAwakeForScreen(true, 1'000'000ULL, 100'000'000ULL));
    CHECK_FALSE(scr::shouldHoldDisplayAwakeForScreen(
        true, 1'000'000ULL, 1'000'000ULL + scr::kStillPictureWakeTimeoutUs));
    CHECK_FALSE(scr::shouldHoldDisplayAwakeForScreen(false, 1'000'000ULL, 1'000'001ULL));
}

TEST_CASE("computeAspectFit letterboxes and pillarboxes accurately", "[screen][aspect]") {
    const auto letter = scr::computeAspectFit(1920.0, 1200.0, 1920, 1080);
    CHECK(letter.x == 0.0);
    CHECK(letter.y == 60.0);
    CHECK(letter.width == 1920.0);
    CHECK(letter.height == 1080.0);

    const auto pillar = scr::computeAspectFit(1920.0, 1080.0, 1440, 1080);
    CHECK(pillar.x == 240.0);
    CHECK(pillar.y == 0.0);
    CHECK(pillar.width == 1440.0);
    CHECK(pillar.height == 1080.0);

    const auto empty = scr::computeAspectFit(1920.0, 1080.0, 0, 1080);
    CHECK(empty.width == 0.0);
    CHECK(empty.height == 0.0);
}

TEST_CASE("Live 8->6->2->8 real OpusMS decode, resampled AudioRenderFeeder, Vorbis PCM16 remap, "
          "cross-channel RED suppression, and FrameStore <= 48 MiB cap",
          "[screen][audio][surround][framestore]") {
    // 1. FrameStore steady-state RAM cap <= 48 MiB even at kMaxFrameBytesLimit (DESK-EDGE-19).
    {
        scr::FrameStore store(scr::kMaxFrameBytesLimit);
        CHECK(store.allocatedBytes() <= scr::FrameStore::kMaxMemoryBytes);
        CHECK(store.activeSlotCount() >= 4U);
    }

    // 2. Wire byte 14 is AdminStopped (ERR-WIRE-13); CastTargetGone is client-local 255.
    CHECK(scr::endReasonFromWireByte(14U) == scr::EndReason::AdminStopped);
    CHECK(static_cast<std::uint8_t>(scr::EndReason::CastTargetGone) == 255U);

    // 3. AudioHeader channel bits 2..3 round-trip (ERR-WIRE-20).
    CHECK(scr::audioChannelsFromFlags(scr::audioFlagsForChannels(2U), 8U) == 2U);
    CHECK(scr::audioChannelsFromFlags(scr::audioFlagsForChannels(6U), 2U) == 6U);
    CHECK(scr::audioChannelsFromFlags(scr::audioFlagsForChannels(8U), 2U) == 8U);
    CHECK(scr::audioChannelsFromFlags(0U, 6U) == 6U);

    // 4. Real libopus multistream encode for 7.1, 5.1, and 2.0, switched live 8 -> 6 -> 2 -> 8
    //    through SoundDecoder + PlaybackBuffer + AudioRenderFeeder (48 kHz AND 44.1 kHz!).
    int err = OPUS_OK;
    const std::array<unsigned char, 6> map51 = {0U, 1U, 4U, 5U, 2U, 3U};
    const std::array<unsigned char, 8> map71 = {0U, 1U, 6U, 7U, 4U, 5U, 2U, 3U};
    OpusEncoder* enc2 = opus_encoder_create(48000, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(err == OPUS_OK);
    OpusMSEncoder* enc6 = opus_multistream_encoder_create(
        48000, 6, 4, 2, map51.data(), OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(err == OPUS_OK);
    OpusMSEncoder* enc8 = opus_multistream_encoder_create(
        48000, 8, 5, 3, map71.data(), OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(err == OPUS_OK);

    auto encodeMs = [&](std::uint8_t ch, std::uint32_t seq) {
        std::vector<std::int16_t> pcm(static_cast<std::size_t>(scr::kSoundPacketFrames) * ch, 0);
        for (std::size_t f = 0U; f < scr::kSoundPacketFrames; ++f) {
            const auto sample = static_cast<std::int16_t>(
                8000.0 *
                std::sin(6.283185307179586 * 440.0 *
                         static_cast<double>(seq * scr::kSoundPacketFrames + f) / 48000.0));
            for (std::size_t c = 0U; c < ch; ++c) { pcm[f * ch + c] = sample; }
        }
        scr::SoundPacket pkt{};
        pkt.seq = seq;
        pkt.sendTimeUs = seq * scr::kSoundPacketUs;
        pkt.channels = ch;
        int n = 0;
        if (ch == 2U) {
            n = opus_encode(enc2, pcm.data(), static_cast<int>(scr::kSoundPacketFrames),
                            pkt.bytes.data(), static_cast<opus_int32>(pkt.bytes.size()));
        } else if (ch == 6U) {
            n = opus_multistream_encode(enc6, pcm.data(), static_cast<int>(scr::kSoundPacketFrames),
                                        pkt.bytes.data(),
                                        static_cast<opus_int32>(pkt.bytes.size()));
        } else {
            n = opus_multistream_encode(enc8, pcm.data(), static_cast<int>(scr::kSoundPacketFrames),
                                        pkt.bytes.data(),
                                        static_cast<opus_int32>(pkt.bytes.size()));
        }
        REQUIRE(n > 0);
        pkt.primaryBytes = static_cast<std::uint16_t>(n);
        return pkt;
    };

    scr::PlaybackBuffer buffer;
    scr::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());
    REQUIRE(decoder.supportsSurround());

    scr::AudioRenderFeeder feeder441;
    feeder441.configure(scr::MixFormatInfo{scr::MixSampleFormat::Float32, 44100U, 2U});
    std::array<std::uint8_t, 512U * 2U * sizeof(float)> out441{};

    std::uint32_t seq = 1U;
    for (const std::uint8_t ch :
         {std::uint8_t{8U}, std::uint8_t{6U}, std::uint8_t{2U}, std::uint8_t{8U}}) {
        for (int i = 0; i < 6; ++i) {
            const auto pkt = encodeMs(ch, seq++);
            decoder.take(pkt);
            feeder441.fill(buffer, out441.data(), 220U);
        }
        CHECK(decoder.channels() == ch);
        CHECK(buffer.channels() == ch);
    }

    // 5. Cross-channel REDUNDANT suppression (ERR-WIRE-20): dropping seq before a channel switch
    //    MUST NOT decode the previous layout's redundant payload with the new layout's decoder.
    const auto prevRecovered = decoder.redundantRecovered();
    auto switchedPkt = encodeMs(2U, seq + 1U); // skip `seq` to trigger RED check
    switchedPkt.previousBytes = 24U;           // stale 8-ch RED payload attached
    decoder.take(switchedPkt);
    CHECK(decoder.channels() == 2U);
    CHECK(decoder.redundantRecovered() == prevRecovered);

    opus_encoder_destroy(enc2);
    opus_multistream_encoder_destroy(enc6);
    opus_multistream_encoder_destroy(enc8);

    // 6. PCM16 Vorbis surround remap (ERR-WIRE-02):
    //    5.1 Vorbis [FL, FC, FR, RL, RR, LFE] -> WASAPI [FL, FR, FC, LFE, RL, RR]
    //    7.1 Vorbis [FL, FC, FR, SL, SR, RL, RR, LFE] -> WASAPI [FL, FR, FC, LFE, RL, RR, SL, SR]
    {
        // PlaybackBuffer primes until >= kMinDepthFrames (432 frames) are queued;
        // send 8 x 64-frame PCM16 packets (512 frames, <= kMediaInnerMaxBytes) per layout.
        constexpr std::uint32_t kPcmChunkFrames = 64U;

        scr::PlaybackBuffer pcmBuf51;
        scr::SoundDecoder pcmDec51(pcmBuf51);
        const std::array<std::int16_t, 6> vorbis51 = {100, 200, 300, 400, 500, 600};
        for (std::uint32_t s = 1U; s <= 8U; ++s) {
            scr::SoundPacket pkt{};
            pkt.seq = s;
            pkt.sendTimeUs = s * scr::kSoundPacketUs;
            pkt.channels = 6U;
            pkt.pcm16 = true;
            for (std::uint32_t f = 0U; f < kPcmChunkFrames; ++f) {
                std::memcpy(pkt.bytes.data() + (static_cast<std::size_t>(f) * sizeof(vorbis51)),
                            vorbis51.data(), sizeof(vorbis51));
            }
            pkt.primaryBytes = static_cast<std::uint16_t>(kPcmChunkFrames * sizeof(vorbis51));
            pcmDec51.take(pkt);
        }
        std::array<std::int16_t, 6> wasapi51{};
        REQUIRE(pcmBuf51.take(wasapi51.data(), 1U) == 1U);
        CHECK(wasapi51 == std::array<std::int16_t, 6>{100, 300, 200, 600, 400, 500});

        scr::PlaybackBuffer pcmBuf71;
        scr::SoundDecoder pcmDec71(pcmBuf71);
        const std::array<std::int16_t, 8> vorbis71 = {1, 2, 3, 4, 5, 6, 7, 8};
        for (std::uint32_t s = 1U; s <= 8U; ++s) {
            scr::SoundPacket pkt{};
            pkt.seq = s;
            pkt.sendTimeUs = s * scr::kSoundPacketUs;
            pkt.channels = 8U;
            pkt.pcm16 = true;
            for (std::uint32_t f = 0U; f < kPcmChunkFrames; ++f) {
                std::memcpy(pkt.bytes.data() + (static_cast<std::size_t>(f) * sizeof(vorbis71)),
                            vorbis71.data(), sizeof(vorbis71));
            }
            pkt.primaryBytes = static_cast<std::uint16_t>(kPcmChunkFrames * sizeof(vorbis71));
            pcmDec71.take(pkt);
        }
        std::array<std::int16_t, 8> wasapi71{};
        REQUIRE(pcmBuf71.take(wasapi71.data(), 1U) == 1U);
        CHECK(wasapi71 == std::array<std::int16_t, 8>{1, 3, 2, 8, 6, 7, 4, 5});
    }
}

TEST_CASE("B7 FrameStore parity pool eviction never double-counts an already-reconstructed block",
          "[screen][framestore][parity][b7]") {
    // 130 data shards > kMaxBlockDataShards (128) => 2 blocks (65 even shards in block 0, 65 odd
    // shards in block 1). Reconstruct block 0 via 64 data shards + 1 Cauchy parity shard (omitting
    // shard 128), leaving block 1 incomplete. Saturate kParitySlots (4) with frames 2..5 so frame
    // 1's parity buffer is evicted (resetting parityHeld[0] to 0). Delivering the late missing
    // shard 128 for block 0 MUST be ignored (blockDoneMask prevents double-counting blocksDone and
    // prematurely emitting an incomplete frame with uninitialized block 1 bytes!).
    scr::FrameStore store(4096U);
    constexpr std::uint32_t kShardBytes = 8U;
    constexpr std::uint16_t kDataShards = 130U;
    constexpr std::uint16_t kParityShards = 2U;
    constexpr std::uint32_t kFrameBytes = kDataShards * kShardBytes;
    scr::ShardPlan plan{};
    REQUIRE(scr::planFrame(kFrameBytes, kDataShards, plan));
    REQUIRE(plan.blocks == 2U);
    REQUIRE(plan.shardBytes == kShardBytes);
    REQUIRE(plan.blockDataShards(0U) == 65U);
    REQUIRE(plan.blockDataShards(1U) == 65U);

    std::vector<std::uint8_t> original(kFrameBytes);
    for (std::size_t i = 0U; i < original.size(); ++i) {
        original[i] = static_cast<std::uint8_t>((i * 37U + 13U) & 0xFFU);
    }

    // Compute exact Cauchy row-0 parity for block 0 (even shards, stride = 2 * kShardBytes).
    std::array<std::uint8_t, kShardBytes> block0Parity0{};
    scr::computeParityRow(original.data(), static_cast<std::size_t>(plan.blocks) * kShardBytes,
                          plan.blockDataShards(0U), kShardBytes, 0U, block0Parity0.data());

    auto makeHdr = [&](std::uint32_t frame, std::uint16_t shard) {
        scr::VideoHeader h{};
        h.keyframe = true;
        h.frame = frame;
        h.frameBytes = kFrameBytes;
        h.dataShards = kDataShards;
        h.parityShards = kParityShards;
        h.shard = shard;
        return h;
    };

    // Frame 1: deliver 64 of 65 even shards (omit shard 128) + block 0 row-0 parity (shard 130).
    for (std::uint16_t s = 0U; s < 128U; s = static_cast<std::uint16_t>(s + 2U)) {
        REQUIRE(store.place(makeHdr(1U, s), original.data() + (s * kShardBytes), kShardBytes,
                            1000ULL + s) == scr::Placed::Kept);
    }
    REQUIRE(store.place(makeHdr(1U, kDataShards), block0Parity0.data(), kShardBytes, 1500ULL) ==
            scr::Placed::Kept);

    // Frames 2..5 each receive block 0 parity, saturating kParitySlots (4) and evicting frame 1's
    // parity buffer (which zeroes frame 1's parityHeld).
    for (std::uint32_t f = 2U; f <= 5U; ++f) {
        REQUIRE(store.place(makeHdr(f, 0U), original.data(), kShardBytes, 2000ULL + f) ==
                scr::Placed::Kept);
        REQUIRE(store.place(makeHdr(f, kDataShards), block0Parity0.data(), kShardBytes,
                            2100ULL + f) == scr::Placed::Kept);
    }

    // Late arrival of shard 128 (block 0's originally missing shard) MUST be ignored — NOT
    // re-trigger finishBlock(0) and falsely emit frame 1 as Completed while block 1 is empty!
    CHECK(store.place(makeHdr(1U, 128U), original.data() + (128U * kShardBytes), kShardBytes,
                      3000ULL) == scr::Placed::Ignored);
    scr::ReadyFrame premature{};
    CHECK_FALSE(store.nextReady(premature));

    // Deliver all 65 shards of block 1 (odd shards 1, 3, ..., 129); only the final shard completes
    // frame 1, and the assembled frame matches `original` byte-for-byte (proving shard 128 was
    // properly reconstructed before eviction AND block 1 was intact).
    for (std::uint16_t s = 1U; s < 129U; s = static_cast<std::uint16_t>(s + 2U)) {
        REQUIRE(store.place(makeHdr(1U, s), original.data() + (s * kShardBytes), kShardBytes,
                            3100ULL + s) == scr::Placed::Kept);
    }
    CHECK(store.place(makeHdr(1U, 129U), original.data() + (129U * kShardBytes), kShardBytes,
                      3500ULL) == scr::Placed::Completed);
    scr::ReadyFrame ready{};
    REQUIRE(store.nextReady(ready));
    REQUIRE(ready.frame == 1U);
    REQUIRE(ready.len == kFrameBytes);
    CHECK(std::memcmp(ready.bytes, original.data(), kFrameBytes) == 0);
}
