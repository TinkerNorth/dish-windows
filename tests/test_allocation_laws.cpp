// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-allocation hot-path ratchet (DishAllocLawTests): overrides global
// operator new/delete with a thread-local counter and verifies ZERO steady-state
// heap allocations across every hot-path kernel:
//   1. Protocol 6 LaneReceiver (video + sound datagram ingest & feedback)
//   2. Protocol 6 SoundDecoder + PlaybackBuffer + AudioRenderFeeder (real Opus)
//   3. ScreenVideoSink triple-buffered publish/takePending + ScreenVideoWakeGate
//   4. MoonlightCrypto ControlSealer & ControlOpener steady-state encrypt/decrypt
//   5. AudioJitterWindow out-of-order push/drain (fixed std::array slot storage)
//   6. USB raw-HID report parsers & output report builders
//   7. GamepadInputProcessor + SlotRouter steady-state input/motion/touch/battery
//   8. SatelliteClient direct seal-and-send (TurnQueue + ChaCha20-Poly1305 AEAD TX/RX)
//   8b. SatelliteClient direct-send & zero-sender-thread-wakeup law (idle + contended)
//   9. SpeakerPlayoutEngine steady-state deliver/decodeAndQueue (4-ch spread + Opus)
//  10. SPSC retired-input handoff
//  11. MoonlightControlChannel direct ENet sends (process-wide zero alloc + zero slab fallbacks)

#include "HotPathRig.h"
#include "InstalledCatalog.h"
#include "Input/GamepadInputProcessor.h"
#include "MoonlightLoopbackPeer.h"
#include "Network/MoonlightControlChannel.h"
#include "Network/SatelliteClient.h"
#include "Network/WinsockInit.h"
#include "moonlight_control_channel_test_access.h"
#include "satellite_client_test_access.h"
#include "core/audio/AudioJitter.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "core/thread/SpscRing.h"
#include "core/wire/SessionCrypto.h"
#include "source/audio/AudioDeviceGateway.h"
#include "source/audio/OpusAudioCodec.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/screen/ScreenVideoFrame.h"

#include <catch2/catch_test_macros.hpp>
#include <opus.h>
#include <opus_multistream.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <QString>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <latch>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

thread_local bool g_countAllocs = false;
thread_local std::uint64_t g_allocCount = 0U;
std::atomic<bool> g_countAllThreads{false};
std::atomic<std::uint64_t> g_globalAllocCount{0U};

void* trackedAlloc(std::size_t size) {
    if (g_countAllocs) { ++g_allocCount; }
    if (g_countAllThreads.load(std::memory_order_relaxed)) {
        g_globalAllocCount.fetch_add(1U, std::memory_order_relaxed);
    }
    const std::size_t bytes = size == 0U ? 1U : size;
    void* ptr = std::malloc(bytes);
    if (ptr == nullptr) { throw std::bad_alloc(); }
    return ptr;
}

class ZeroAllocScope {
  public:
    ZeroAllocScope() noexcept {
        prevCounting_ = g_countAllocs;
        prevCount_ = g_allocCount;
        g_allocCount = 0U;
        g_countAllocs = true;
    }

    ~ZeroAllocScope() noexcept {
        g_countAllocs = prevCounting_;
        g_allocCount = prevCount_;
    }

    ZeroAllocScope(const ZeroAllocScope&) = delete;
    ZeroAllocScope& operator=(const ZeroAllocScope&) = delete;

    std::uint64_t count() const noexcept { return g_allocCount; }

  private:
    bool prevCounting_ = false;
    std::uint64_t prevCount_ = 0U;
};

// Counts allocations across ALL threads (including background RX/loopback
// threads) during steady-state execution.
class ProcessZeroAllocScope {
  public:
    ProcessZeroAllocScope() noexcept {
        g_globalAllocCount.store(0U, std::memory_order_seq_cst);
        g_countAllThreads.store(true, std::memory_order_seq_cst);
    }

    ~ProcessZeroAllocScope() noexcept { g_countAllThreads.store(false, std::memory_order_seq_cst); }

    ProcessZeroAllocScope(const ProcessZeroAllocScope&) = delete;
    ProcessZeroAllocScope& operator=(const ProcessZeroAllocScope&) = delete;

    std::uint64_t count() const noexcept {
        return g_globalAllocCount.load(std::memory_order_seq_cst);
    }
};

std::vector<std::uint8_t> encodeOpus5msTone(OpusEncoder* enc, double freqHz, std::uint32_t step) {
    constexpr std::size_t kPacketSamples =
        static_cast<std::size_t>(dish::screen::kSoundPacketFrames) * dish::screen::kSoundChannels;
    std::array<std::int16_t, kPacketSamples> pcm{};
    constexpr double kTwoPi = 6.283185307179586;
    for (std::size_t i = 0U; i < dish::screen::kSoundPacketFrames; ++i) {
        const double t =
            static_cast<double>(
                (static_cast<std::size_t>(step) * dish::screen::kSoundPacketFrames) + i) /
            static_cast<double>(dish::screen::kSoundRateHz);
        const auto s = static_cast<std::int16_t>(12000.0 * std::sin(kTwoPi * freqHz * t));
        pcm[i * 2U] = s;
        pcm[(i * 2U) + 1U] = s;
    }
    std::vector<std::uint8_t> out(256U, 0U);
    const int n = opus_encode(enc, pcm.data(), static_cast<int>(dish::screen::kSoundPacketFrames),
                              out.data(), static_cast<opus_int32>(out.size()));
    REQUIRE(n > 0);
    out.resize(static_cast<std::size_t>(n));
    return out;
}

class ZeroAllocAudioGateway final : public dish::source::audio::AudioDeviceGateway {
  public:
    std::uint64_t queuedCalls = 0U;
    std::uint64_t queuedSamples = 0U;
    std::size_t simulatedQueueBytes = 0U;

