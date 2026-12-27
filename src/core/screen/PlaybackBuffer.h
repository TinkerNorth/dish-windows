// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free SPSC 48 kHz multi-channel (2.0 / 5.1 / 7.1) int16 PCM ring buffer
// between MediaAudio decode and the WASAPI IAudioClient3 render callback.
// Explicit cache-line padding avoids alignas(64) / MSVC C4324.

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
    // 4096 frames (~85.3 ms at 48 kHz); power of two for bitmask indexing.
    static constexpr std::uint32_t kCapacityFrames = 4096U;
    static constexpr std::uint32_t kMinDepthFrames = 432U;  // 9 ms (8-10 ms target)
    static constexpr std::uint32_t kMaxDepthFrames = 1200U; // 25 ms
    static constexpr std::uint32_t kMaxChannels = kSoundMaxChannels;

    PlaybackBuffer() noexcept = default;
    PlaybackBuffer(const PlaybackBuffer&) = delete;
    PlaybackBuffer& operator=(const PlaybackBuffer&) = delete;

    // Configures active channel count (2, 6, or 8) on stream setup/change.
    // Atomically latches the new layout alongside a flush boundary so the
    // consumer switches channels strictly on the flush barrier without torn
    // stride mismatches.
    void setChannels(std::uint32_t channels) noexcept {
        const std::uint32_t normalized = normalizeChannels(channels);
        const std::uint32_t prev =
            producerChannels_.exchange(normalized, std::memory_order_acq_rel);
        if (prev != normalized) { publishFlush(normalized); }
    }

    std::uint32_t channels() const noexcept {
        return producerChannels_.load(std::memory_order_acquire);
    }

    std::uint32_t consumerChannels() const noexcept { return activeChannels_; }

    bool isPriming() const noexcept { return priming_.load(std::memory_order_relaxed); }

    // Producer-side flush request: records the current write position and active
    // channel count atomically so the consumer discards everything queued up to
    // this point and re-primes on its next take() or applyPendingFlush(), without
    // violating SPSC ownership of tail_/priming_ or clobbering wantedFrames_.
    void requestFlush() noexcept {
        publishFlush(producerChannels_.load(std::memory_order_acquire));
    }

    // Consumer-side flush application: advances tail_ to any pending flush
    // target, latches the flush-aligned channel layout, and re-primes without
    // discarding frames added after the flush.
    void applyPendingFlush() noexcept {
        const std::uint64_t gen = flushGen_.load(std::memory_order_acquire);
        if (gen == seenFlushGen_) { return; }
        const std::uint64_t packed = flushState_.load(std::memory_order_acquire);
        const std::uint64_t target = packed & kTargetMask;
        const std::uint32_t nextCh =
            normalizeChannels(static_cast<std::uint32_t>(packed >> kChannelShift));
        const std::uint64_t h = head_.value.load(std::memory_order_acquire);
        const std::uint64_t t = tail_.value.load(std::memory_order_relaxed);
        const std::uint64_t clampedTarget = std::min(target, h);
        if (clampedTarget > t) { tail_.value.store(clampedTarget, std::memory_order_release); }
        activeChannels_ = nextCh;
        priming_.store(true, std::memory_order_relaxed);
        seenFlushGen_ = gen;
    }

    // Consumer-side stream stop: applies any pending producer flush and puts
    // the consumer back into priming state without clobbering wantedFrames_ or
    // discarding newer post-flush frames.
    void reprimeConsumer() noexcept {
        applyPendingFlush();
        priming_.store(true, std::memory_order_relaxed);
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
        const std::uint64_t flushTarget = flushState_.load(std::memory_order_acquire) & kTargetMask;
        const std::uint64_t t = std::max(tail_.value.load(std::memory_order_acquire), flushTarget);
        return h >= t ? static_cast<std::uint32_t>(std::min<std::uint64_t>(h - t, kCapacityFrames))
                      : 0U;
    }

    std::uint32_t timesDry() const noexcept { return timesDry_.load(std::memory_order_relaxed); }

    std::uint32_t mostAskedFrames() const noexcept {
        return mostAskedFrames_.load(std::memory_order_relaxed);
    }

    // Producer (SoundDecoder thread): appends `frames` interleaved int16 samples
    // using the current producer channel count into fixed kMaxChannels-stride
    // ring slots so channel changes can never misalign ring indexing. Never blocks.
    std::uint32_t add(const std::int16_t* interleaved, std::uint32_t frames) noexcept {
        if (interleaved == nullptr || frames == 0U) { return 0U; }
        const std::uint32_t ch = producerChannels_.load(std::memory_order_relaxed);
        const std::uint64_t h = head_.value.load(std::memory_order_relaxed);
        const std::uint64_t t = tail_.value.load(std::memory_order_acquire);
        const std::uint64_t used = h >= t ? (h - t) : 0ULL;
        const std::uint64_t space = used < kCapacityFrames ? (kCapacityFrames - used) : 0ULL;
        const auto toWrite = static_cast<std::uint32_t>(std::min<std::uint64_t>(frames, space));
        if (toWrite == 0U) { return 0U; }

        const std::size_t bytesPerFrame = static_cast<std::size_t>(ch) * sizeof(std::int16_t);
        for (std::uint32_t i = 0U; i < toWrite; ++i) {
            const auto ringIdx = static_cast<std::size_t>((h + i) & kMask);
            std::memcpy(samples_.data() + (ringIdx * kMaxChannels),
                        interleaved + (static_cast<std::size_t>(i) * ch), bytesPerFrame);
        }
        head_.value.store(h + toWrite, std::memory_order_release);
        return toWrite;
    }

    // Consumer (WASAPI render thread): reads `frames` interleaved int16 samples
    // at the consumer's flush-aligned channel count and writes that exact channel
    // count to `*outChannels` (when non-null). Zero-fills shortfall or priming.
    std::uint32_t take(std::int16_t* dst, std::uint32_t frames,
                       std::uint32_t* outChannels = nullptr) noexcept {
        if (dst == nullptr || frames == 0U) {
            if (outChannels != nullptr) { *outChannels = activeChannels_; }
            return 0U;
        }
        recordAsked(frames);
        applyPendingFlush();

        std::uint64_t h = head_.value.load(std::memory_order_acquire);
        // Release-acquire barrier: if `h` reflects frames written after a
        // concurrent setChannels()/requestFlush(), `flushGen_` is guaranteed
        // visible now. Apply the flush before reading so pre- and post-switch
        // frames can never be mixed under the wrong channel count.
        if (flushGen_.load(std::memory_order_acquire) != seenFlushGen_) {
            applyPendingFlush();
            h = head_.value.load(std::memory_order_acquire);
        }

        const std::uint32_t ch = activeChannels_;
        if (outChannels != nullptr) { *outChannels = ch; }

        const std::uint64_t t = tail_.value.load(std::memory_order_relaxed);
        const std::uint64_t available = h >= t ? (h - t) : 0ULL;

        const bool priming = priming_.load(std::memory_order_relaxed);
        if (priming) {
            const std::uint32_t target =
                std::max(wantedFrames_.load(std::memory_order_relaxed), frames);
            if (available < target) {
                std::memset(dst, 0, static_cast<std::size_t>(frames) * ch * sizeof(std::int16_t));
                return 0U;
            }
            priming_.store(false, std::memory_order_relaxed);
        }

        const auto toRead = static_cast<std::uint32_t>(std::min<std::uint64_t>(frames, available));
        if (toRead > 0U) {
            const std::size_t bytesPerFrame = static_cast<std::size_t>(ch) * sizeof(std::int16_t);
            for (std::uint32_t i = 0U; i < toRead; ++i) {
                const auto ringIdx = static_cast<std::size_t>((t + i) & kMask);
                std::memcpy(dst + (static_cast<std::size_t>(i) * ch),
                            samples_.data() + (ringIdx * kMaxChannels), bytesPerFrame);
            }
            tail_.value.store(t + toRead, std::memory_order_release);
        }

        if (toRead < frames) {
            const std::uint32_t missing = frames - toRead;
            std::memset(dst + (static_cast<std::size_t>(toRead) * ch), 0,
                        static_cast<std::size_t>(missing) * ch * sizeof(std::int16_t));
            priming_.store(true, std::memory_order_relaxed);
            timesDry_.fetch_add(1U, std::memory_order_relaxed);
        }
        return toRead;
    }

    static constexpr std::uint32_t normalizeChannels(std::uint32_t channels) noexcept {
        if (channels == 6U) { return 6U; }
        if (channels == 8U) { return 8U; }
        return kSoundChannels;
    }

  private:
    static constexpr std::uint64_t kMask = kCapacityFrames - 1U;
    static constexpr std::size_t kLineBytes = 64;
    static constexpr unsigned int kChannelShift = 60U;
    static constexpr std::uint64_t kTargetMask = (1ULL << kChannelShift) - 1ULL;

    struct Position {
        std::atomic<std::uint64_t> value{0ULL};
        std::array<char, kLineBytes - sizeof(std::atomic<std::uint64_t>)> padding{};
    };
    static_assert(sizeof(Position) == kLineBytes);

    void publishFlush(std::uint32_t nextChannels) noexcept {
        const std::uint64_t h = head_.value.load(std::memory_order_relaxed) & kTargetMask;
        const std::uint64_t packed =
            (static_cast<std::uint64_t>(nextChannels) << kChannelShift) | h;
        flushState_.store(packed, std::memory_order_release);
        flushGen_.fetch_add(1ULL, std::memory_order_release);
    }

    void recordAsked(std::uint32_t frames) noexcept {
        std::uint32_t prev = mostAskedFrames_.load(std::memory_order_relaxed);
        while (frames > prev &&
               !mostAskedFrames_.compare_exchange_weak(prev, frames, std::memory_order_relaxed)) {}
    }

    std::array<std::int16_t, static_cast<std::size_t>(kCapacityFrames) * kMaxChannels> samples_{};
    Position head_{};
    Position tail_{};
    std::atomic<std::uint64_t> flushState_{static_cast<std::uint64_t>(kSoundChannels)
                                           << kChannelShift};
    std::atomic<std::uint64_t> flushGen_{0ULL};
    std::uint64_t seenFlushGen_ = 0ULL;
    std::uint32_t activeChannels_ = kSoundChannels;
    std::atomic<std::uint32_t> producerChannels_{kSoundChannels};
    std::atomic<std::uint32_t> wantedFrames_{kMinDepthFrames};
    std::atomic<std::uint32_t> timesDry_{0U};
    std::atomic<std::uint32_t> mostAskedFrames_{0U};
    std::atomic<bool> priming_{true};
};

} // namespace dish::screen
