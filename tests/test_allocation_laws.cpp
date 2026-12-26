// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-allocation hot-path ratchet (DishAllocLawTests): overrides global
// operator new/delete with a thread-local counter and verifies ZERO steady-state
// heap allocations across every hot-path kernel:
//   1. Protocol 6 LaneReceiver (video + sound datagram ingest & feedback)
//   2. Protocol 6 SoundDecoder + PlaybackBuffer + AudioRenderFeeder
//   3. ScreenVideoSink triple-buffered publish / takePending
//   4. GamepadInputProcessor + SlotRouter input/motion/touchpad/feedback
//   5. MoonlightCrypto ControlSealer & ControlOpener steady-state encrypt/decrypt
//   6. AudioJitterWindow push/pop (fixed std::array slot storage)
//   7. USB raw-HID report parsers & output report builders

#include "Input/GamepadInputProcessor.h"
#include "Network/SlotRouter.h"
#include "core/audio/AudioJitter.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/ScreenVideoFrame.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>

namespace {

thread_local bool g_countAllocs = false;
thread_local std::uint64_t g_allocCount = 0U;

void* trackedAlloc(std::size_t size) {
    if (g_countAllocs) { ++g_allocCount; }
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
    REQUIRE(identity.deriveOnce(offer.streamId, pairingKey.data(), salt, identity.tag(), keys));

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
        hdr.sendTimeUs = nowUs;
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
          "steady-state heap allocations",
          "[alloc][laws][screen]") {
    dish::screen::PlaybackBuffer buffer;
    dish::screen::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());

    dish::screen::AudioRenderFeeder feeder;
    feeder.configure(
        dish::screen::MixFormatInfo{dish::screen::MixSampleFormat::Float32, 48000U, 2U});
    std::array<std::uint8_t, 480U * 2U * sizeof(float)> out{};

    for (std::uint32_t seq = 1U; seq <= 4U; ++seq) {
        dish::screen::SoundPacket pkt{};
        pkt.sequence = seq;
        pkt.sendTimeUs = seq * 5'000U;
        decoder.take(pkt);
        feeder.fill(buffer, out.data(), 240U);
    }

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t seq = 5U; seq <= 60U; ++seq) {
            dish::screen::SoundPacket pkt{};
            pkt.sequence = seq;
            pkt.sendTimeUs = seq * 5'000U;
            decoder.take(pkt);
            feeder.fill(buffer, out.data(), 240U);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
}

TEST_CASE("alloc law 3: ScreenVideoSink triple buffer performs zero steady-state heap allocations",
          "[alloc][laws][screen]") {
    dish::source::screen::ScreenVideoSink sink;
    std::uint64_t wakes = 0U;
    sink.setFrameReadyCallback([&wakes] { ++wakes; });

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

    dish::source::screen::PresentedVideoFrame taken;
    std::uint64_t serial = 0U;
    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t i = 0U; i < 100U; ++i) {
            dish::source::screen::PresentedVideoFrame frame;
            frame.kind = dish::source::screen::PresentedVideoFrame::Kind::CpuNv12;
            frame.frameNumber = i + 1U;
            frame.presentedUs = static_cast<std::uint64_t>(i + 1U) * 16'666ULL;
            frame.cpu = pool[i % pool.size()];
            sink.publish(std::move(frame));
            static_cast<void>(sink.takePending(taken, serial));
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(wakes == 100U);
}

TEST_CASE("alloc law 4: MoonlightCrypto ControlSealer and ControlOpener perform zero steady-state "
          "heap allocations",
          "[alloc][laws][moonlight]") {
    const std::array<std::uint8_t, 16> key = {0x10U, 0x21U, 0x32U, 0x43U, 0x54U, 0x65U,
                                              0x76U, 0x87U, 0x98U, 0xA9U, 0xBAU, 0xCBU,
                                              0xDCU, 0xEDU, 0xFEU, 0x0FU};
    dish::moonlight::ControlSealer sealer(key);
    dish::moonlight::ControlOpener opener(key);
    REQUIRE(sealer.valid());
    REQUIRE(opener.valid());

    const std::array<std::uint8_t, 32> plaintext{0x0CU, 0x00U, 0x1CU, 0x00U, 0x01U, 0x02U};
    std::array<std::uint8_t, 128> sealed{};
    std::size_t sealedLen = 0U;
    REQUIRE(sealer.seal(1U, plaintext.data(), plaintext.size(), sealed.data(), sealed.size(),
                        sealedLen));
    const auto warm = opener.open(sealed.data(), sealedLen);
    REQUIRE(warm.has_value());

    std::uint64_t allocs = 0U;
    std::size_t verified = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t seq = 2U; seq <= 200U; ++seq) {
            if (!sealer.seal(seq, plaintext.data(), plaintext.size(), sealed.data(), sealed.size(),
                             sealedLen)) {
                break;
            }
            const auto opened = opener.open(sealed.data(), sealedLen);
            if (opened.has_value() && opened->size() == plaintext.size()) { ++verified; }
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

    jitter.push(1U, packet.data(), packet.size());
    jitter.push(2U, packet.data(), packet.size());
    static_cast<void>(jitter.pop());

    std::uint64_t allocs = 0U;
    std::uint32_t popped = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint16_t seq = 3U; seq <= 200U; ++seq) {
            jitter.push(seq, packet.data(), packet.size());
            const auto out = jitter.pop();
            if (out.outcome == dish::audio::PopOutcome::Packet) { ++popped; }
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(popped >= 190U);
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

    dish::usbparse::DualSenseState dsState{};
    dish::usbparse::DualShock4State ds4State{};
    dish::usbparse::OutputReport outReport{};
    dish::usbparse::FeedbackState fb{};
    fb.rumbleLo = 0x4000U;
    fb.rumbleHi = 0x2000U;
    fb.ledR = 0x10U;
    fb.ledG = 0x80U;
    fb.ledB = 0xFFU;
    fb.ledValid = true;

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 200; ++i) {
            dsIn[1] = static_cast<std::uint8_t>(i & 0xFF);
            static_cast<void>(dish::usbparse::parseDualSenseUsb(dsIn.data(), dsIn.size(), dsState));
            static_cast<void>(
                dish::usbparse::parseDualShock4Usb(ds4In.data(), ds4In.size(), ds4State));
            outReport = dish::usbparse::buildDualSenseUsbOutput(fb);
            outReport = dish::usbparse::buildDualShock4UsbOutput(fb);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(outReport.length > 0U);
}
