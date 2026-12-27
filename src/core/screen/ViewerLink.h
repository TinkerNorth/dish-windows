// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free inter-thread rings and atomic telemetry shared between MediaReceive,
// MediaDecode, and MediaAudio threads (built on dish::thread::SpscRing with zero
// alignas(64) / MSVC C4324 warnings).

#pragma once

#include "core/screen/FrameStore.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/StreamClock.h"
#include "core/thread/SpscRing.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

struct DecodedFrame {
    std::uint32_t frame = 0;
    std::uint64_t atUs = 0;
    bool shown = false;
};

struct SoundPacket {
    std::uint32_t seq = 0;
    std::uint32_t sendTimeUs = 0;
    std::uint16_t primaryBytes = 0;
    std::uint16_t previousBytes = 0;
    std::uint8_t channels = kSoundChannels;
    bool pcm16 = false;
    std::array<std::uint8_t, kMediaInnerMaxBytes> bytes{};
};

struct DecoderLink {
    thread::SpscRing<ReadyFrame, 32> ready;
    thread::SpscRing<std::uint8_t, 32> givenBack;
    thread::SpscRing<DecodedFrame, 32> decoded;
    std::atomic<bool> behind{false};
    std::atomic<std::uint16_t> decode10us{0};
    std::atomic<std::uint32_t> life{0};
    std::atomic<bool> takesKeyframe{true};
};

struct SoundLink {
    thread::SpscRing<SoundPacket, 64> packets;
};

struct ViewerCounters {
    std::atomic<std::uint64_t> heardUs{kUnknownUs};
    std::atomic<std::uint64_t> roundTripUs{kUnknownUs};
    std::atomic<std::uint64_t> latencyUs{kUnknownUs};
    std::atomic<std::uint64_t> bitsPerSecond{0};
    std::atomic<std::uint64_t> shownPerSecond{0};
    std::atomic<std::uint64_t> framesShown{0};
    std::atomic<std::uint64_t> framesLost{0};
    std::atomic<std::uint64_t> framesRepaired{0};
    std::atomic<std::uint64_t> framesDropped{0};
    std::atomic<std::uint16_t> decode10us{0};
    std::atomic<std::uint32_t> captureUs{0};
    std::atomic<std::uint32_t> encodeUs{0};
    std::atomic<std::uint32_t> hostQueueUs{0};
    std::atomic<std::uint32_t> pipelineUs{0};
    std::atomic<std::uint32_t> jitterUs{0};
    std::atomic<std::int32_t> lossPerMillion{kLossUnmeasured};
    std::atomic<bool> hdr10Active{false};
    std::atomic<bool> chroma444Active{false};
    std::atomic<bool> cursorVisible{false};
    std::atomic<std::int16_t> cursorX{0};
    std::atomic<std::int16_t> cursorY{0};
    std::atomic<std::uint16_t> cursorShapeGen{0};
    std::atomic<std::uint8_t> cursorStandardShape{0};
    std::atomic<bool> cursorIsStandardShape{false};
    std::atomic<std::uint8_t> cursorHotspotX{0};
    std::atomic<std::uint8_t> cursorHotspotY{0};
    std::atomic<bool> decoderRunning{false};
    std::atomic<bool> decoderSpent{false};
    std::atomic<bool> behind{false};
    std::atomic<bool> pathLate{false};
    std::atomic<bool> cannotCapture{false};
    std::atomic<bool> ended{false};
    std::atomic<std::uint8_t> endReason{0};

    void reset() noexcept {
        constexpr auto kRelaxed = std::memory_order_relaxed;
        heardUs.store(kUnknownUs, kRelaxed);
        roundTripUs.store(kUnknownUs, kRelaxed);
        latencyUs.store(kUnknownUs, kRelaxed);
        bitsPerSecond.store(0ULL, kRelaxed);
        shownPerSecond.store(0ULL, kRelaxed);
        framesShown.store(0ULL, kRelaxed);
        framesLost.store(0ULL, kRelaxed);
        framesRepaired.store(0ULL, kRelaxed);
        framesDropped.store(0ULL, kRelaxed);
        decode10us.store(0U, kRelaxed);
        captureUs.store(0U, kRelaxed);
        encodeUs.store(0U, kRelaxed);
        hostQueueUs.store(0U, kRelaxed);
        pipelineUs.store(0U, kRelaxed);
        jitterUs.store(0U, kRelaxed);
        lossPerMillion.store(kLossUnmeasured, kRelaxed);
        hdr10Active.store(false, kRelaxed);
        chroma444Active.store(false, kRelaxed);
        cursorVisible.store(false, kRelaxed);
        cursorX.store(0, kRelaxed);
        cursorY.store(0, kRelaxed);
        cursorShapeGen.store(0U, kRelaxed);
        cursorStandardShape.store(0U, kRelaxed);
        cursorIsStandardShape.store(false, kRelaxed);
        cursorHotspotX.store(0U, kRelaxed);
        cursorHotspotY.store(0U, kRelaxed);
        decoderRunning.store(false, kRelaxed);
        decoderSpent.store(false, std::memory_order_release);
        behind.store(false, kRelaxed);
        pathLate.store(false, kRelaxed);
        cannotCapture.store(false, kRelaxed);
        ended.store(false, std::memory_order_release);
        endReason.store(0U, kRelaxed);
    }
};

} // namespace dish::screen
