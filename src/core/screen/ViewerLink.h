// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free inter-thread rings and atomic telemetry shared between MediaReceive,
// MediaDecode, and MediaAudio threads (built on dish::thread::SpscRing with zero
// alignas(64) / MSVC C4324 warnings).

#pragma once

#include "core/screen/FrameStore.h"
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
    std::atomic<std::uint16_t> decode10us{0};
    std::atomic<bool> decoderRunning{false};
    std::atomic<bool> decoderSpent{false};
    std::atomic<bool> behind{false};
    std::atomic<bool> pathLate{false};
    std::atomic<bool> cannotCapture{false};
    std::atomic<bool> ended{false};
    std::atomic<std::uint8_t> endReason{0};
};

} // namespace dish::screen