    std::vector<std::string> captureDeviceNames() override { return {}; }
    std::vector<std::string> playbackDeviceNames() override { return {"DualSense Wireless"}; }
    int playbackDeviceChannels(const std::string&) override { return 4; }
    int openCapture(const std::string&,
                    std::function<void(const std::int16_t*, std::size_t)>) override {
        return dish::source::audio::kNoAudioDevice;
    }
    void closeCapture(int) override {}
    int openPlayback(const std::string&, int) override { return 1; }
    bool queuePlayback(int, const std::int16_t*, std::size_t sampleCount) override {
        ++queuedCalls;
        queuedSamples += sampleCount;
        // Keep simulated queue depth steady around 2 frames so playout runs cleanly
        // without hitting the queue-full drop ceiling.
        simulatedQueueBytes = sampleCount * sizeof(std::int16_t) * 2U;
        return true;
    }
    std::size_t queuedPlaybackBytes(int) override { return simulatedQueueBytes; }
    void resumePlayback(int) override {}
    void closePlayback(int) override {}
};

} // namespace

void* operator new(std::size_t size) { return trackedAlloc(size); }
void* operator new[](std::size_t size) { return trackedAlloc(size); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

TEST_CASE("alloc law 1: Protocol 6 LaneReceiver performs zero steady-state heap allocations",
          "[alloc][laws][screen]") {
    dish::screen::ViewerIdentity identity;
    dish::screen::StreamOffer offer{};
    offer.streamId = 0x10203040U;
    offer.cipher = dish::screen::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 128U * 1024U;
    offer.reportEveryFrames = 1U;
    offer.fps = 60U;

    std::array<std::uint8_t, dish::screen::kMediaKeyBytes> pairingKey{};
    pairingKey.fill(0x5AU);
    dish::screen::StreamSalt salt{};
    salt.fill(0x33U);
    dish::screen::StreamKeys keys;
    REQUIRE(identity.deriveOnce(offer.streamId, pairingKey, salt, identity.tag(), keys));

    dish::screen::MediaSeal downSeal;
    REQUIRE(downSeal.arm(offer.cipher, keys.down, offer.streamId));

    dish::screen::DecoderLink decoderLink;
    dish::screen::SoundLink soundLink;
    dish::screen::ViewerCounters counters;
    std::uint64_t sentUp = 0U;

    dish::screen::LanePort port{};
    port.context = &sentUp;
    port.send = [](void* ctx, const std::uint8_t*, std::size_t) noexcept {
        ++(*static_cast<std::uint64_t*>(ctx));
    };
    port.frameReady = [](void*) noexcept {};
    port.soundReady = [](void*) noexcept {};

    dish::screen::LaneReceiver lane(offer, keys, decoderLink, soundLink, counters, port);
    REQUIRE(lane.isArmed());

    std::array<std::uint8_t, dish::screen::kMediaDatagramMaxBytes> wire{};
    std::array<std::uint8_t, 128> inner{};
    std::uint64_t pktNum = 1U;

    auto sendOne = [&](std::uint32_t frame, std::uint64_t nowUs) {
        dish::screen::VideoHeader hdr{};
        hdr.keyframe = (frame == 1U);
        hdr.frame = frame;
        hdr.refFrame = frame == 1U ? 0U : (frame - 1U);
        hdr.frameBytes = 32U;
        hdr.dataShards = 1U;
        hdr.parityShards = 0U;
        hdr.shard = 0U;
        hdr.sendTimeUs = static_cast<std::uint32_t>(nowUs);
        dish::screen::encodeVideoHeader(inner.data(), hdr);
        const std::size_t wireLen = downSeal.seal(
            pktNum++, inner.data(), dish::screen::kVideoHeaderBytes + 32U, wire.data());
        lane.onDatagram(wire.data(), wireLen, nowUs);
        lane.settle(nowUs);
        dish::screen::ReadyFrame ready;
        while (decoderLink.ready.tryPop(ready)) {
            decoderLink.givenBack.tryPush(ready.slot);
            decoderLink.decoded.tryPush(dish::screen::DecodedFrame{ready.frame, nowUs, true});
        }
    };

    // Warm up initial state before asserting zero steady-state allocations.
    sendOne(1U, 16'666ULL);
    sendOne(2U, 33'332ULL);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t f = 3U; f <= 64U; ++f) {
            sendOne(f, static_cast<std::uint64_t>(f) * 16'666ULL);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(sentUp > 0U);
}

TEST_CASE("alloc law 2: SoundDecoder, PlaybackBuffer, and AudioRenderFeeder perform zero "
          "steady-state heap allocations on real Opus decode, RED recovery, and PLC",
          "[alloc][laws][screen]") {
    int err = OPUS_OK;
    OpusEncoder* enc = opus_encoder_create(static_cast<opus_int32>(dish::screen::kSoundRateHz),
                                           static_cast<int>(dish::screen::kSoundChannels),
                                           OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(err == OPUS_OK);
    REQUIRE(enc != nullptr);

    constexpr std::size_t kEncodedCount = 56U;
    std::vector<std::vector<std::uint8_t>> encoded;
    encoded.reserve(kEncodedCount);
    for (std::uint32_t step = 0U; step < kEncodedCount; ++step) {
        encoded.push_back(encodeOpus5msTone(enc, 440.0, step));
    }
    opus_encoder_destroy(enc);

    auto buildPacket = [&](std::uint32_t seq, std::size_t idx,
                           const std::vector<std::uint8_t>* red) {
        dish::screen::SoundPacket pkt{};
        pkt.seq = seq;
        pkt.sendTimeUs = seq * dish::screen::kSoundPacketUs;
        const auto& pri = encoded[idx];
        pkt.primaryBytes = static_cast<std::uint16_t>(pri.size());
        std::memcpy(pkt.bytes.data(), pri.data(), pri.size());
        if (red != nullptr) {
            pkt.previousBytes = static_cast<std::uint16_t>(red->size());
            std::memcpy(pkt.bytes.data() + pri.size(), red->data(), red->size());
        }
        return pkt;
    };

    std::vector<dish::screen::SoundPacket> warmup;
    for (std::uint32_t seq = 1U; seq <= 4U; ++seq) {
        warmup.push_back(buildPacket(seq, static_cast<std::size_t>(seq - 1U), nullptr));
    }
    std::vector<dish::screen::SoundPacket> steady;
    // Drop seq 15 (recovered via RED on 16) and drop 25..26 (triggers blind PLC on 27).
    for (std::uint32_t seq = 5U; seq <= 52U; ++seq) {
        if (seq == 15U || seq == 25U || seq == 26U) { continue; }
        const std::vector<std::uint8_t>* red = (seq == 16U) ? &encoded[14U] : nullptr;
        steady.push_back(buildPacket(seq, static_cast<std::size_t>(seq - 1U), red));
    }

    dish::screen::PlaybackBuffer buffer;
    dish::screen::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());

    dish::screen::AudioRenderFeeder feeder;
    feeder.configure(
        dish::screen::MixFormatInfo{dish::screen::MixSampleFormat::Float32, 48000U, 2U});
    std::array<std::uint8_t, 480U * 2U * sizeof(float)> out{};

    for (const auto& pkt : warmup) {
        decoder.take(pkt);
        feeder.fill(buffer, out.data(), dish::screen::kSoundPacketFrames);
    }

    bool nonZeroRendered = false;
    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (const auto& pkt : steady) {
            decoder.take(pkt);
            feeder.fill(buffer, out.data(), dish::screen::kSoundPacketFrames);
            if (!nonZeroRendered) {
                for (std::size_t off = 0U; off + sizeof(float) <= out.size();
                     off += sizeof(float)) {
                    float v = 0.0F;
                    std::memcpy(&v, out.data() + off, sizeof(float));
                    if (std::fabs(v) > 0.001F) {
                        nonZeroRendered = true;
                        break;
                    }
                }
            }
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(nonZeroRendered);
    CHECK(decoder.redundantRecovered() == 1ULL);
    CHECK(decoder.concealedPackets() == 2ULL);
}

TEST_CASE("alloc law 2b: live 8->6->2->8 real OpusMS surround switch + PCM16 Vorbis remap + "
          "resampled AudioRenderFeeder performs zero steady-state heap allocations",
          "[alloc][laws][screen][surround]") {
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

    auto makePkt = [&](std::uint8_t ch, std::uint32_t seq) {
        std::vector<std::int16_t> pcm(
            static_cast<std::size_t>(dish::screen::kSoundPacketFrames) * ch, 5000);
        dish::screen::SoundPacket pkt{};
        pkt.seq = seq;
        pkt.sendTimeUs = seq * dish::screen::kSoundPacketUs;
        pkt.channels = ch;
        int n = 0;
        if (ch == 2U) {
            n = opus_encode(enc2, pcm.data(), static_cast<int>(dish::screen::kSoundPacketFrames),
                            pkt.bytes.data(), static_cast<opus_int32>(pkt.bytes.size()));
        } else if (ch == 6U) {
            n = opus_multistream_encode(
                enc6, pcm.data(), static_cast<int>(dish::screen::kSoundPacketFrames),
                pkt.bytes.data(), static_cast<opus_int32>(pkt.bytes.size()));
        } else {
            n = opus_multistream_encode(
                enc8, pcm.data(), static_cast<int>(dish::screen::kSoundPacketFrames),
                pkt.bytes.data(), static_cast<opus_int32>(pkt.bytes.size()));
        }
        REQUIRE(n > 0);
        pkt.primaryBytes = static_cast<std::uint16_t>(n);
        return pkt;
    };

    std::vector<dish::screen::SoundPacket> sequence;
    std::uint32_t seq = 1U;
    for (const std::uint8_t ch :
         {std::uint8_t{8U}, std::uint8_t{6U}, std::uint8_t{2U}, std::uint8_t{8U}}) {
        for (int i = 0; i < 8; ++i) { sequence.push_back(makePkt(ch, seq++)); }
    }
    opus_encoder_destroy(enc2);
    opus_multistream_encoder_destroy(enc6);
    opus_multistream_encoder_destroy(enc8);

    // Pre-allocate PCM16 7.1 Vorbis packet for zero-alloc remap verification.
    dish::screen::SoundPacket pcm71{};
    pcm71.seq = seq++;
    pcm71.sendTimeUs = pcm71.seq * dish::screen::kSoundPacketUs;
    pcm71.channels = 8U;
    pcm71.pcm16 = true;
    pcm71.primaryBytes = static_cast<std::uint16_t>(16U * 8U * sizeof(std::int16_t));
    sequence.push_back(pcm71);

    dish::screen::PlaybackBuffer buffer;
    dish::screen::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());
    REQUIRE(decoder.supportsSurround());

    dish::screen::AudioRenderFeeder feeder;
    feeder.configure(
        dish::screen::MixFormatInfo{dish::screen::MixSampleFormat::Float32, 44100U, 2U});
    std::array<std::uint8_t, 480U * 2U * sizeof(float)> out{};

    // Warm up one packet before measuring.
    decoder.take(sequence.front());
    feeder.fill(buffer, out.data(), 220U);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::size_t i = 1U; i < sequence.size(); ++i) {
            decoder.take(sequence[i]);
            feeder.fill(buffer, out.data(), 220U);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(decoder.channels() == 8U);
}

TEST_CASE("alloc law 3: ScreenVideoSink triple buffer and ScreenVideoWakeGate perform zero "
          "steady-state heap allocations and zero steady-state GUI wakes",
          "[alloc][laws][screen]") {
    dish::source::screen::ScreenVideoSink sink;
    dish::source::screen::ScreenVideoWakeGate wakeGate;
    std::uint64_t guiWakes = 0U;
    sink.setFrameReadyCallback([&wakeGate, &guiWakes] {
        if (wakeGate.consumeWakeOnProduce()) { ++guiWakes; }
    });

    std::array<std::shared_ptr<dish::source::screen::CpuVideoFrame>, 3> pool;
    for (auto& slot : pool) {
        slot = std::make_shared<dish::source::screen::CpuVideoFrame>();
        slot->width = 32U;
        slot->height = 18U;
        slot->yStride = 32U;
        slot->uvStride = 32U;
        slot->yPlane.assign(32U * 18U, 0x80U);
        slot->uvPlane.assign(32U * 9U, 0x80U);
    }

    // Frame #1 wakes the idle vsync loop exactly once.
    {
        dish::source::screen::PresentedVideoFrame first;
        first.kind = dish::source::screen::PresentedVideoFrame::Kind::CpuNv12;
        first.frameNumber = 1U;
        first.presentedUs = 16'666ULL;
        first.cpu = pool[0];
        sink.publish(std::move(first));
    }
    REQUIRE(guiWakes == 1U);
    REQUIRE_FALSE(wakeGate.isArmed());

    dish::source::screen::PresentedVideoFrame taken;
    std::uint64_t serial = 0U;
    REQUIRE(sink.takePending(taken, serial));

    // Steady-state 60 Hz frames on a 120 Hz vsync loop (alternating idle + active ticks):
    // ZERO additional cross-thread GUI wakes and ZERO heap allocations.
    std::uint64_t allocs = 0U;
    std::uint64_t consumed = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t i = 0U; i < 120U; ++i) {
            // Simulate an intermediate display vsync before the next video frame lands.
            static_cast<void>(wakeGate.onVsyncTick(true, [&sink] { return sink.hasPending(); }));
            dish::source::screen::PresentedVideoFrame frame;
            frame.kind = dish::source::screen::PresentedVideoFrame::Kind::CpuNv12;
            frame.frameNumber = i + 2U;
            frame.presentedUs = static_cast<std::uint64_t>(i + 2U) * 16'666ULL;
            frame.cpu = pool[i % pool.size()];
            sink.publish(std::move(frame));
            if (wakeGate.onVsyncTick(true, [&sink] { return sink.hasPending(); })) {
                if (sink.takePending(taken, serial)) { ++consumed; }
            }
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(consumed == 120U);
    CHECK(guiWakes == 1U);

    // After kIdleFramesBeforeDisarm consecutive empty vsyncs, gate re-arms cleanly
    // so a subsequent frame wakes the GUI thread again.
    bool stillActive = true;
    for (int idle = 0; idle < dish::source::screen::ScreenVideoWakeGate::kIdleFramesBeforeDisarm;
         ++idle) {
        stillActive = wakeGate.onVsyncTick(true, [&sink] { return sink.hasPending(); });
    }
    CHECK_FALSE(stillActive);
    CHECK(wakeGate.isArmed());

    dish::source::screen::PresentedVideoFrame resume;
    resume.kind = dish::source::screen::PresentedVideoFrame::Kind::CpuNv12;
    resume.frameNumber = 200U;
    resume.presentedUs = 3'333'200ULL;
    resume.cpu = pool[0];
    sink.publish(std::move(resume));
    CHECK(guiWakes == 2U);
}

TEST_CASE("alloc law 4: MoonlightCrypto ControlSealer and ControlOpener perform zero steady-state "
          "heap allocations",
          "[alloc][laws][moonlight]") {
    const std::array<std::uint8_t, 16> key = {0x10U, 0x21U, 0x32U, 0x43U, 0x54U, 0x65U,
                                              0x76U, 0x87U, 0x98U, 0xA9U, 0xBAU, 0xCBU,
                                              0xDCU, 0xEDU, 0xFEU, 0x0FU};
    dish::moonlight::crypto::ControlSealer sealer(key);
    dish::moonlight::crypto::ControlOpener opener(key);
    REQUIRE(sealer.ok());
    REQUIRE(opener.ok());

    const std::array<std::uint8_t, 32> plaintext{0x0CU, 0x00U, 0x1CU, 0x00U, 0x01U, 0x02U};
    std::size_t sealedLen = 0U;
    const std::uint8_t* warmSealed =
        sealer.seal(1U, plaintext.data(), plaintext.size(), &sealedLen);
    REQUIRE(warmSealed != nullptr);
    std::size_t openedLen = 0U;
    const std::uint8_t* warmOpened = opener.open(warmSealed, sealedLen, &openedLen);
    REQUIRE(warmOpened != nullptr);
    REQUIRE(openedLen == plaintext.size());

    std::uint64_t allocs = 0U;
    std::size_t verified = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t seq = 2U; seq <= 200U; ++seq) {
            const std::uint8_t* sealed =
                sealer.seal(seq, plaintext.data(), plaintext.size(), &sealedLen);
            if (sealed == nullptr) { break; }
            const std::uint8_t* opened = opener.open(sealed, sealedLen, &openedLen);
            if (opened != nullptr && openedLen == plaintext.size()) { ++verified; }
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(verified == 199U);
}

TEST_CASE("alloc law 5: AudioJitterWindow performs zero steady-state heap allocations",
          "[alloc][laws][audio]") {
    dish::audio::AudioJitterWindow jitter;
    const std::array<std::uint8_t, 80> packet{0xF8U, 0x01U, 0x02U, 0x03U};

    static_cast<void>(jitter.push(1U, packet.data(), packet.size()));

    std::uint64_t allocs = 0U;
    std::uint32_t emitted = 0U;
    {
        const ZeroAllocScope guard;
        // Exercise out-of-order slot buffering (seq+1 before seq) so fixed
        // std::array slot storage is written and drained on every pair.
        for (std::uint16_t seq = 2U; seq <= 200U; seq = static_cast<std::uint16_t>(seq + 2U)) {
            const auto r1 =
                jitter.push(static_cast<std::uint16_t>(seq + 1U), packet.data(), packet.size());
            const auto r2 = jitter.push(seq, packet.data(), packet.size());
            emitted += static_cast<std::uint32_t>(r1.count + r2.count);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(emitted >= 190U);
}

TEST_CASE("alloc law 6: USB raw-HID report parsers and output builders perform zero heap "
          "allocations",
          "[alloc][laws][usb]") {
    std::array<std::uint8_t, 64> dsIn{};
    dsIn[0] = 0x01U;
    dsIn[1] = 0x80U;
    dsIn[2] = 0x80U;
    dsIn[3] = 0x80U;
    dsIn[4] = 0x80U;

    std::array<std::uint8_t, 64> ds4In{};
    ds4In[0] = 0x01U;
    ds4In[1] = 0x80U;
    ds4In[2] = 0x80U;

    dish::input::usbparse::ParsedReport parsed{};
    dish::input::usbparse::StickAutoRangeState stickState{};
    dish::input::usbout::FeedbackState fb{};
    std::array<std::uint8_t, dish::input::usbout::kMaxOutputReportBytes> outBuf{};

    std::uint64_t allocs = 0U;
    std::size_t lastLen = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 200; ++i) {
            dsIn[1] = static_cast<std::uint8_t>(i & 0xFF);
            static_cast<void>(dish::input::usbparse::decodeDualSense(dsIn.data(), dsIn.size(),
                                                                     parsed, stickState));
            static_cast<void>(dish::input::usbparse::decodeDualShock4(ds4In.data(), ds4In.size(),
                                                                      parsed, stickState));
            lastLen = dish::input::usbout::buildRumbleReport(
                dish::input::usbparse::HidParser::DualSense, fb, 0x4000U, 0x2000U,
                static_cast<std::uint8_t>(i & 0x0F), outBuf.data(), outBuf.size());
            lastLen = dish::input::usbout::buildLightbarReport(
                dish::input::usbparse::HidParser::DualSense, fb, 0x10U, 0x80U, 0xFFU, outBuf.data(),
                outBuf.size());
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(lastLen > 0U);
}

TEST_CASE("alloc law 7: GamepadInputProcessor and SlotRouter perform zero steady-state heap "
          "allocations across input, motion, touchpad, and battery forwarding",
          "[alloc][laws][input]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;

    std::atomic<std::uint64_t> received{0U};
    dish::test::hotpath::HotPathRig rig(1, [&received](int /*session*/) {
        return
            [&received](std::uint16_t /*msgType*/, const std::uint8_t* /*body*/,
                        std::size_t /*len*/, dish::test::hotpath::Clock::time_point /*arrived*/) {
                received.fetch_add(1U, std::memory_order_relaxed);
            };
    });
    REQUIRE(rig.connectAll());

    const QString slot = QStringLiteral("alloc-pad");
    REQUIRE(rig.bind(slot, 0));
    const auto index = rig.processor().add(slot.toStdString());
    REQUIRE(index.has_value());
    rig.router().republish({slot});

    // Warm up one input packet so route + socket buffers are settled.
    dish::input::GamepadInputProcessor::DeviceState warm{};
    warm.wButtons = dish::input::GamepadInputProcessor::Buttons::kA;
    rig.processor().publish(*index, warm);
    REQUIRE(dish::test::hotpath::pumpUntil([&] { return received.load() >= 1U; }));

    // Also verify GamepadInputProcessor motion rate-limiting path with deterministic clock.
    std::uint64_t fakeUs = 10'000ULL;
    std::uint64_t motionForwarded = 0U;
    dish::input::GamepadInputProcessor motionProc;
    motionProc.setMotionSender([&motionForwarded](const std::string&, std::int16_t, std::int16_t,
                                                  std::int16_t, std::int16_t, std::int16_t,
                                                  std::int16_t,
                                                  std::uint32_t) { ++motionForwarded; });
    const auto motionIdx = motionProc.add("motion-pad");
    REQUIRE(motionIdx.has_value());

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 64; ++i) {
            dish::input::GamepadInputProcessor::DeviceState st{};
            st.wButtons = static_cast<std::uint16_t>(i & 0xFFFF);
            st.lx = static_cast<std::int16_t>((i * 257) - 16000);
            st.lt = static_cast<std::uint8_t>(i & 0xFF);
            rig.processor().publish(*index, st);

            dish::input::GamepadInputProcessor::TouchpadSample touch{};
            touch.finger0Active = true;
            touch.finger0Id = 1U;
            touch.finger0X = static_cast<std::int16_t>(i * 100);
            touch.finger0Y = static_cast<std::int16_t>(-i * 100);
            touch.eventTimeMs = static_cast<std::uint32_t>(i + 1);
            rig.processor().publishTouchpad(*index, touch);

            dish::input::GamepadInputProcessor::BatterySample batt{
                static_cast<std::uint8_t>(50 + (i % 50)), 1U};
            rig.processor().publishBattery(*index, batt);

            fakeUs += 5'000ULL; // 5 ms > 4 ms (250 Hz cap)
            dish::input::GamepadInputProcessor::MotionSample motion{};
            motion.gyroX = static_cast<std::int16_t>(i * 10);
            motion.accelZ = 8192;
            static_cast<void>(rig.processor().publishMotionAt(*index, motion, fakeUs));
            static_cast<void>(motionProc.publishMotionAt(*motionIdx, motion, fakeUs));
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(motionForwarded == 64U);
    REQUIRE(dish::test::hotpath::pumpUntil([&] { return received.load() >= 60U; }));
}

TEST_CASE("alloc law 7b: 4-pad interleaved GamepadInputProcessor zero-leak chords and Win32 "
          "wake event perform zero steady-state heap allocations",
          "[alloc][laws][input][chords]") {
    dish::input::GamepadInputProcessor proc;
    std::uint64_t sentReports = 0U;
    proc.setReportSender([&sentReports](const std::string&, std::uint16_t, std::uint8_t,
                                        std::uint8_t, std::int16_t, std::int16_t, std::int16_t,
                                        std::int16_t, std::uint32_t) { ++sentReports; });

    proc.setChordsEnabled(true);
    proc.setUiWakeActive(true);
#ifdef _WIN32
    REQUIRE(proc.wakeEventHandle() != nullptr);
#endif

    std::array<dish::input::GamepadInputProcessor::DeviceIndex, 4> pads{};
    for (std::size_t i = 0U; i < pads.size(); ++i) {
        const auto idx = proc.add("pad-" + std::to_string(i));
        REQUIRE(idx.has_value());
        pads[i] = *idx;
    }

    using Btn = dish::input::GamepadInputProcessor::Buttons;
    constexpr std::uint16_t kOverlayChord = Btn::kBack | Btn::kStart;
    std::uint64_t nowUs = 1'000'000ULL;

    // Warm up initial latch before zero-alloc assertion.
    dish::input::GamepadInputProcessor::DeviceState idle{};
    for (const auto p : pads) { proc.publishAt(p, idle, nowUs); }
    proc.acknowledgeWake();

    std::uint64_t allocs = 0U;
    std::uint32_t chordMask = 0U;
    {
        const ZeroAllocScope guard;
        for (int round = 0; round < 24; ++round) {
            nowUs += 100'000ULL;
            for (std::size_t p = 0U; p < pads.size(); ++p) {
                dish::input::GamepadInputProcessor::DeviceState st{};
                if (p == 2U && round >= 2 && round <= 9) {
                    st.wButtons = kOverlayChord;
                } else if (round % 2 == 0) {
                    st.wButtons = Btn::kA;
                }
                proc.publishAt(pads[p], st, nowUs);
            }
            chordMask |= proc.consumePendingChords();
            proc.acknowledgeWake();
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK((chordMask & dish::input::GamepadInputProcessor::kChordToggleOverlay) != 0U);
    CHECK(sentReports > 0U);
}

TEST_CASE("alloc law 8: SatelliteClient seals and sends with zero steady-state heap allocations",
          "[alloc][laws][network]") {
    REQUIRE(dish::screen::initMediaCrypto());
    const dish::net::WinsockInit winsock;

    const SOCKET rxFd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    REQUIRE(rxFd != INVALID_SOCKET);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    REQUIRE(::bind(rxFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    int addrLen = static_cast<int>(sizeof(addr));
    REQUIRE(::getsockname(rxFd, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0);
    const std::uint16_t port = ntohs(addr.sin_port);

    dish::net::SatelliteClient client;
    REQUIRE(client.openSocket("127.0.0.1", port));
    const std::array<std::uint8_t, 4> token{0x11U, 0x22U, 0x33U, 0x44U};
    std::array<std::uint8_t, dish::wire::kCryptoKeySize> key{};
    key.fill(0xA5U);
    client.setConnectionParams(token, key, dish::proto::kProtocolVersion);

    // Warm up direct seal and send before arming the allocation guard.
    client.sendReport(0, 0x0001U, 0, 0, 100, 0, 0, 0, 0);

    const std::array<std::uint8_t, 40> micOpus{0xF8U, 0x10U, 0x20U, 0x30U};
    std::array<std::uint8_t, 64> plain{};
    plain.fill(0x42U);
    std::array<std::uint8_t, 96> cipher{};
    std::array<std::uint8_t, 96> opened{};
    unsigned long long cipherLen = 0ULL;
    unsigned long long openedLen = 0ULL;

    std::uint64_t allocs = 0U;
    std::uint64_t aeadOk = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t i = 1U; i <= 100U; ++i) {
            client.sendReport(0, static_cast<std::uint16_t>(i), 0, 0, static_cast<std::int16_t>(i),
                              0, 0, 0, 0);
            client.sendMotion(0, static_cast<std::int16_t>(i), 0, 0, 0, 0, 8192, 4000U);
            client.sendTouchpad(0, true, 1U, static_cast<std::int16_t>(i), 0, false, 0U, 0, 0,
                                false, i);
            static_cast<void>(client.sendMicAudio(0, static_cast<std::uint16_t>(i), micOpus.data(),
                                                  micOpus.size()));

            if (dish::wire::encryptPacket(key.data(), dish::wire::kDirClientToServer, i,
                                          0x11223344U, plain.data(), plain.size(), cipher.data(),
                                          &cipherLen) &&
                dish::wire::decryptPacket(
                    key.data(), dish::wire::kDirClientToServer, i, 0x11223344U, cipher.data(),
                    static_cast<std::size_t>(cipherLen), opened.data(), &openedLen) &&
                openedLen == plain.size()) {
                ++aeadOk;
            }
        }
        allocs = guard.count();
    }
    client.closeSocket();
    ::closesocket(rxFd);

    CHECK(allocs == 0U);
    CHECK(aeadOk == 100U);
}

TEST_CASE("alloc law 8b: idle reports leave on the calling thread with zero sender-thread wakes, "
          "and contended reports return with zero sends or allocations",
          "[alloc][laws][network]") {
    using namespace std::chrono_literals;
    REQUIRE(dish::screen::initMediaCrypto());
    const dish::net::WinsockInit winsock;
    const std::array<std::uint8_t, 4> token{1U, 2U, 3U, 4U};
    std::array<std::uint8_t, dish::wire::kCryptoKeySize> key{};
    key.fill(0x42U);
    const std::array<std::uint8_t, 60> opus{0xF8U};
    constexpr int kRounds = 50;
    constexpr int kReportsPerRound = 4;
    constexpr int kTotalReports = kRounds * kReportsPerRound;

    SECTION("uncontended reports seal and send on the calling thread; sender thread stays asleep") {
        const auto callerId = std::this_thread::get_id();
        std::atomic<int> onCaller{0};
        std::atomic<int> onOther{0};
        dish::net::SatelliteClient client(
            [&](SOCKET, const std::uint8_t*, std::size_t size, const sockaddr_in&) -> int {
                if (std::this_thread::get_id() == callerId) {
                    onCaller.fetch_add(1, std::memory_order_relaxed);
                } else {
                    onOther.fetch_add(1, std::memory_order_relaxed);
                }
                return static_cast<int>(size);
            });
        REQUIRE(client.openSocket("127.0.0.1", 9));
        client.setConnectionParams(token, key, dish::proto::kProtocolVersion);

#ifdef _WIN32
        void* const senderHandle = dish::net::SatelliteClientTestAccess::senderThreadHandle(client);
        REQUIRE(senderHandle != nullptr);
        ULONG64 asleepAt = 0;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        for (;;) {
            ULONG64 nowCycles = 0;
            REQUIRE(::QueryThreadCycleTime(static_cast<HANDLE>(senderHandle), &nowCycles) != FALSE);
            const ULONG64 prev = std::exchange(asleepAt, nowCycles);
            if (asleepAt > 0 && asleepAt == prev) { break; }
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(20ms);
        }
#endif

        std::uint64_t allocs = 0U;
        {
            const ZeroAllocScope guard;
            for (int i = 0; i < kRounds; ++i) {
                const auto n = static_cast<std::int16_t>(i);
                client.sendReport(0, 0x1000U, 0, 0, n, 0, 0, 0, 0);
                client.sendMotion(0, n, 0, 0, 0, 0, 0, 1000U);
                client.sendTouchpad(0, true, 1, n, 0, false, 0, 0, 0, false, 1U);
                static_cast<void>(client.sendMicAudio(0, static_cast<std::uint16_t>(i), opus.data(),
                                                      opus.size()));
            }
            allocs = guard.count();
        }
        CHECK(allocs == 0U);
        CHECK(onCaller.load() == kTotalReports);
        CHECK(onOther.load() == 0);
#ifdef _WIN32
        std::this_thread::sleep_for(200ms);
        ULONG64 afterCycles = 0;
        REQUIRE(::QueryThreadCycleTime(static_cast<HANDLE>(senderHandle), &afterCycles) != FALSE);
        CHECK(afterCycles == asleepAt);
#endif
        client.closeSocket();
    }

    SECTION("contended producer leaves reports with zero sends and zero allocations") {
        std::latch holderInside{1};
        std::latch releaseHolder{1};
        std::atomic<bool> holdFirst{true};
        std::atomic<int> delivered{0};
        std::atomic<int> onProducer{0};
        const auto producerId = std::this_thread::get_id();

        dish::net::SatelliteClient client(
            [&](SOCKET, const std::uint8_t*, std::size_t size, const sockaddr_in&) -> int {
                delivered.fetch_add(1, std::memory_order_relaxed);
                if (std::this_thread::get_id() == producerId) {
                    onProducer.fetch_add(1, std::memory_order_relaxed);
                }
                if (holdFirst.exchange(false, std::memory_order_acq_rel)) {
                    holderInside.count_down();
                    releaseHolder.wait();
                }
                return static_cast<int>(size);
            });
        REQUIRE(client.openSocket("127.0.0.1", 9));
        client.setConnectionParams(token, key, dish::proto::kProtocolVersion);

        std::thread holder([&client] { client.sendReport(0, 0x1000U, 0, 0, 1, 0, 0, 0, 0); });
        holderInside.wait();

        std::uint64_t allocs = 0U;
        {
            const ZeroAllocScope guard;
            for (int i = 0; i < kRounds; ++i) {
                const auto n = static_cast<std::int16_t>(i);
                client.sendReport(0, 0x1000U, 0, 0, n, 0, 0, 0, 0);
                client.sendMotion(0, n, 0, 0, 0, 0, 0, 1000U);
                client.sendTouchpad(0, true, 1, n, 0, false, 0, 0, 0, false, 1U);
                static_cast<void>(client.sendMicAudio(0, static_cast<std::uint16_t>(i), opus.data(),
                                                      opus.size()));
            }
            allocs = guard.count();
        }
        CHECK(allocs == 0U);
        CHECK(onProducer.load() == 0);

        releaseHolder.count_down();
        holder.join();
        client.closeSocket();

        CHECK(delivered.load() == 1 + kTotalReports);
    }
}

TEST_CASE("alloc law 9: SpeakerPlayoutEngine performs zero steady-state heap allocations on "
          "deliver, Opus decode, jitter reorder, and 4-channel DualSense spread",
          "[alloc][laws][audio]") {
    ZeroAllocAudioGateway gateway;
    dish::source::audio::SpeakerPlayoutEngine engine(
        &gateway,
        [] { return dish::audio::OpusStreamDecoder::create(dish::audio::Stream::Speaker); },
        dish::source::audio::PlayoutDispatch::Inline);

    const std::string connId = "conn-alloc-playout";
    dish::source::audio::SpeakerVoiceTarget target;
    target.connectionId = connId;
    target.controllerIndex = 0;
    target.slotId = "slot-ds5";
    target.playbackDeviceName = "DualSense Wireless";
    target.lane = dish::source::audio::PlayoutLane::Haptic;
    target.deviceChannels = 4; // exercises voice.spread 2ch -> 4ch lane placement
    engine.reconcile({target});

    auto opusEnc = dish::audio::OpusStreamEncoder::create(dish::audio::Stream::Speaker);
    REQUIRE(opusEnc != nullptr);
    constexpr std::size_t kSamples = static_cast<std::size_t>(dish::proto::kAudioFrameSamples) * 2U;
    std::array<std::int16_t, kSamples> pcm{};
    for (std::size_t i = 0U; i < kSamples; ++i) {
        pcm[i] = static_cast<std::int16_t>((i % 32U) * 300U);
    }
    std::array<std::uint8_t, 256> encoded{};
    const std::size_t encLen = opusEnc->encode(pcm.data(), dish::proto::kAudioFrameSamples,
                                               encoded.data(), encoded.size());
    REQUIRE(encLen > 0U);

    // Warm up start threshold.
    for (std::uint16_t seq = 1U; seq <= 4U; ++seq) {
        engine.deliver(connId, 0, dish::source::audio::PlayoutLane::Haptic, seq, encoded.data(),
                       encLen);
    }
    const std::uint64_t callsBefore = gateway.queuedCalls;

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        // Deliver out-of-order pair (seq+1 then seq) and a missing-packet gap (seq 30 skipped).
        for (std::uint16_t seq = 5U; seq <= 64U; ++seq) {
            if (seq == 30U) { continue; }
            if (seq == 10U) {
                engine.deliver(connId, 0, dish::source::audio::PlayoutLane::Haptic, 11U,
                               encoded.data(), encLen);
                engine.deliver(connId, 0, dish::source::audio::PlayoutLane::Haptic, 10U,
                               encoded.data(), encLen);
                ++seq;
                continue;
            }
            engine.deliver(connId, 0, dish::source::audio::PlayoutLane::Haptic, seq, encoded.data(),
                           encLen);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(gateway.queuedCalls >= callsBefore + 55U);
}

TEST_CASE("alloc law 10: SPSC retired-input handoff performs zero allocations on hot input thread",
          "[alloc][laws][sdl]") {
    dish::thread::SpscRing<const void*, 16U> retired;
    int dummy = 42;
    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 128; ++i) {
            CHECK(retired.tryPush(&dummy));
            const void* popped = nullptr;
            CHECK(retired.tryPop(popped));
            CHECK(popped == &dummy);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
}

TEST_CASE("alloc law 11: MoonlightControlChannel direct sends perform zero heap allocations, "
          "zero ENet slab fallbacks across all threads, and zero sends or allocs when contended",
          "[alloc][laws][moonlight]") {
    using namespace std::chrono_literals;
    constexpr std::array<std::uint8_t, 16> kKey = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                                                   0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x01};

    SECTION("uncontended direct sends: zero process-wide allocs and zero ENet slab fallbacks") {
        dish::test::MoonlightLoopbackPeer peer(kKey);
        REQUIRE(peer.listening());

        dish::net::MoonlightControlChannel channel;
        REQUIRE(channel.connect("127.0.0.1", peer.port(), kKey, 0U, 5000));
        REQUIRE(channel.isConnected());
        const auto peerDeadline = std::chrono::steady_clock::now() + 5s;
        while (!peer.connected() && std::chrono::steady_clock::now() < peerDeadline) {
            std::this_thread::sleep_for(1ms);
        }
        REQUIRE(peer.connected());

        // Warm up one direct send + ACK cycle outside the allocation guard.
        dish::moonlight::ControllerState warm;
        warm.controllerNumber = 0U;
        warm.activeGamepadMask = 1U;
        warm.rightStickX = 100;
        channel.sendControllerState(warm);
        const auto warmDeadline = std::chrono::steady_clock::now() + 5s;
        while (peer.receivedInput() < 1U && std::chrono::steady_clock::now() < warmDeadline) {
            std::this_thread::sleep_for(1ms);
        }
        REQUIRE(peer.receivedInput() >= 1U);
        peer.resetCounters();

        const std::uint64_t fallbackBefore = dish::net::enetSlabFallbackAllocations();
        std::uint64_t allocs = 0U;
        constexpr std::uint64_t kRounds = 80U;
        constexpr std::uint64_t kExpected = kRounds * 3U;
        {
            const ProcessZeroAllocScope guard;
            for (std::uint64_t i = 0U; i < kRounds; ++i) {
                dish::moonlight::ControllerState st;
                st.controllerNumber = 0U;
                st.activeGamepadMask = 1U;
                st.buttonFlags = 0x1000U;
                st.leftStickX = static_cast<std::int16_t>(i * 10U);
                st.rightStickX = static_cast<std::int16_t>(i);
                channel.sendControllerState(st);
                channel.sendControllerMotion(0U, dish::moonlight::kMotionGyro, 0.1F, -0.2F, 0.3F);
                channel.sendControllerTouch(0U, dish::moonlight::kTouchEventMove, 1U, 0.5F, 0.5F,
                                            1.0F);
                std::this_thread::sleep_for(250us);
            }
            const auto rxDeadline = std::chrono::steady_clock::now() + 5s;
            while (peer.receivedInput() < kExpected &&
                   std::chrono::steady_clock::now() < rxDeadline) {
                std::this_thread::sleep_for(1ms);
            }
            allocs = guard.count();
        }
        const std::uint64_t fallbackAfter = dish::net::enetSlabFallbackAllocations();

        channel.stop(false);
        peer.stop();

        CHECK(allocs == 0U);
        CHECK(fallbackAfter == fallbackBefore);
        CHECK(peer.receivedInput() == kExpected);
        CHECK(peer.rejected() == 0U);
    }

    SECTION("contended producer leaves Moonlight reports with zero sends and zero allocations") {
        struct ContendHook {
            std::thread::id producerId;
            std::atomic<bool> blockFirst{true};
            std::latch holderInside{1};
            std::latch releaseHolder{1};
            std::atomic<std::uint64_t> producerFlushes{0U};

            static void onFlush(void* raw) noexcept {
                auto* self = static_cast<ContendHook*>(raw);
                if (std::this_thread::get_id() == self->producerId) {
                    self->producerFlushes.fetch_add(1U, std::memory_order_relaxed);
                }
                if (self->blockFirst.exchange(false, std::memory_order_acq_rel)) {
                    self->holderInside.count_down();
                    self->releaseHolder.wait();
                }
            }
        } hook{std::this_thread::get_id()};

        dish::test::MoonlightLoopbackPeer peer(kKey);
        REQUIRE(peer.listening());

        dish::net::MoonlightControlChannel channel;
        REQUIRE(channel.connect("127.0.0.1", peer.port(), kKey, 0U, 5000));
        const auto peerDeadline = std::chrono::steady_clock::now() + 5s;
        while (!peer.connected() && std::chrono::steady_clock::now() < peerDeadline) {
            std::this_thread::sleep_for(1ms);
        }
        REQUIRE(peer.connected());
        // Let initial connect settle before installing the flush-blocking hook.
        std::this_thread::sleep_for(15ms);
        dish::net::MoonlightControlChannelTestAccess::setFlushHook(channel, &ContendHook::onFlush,
                                                                   &hook);

        const std::uint64_t fallbackBefore = dish::net::enetSlabFallbackAllocations();

        std::thread holder([&channel] {
            dish::moonlight::ControllerState first;
            first.controllerNumber = 0U;
            first.activeGamepadMask = 1U;
            first.rightStickX = 1;
            channel.sendControllerState(first);
        });
        hook.holderInside.wait();

        constexpr std::uint64_t kRounds = 40U;
        constexpr std::uint64_t kProducerReports = kRounds * 3U;
        std::uint64_t allocs = 0U;
        {
            const ZeroAllocScope guard;
            for (std::uint64_t i = 0U; i < kRounds; ++i) {
                dish::moonlight::ControllerState st;
                st.controllerNumber = 0U;
                st.activeGamepadMask = 1U;
                st.rightStickX = static_cast<std::int16_t>(i + 2U);
                channel.sendControllerState(st);
                channel.sendControllerMotion(0U, dish::moonlight::kMotionGyro, 0.2F, 0.1F, -0.3F);
                channel.sendControllerTouch(0U, dish::moonlight::kTouchEventMove, 1U, 0.25F, 0.75F,
                                            1.0F);
            }
            allocs = guard.count();
        }
        CHECK(allocs == 0U);
        CHECK(hook.producerFlushes.load(std::memory_order_acquire) == 0U);

        hook.releaseHolder.count_down();
        holder.join();

        const auto rxDeadline = std::chrono::steady_clock::now() + 5s;
        while (peer.receivedInput() < 1U + kProducerReports &&
               std::chrono::steady_clock::now() < rxDeadline) {
            std::this_thread::sleep_for(1ms);
        }
        const std::uint64_t fallbackAfter = dish::net::enetSlabFallbackAllocations();

        channel.stop(false);
        peer.stop();

        CHECK(peer.receivedInput() == 1U + kProducerReports);
        CHECK(peer.rejected() == 0U);
        CHECK(fallbackAfter == fallbackBefore);
    }
}
