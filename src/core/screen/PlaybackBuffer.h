// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free SPSC 48 kHz stereo int16 PCM ring buffer between MediaAudio decode
// and the WASAPI IAudioClient3 render callback. Explicit cache-line padding
// avoids alignas(64) / MSVC C4324.

#pragma once

#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dish::screen {

class PlaybackBuffer {
  public:
    // 4096 stereo frames (~85.3 ms at 48 kHz); power of two for bitmask indexing.
    static constexpr std::uint32_t kCapacityFrames = 4096U;
    static constexpr std::uint32_t kMinDepthFrames = 720U;  // 15 ms
    static constexpr std::uint32_t kMaxDepthFrames = 1200U; // 25 ms

    PlaybackBuffer() noexcept = default;
    PlaybackBuffer(const PlaybackBuffer&) = delete;
    PlaybackBuffer& operator=(const PlaybackBuffer&) = delete;

    void reset() noexcept {
        const std::uint64_t h = head_.value.load(std::memory_order_acquire);
        tail_.value.store(h, std::memory_order_release);
        priming_.store(true, std::memory_order_release);
        wantedFrames_.store(kMinDepthFrames, std::memory_order_relaxed);
    }

    void want(std::uint32_t frames) noexcept {
        const std::uint32_t clamped =
            std::clamp(frames, kMinDepthFrames, kCapacityFrames - kSoundPacketFrames);
        wantedFrames_.store(clamped, std::memory_order_relaxed);
    }

    std::uint32_t wantedFrames() const noexcept {
        return wantedFrames_.load(std::memory_order_relaxed);
    }

    std::uint32_t waitingFrames() const noexcept {
        const std::uint64_t h = head_.value.load(std::memory_order_acquire);
        const std::uint64_t t = tail_.value.load(std::memory_order_acquire);
        return h >= t ? static_cast<std::uint32_t>(std::min<std::uint64_t>(h - t, kCapacityFrames))
                      : 0U;
    }

    std::uint32_t timesDry() const noexcept { return timesDry_.load(std::memory_order_relaxed); }

    std::uint32_t mostAskedFrames() const noexcept {
        return mostAskedFrames_.load(std::memory_order_relaxed);
    }

    // Producer (SoundDecoder thread): appends `frames` interleaved stereo int16 samples.
    // Returns frames written (drops tail if ring is full; never blocks).
    std::uint32_t add(const std::int16_t* interleaved, std::uint32_t frames) noexcept {
        if (interleaved == nullptr || frames == 0U) { return 0U; }
        const std::uint64_t h = head_.value.load(std::memory_order_relaxed);
        const std::uint64_t t = tail_.value.load(std::memory_order_acquire);
        const std::uint64_t used = h >= t ? (h - t) : 0ULL;
        const std::uint64_t space = used < kCapacityFrames ? (kCapacityFrames - used) : 0ULL;
        const auto toWrite = static_cast<std::uint32_t>(std::min<std::uint64_t>(frames, space));
        if (toWrite == 0U) { return 0U; }

        const auto start = static_cast<std::uint32_t>(h & kMask);
        const std::uint32_t first = std::min(toWrite, kCapacityFrames - start);
        const std::uint32_t second = toWrite - first;
        std::memcpy(samples_.data() + (static_cast<std::size_t>(start) * kSoundChannels),
                    interleaved,
                    static_cast<std::size_t>(first) * kSoundChannels * sizeof(std::int16_t));
        if (second > 0U) {
            std::memcpy(samples_.data(),
                        interleaved + (static_cast<std::size_t>(first) * kSoundChannels),
                        static_cast<std::size_t>(second) * kSoundChannels * sizeof(std::int16_t));
        }
        head_.value.store(h + toWrite, std::memory_order_release);
        return toWrite;
    }

    // Consumer (WASAPI render thread): reads `frames` interleaved stereo int16 samples.
    // Zero-fills any shortfall or priming silence; returns count of real audio frames read.
    std::uint32_t take(std::int16_t* dst, std::uint32_t frames) noexcept {
        if (dst == nullptr || frames == 0U) { return 0U; }
        recordAsked(frames);

        const std::uint64_t h = head_.value.load(std::memory_order_acquire);
        const std::uint64_t t = tail_.value.load(std::memory_order_relaxed);
        const std::uint64_t available = h >= t ? (h - t) : 0ULL;

        bool priming = priming_.load(std::memory_order_relaxed);
        if (priming) {
            const std::uint32_t target =
                std::max(wantedFrames_.load(std::memory_order_relaxed), frames);
            if (available < target) {
                std::memset(dst, 0,
                            static_cast<std::size_t>(frames) * kSoundChannels *
                                sizeof(std::int16_t));
                return 0U;
            }
            priming_.store(false, std::memory_order_relaxed);
        }

        const auto toRead = static_cast<std::uint32_t>(std::min<std::uint64_t>(frames, available));
        if (toRead > 0U) {
            const auto start = static_cast<std::uint32_t>(t & kMask);
            const std::uint32_t first = std::min(toRead, kCapacityFrames - start);
            const std::uint32_t second = toRead - first;
            std::memcpy(dst, samples_.data() + (static_cast<std::size_t>(start) * kSoundChannels),
                        static_cast<std::size_t>(first) * kSoundChannels * sizeof(std::int16_t));
            if (second > 0U) {
                std::memcpy(
                    dst + (static_cast<std::size_t>(first) * kSoundChannels), samples_.data(),
                    static_cast<std::size_t>(second) * kSoundChannels * sizeof(std::int16_t));
            }
            tail_.value.store(t + toRead, std::memory_order_release);
        }

        if (toRead < frames) {
            const std::uint32_t missing = frames - toRead;
            std::memset(dst + (static_cast<std::size_t>(toRead) * kSoundChannels), 0,
                        static_cast<std::size_t>(missing) * kSoundChannels * sizeof(std::int16_t));
            priming_.store(true, std::memory_order_relaxed);
            timesDry_.fetch_add(1U, std::memory_order_relaxed);
        }
        return toRead;
    }

  private:
    static constexpr std::uint64_t kMask = kCapacityFrames - 1U;
    static constexpr std::size_t kLineBytes = 64;

    struct Position {
        std::atomic<std::uint64_t> value{0ULL};
        std::array<char, kLineBytes - sizeof(std::atomic<std::uint64_t>)> padding{};
    };
    static_assert(sizeof(Position) == kLineBytes);

    void recordAsked(std::uint32_t frames) noexcept {
        std::uint32_t prev = mostAskedFrames_.load(std::memory_order_relaxed);
        while (frames > prev &&
               !mostAskedFrames_.compare_exchange_weak(prev, frames, std::memory_order_relaxed)) {}
    }

    std::array<std::int16_t, static_cast<std::size_t>(kCapacityFrames) * kSoundChannels> samples_{};
    Position head_{};
    Position tail_{};
    std::atomic<std::uint32_t> wantedFrames_{kMinDepthFrames};
    std::atomic<std::uint32_t> timesDry_{0U};
    std::atomic<std::uint32_t> mostAskedFrames_{0U};
    std::atomic<bool> priming_{true};
};

} // namespace dish::screen
