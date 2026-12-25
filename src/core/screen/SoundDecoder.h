// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Opus 48 kHz stereo 5 ms restricted-low-delay decoder with REDUNDANT packet
// recovery, PLC concealment, adaptive 15-25 ms target buffer depth, and 1 ms
// linear crossfade trim on drift.

#pragma once

#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ViewerLink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

struct OpusDecoder;

namespace dish::screen {

struct OpusDecoderDeleter {
    void operator()(::OpusDecoder* decoder) const noexcept;
};

class SoundDecoder {
  public:
    static constexpr std::uint32_t kMostConcealed = 8U;
    static constexpr std::uint32_t kSpareFrames = kSoundPacketFrames * 2U;
    static constexpr std::uint32_t kPauseUs = 100'000U;
    static constexpr std::uint32_t kSteadyPackets = 400U; // 2 s at 5 ms/packet

    explicit SoundDecoder(PlaybackBuffer& buffer) noexcept;
    ~SoundDecoder();

    SoundDecoder(const SoundDecoder&) = delete;
    SoundDecoder& operator=(const SoundDecoder&) = delete;

    bool isReady() const noexcept { return decoder_ != nullptr && fresh_ != nullptr; }

    void take(const SoundPacket& packet) noexcept;
    void forget() noexcept;

    std::uint32_t depthFrames() const noexcept { return depth_; }
    std::uint64_t concealedPackets() const noexcept { return concealed_; }
    std::uint64_t redundantRecovered() const noexcept { return recovered_; }
    std::uint64_t skippedPackets() const noexcept { return skipped_; }

  private:
    using Samples =
        std::array<std::int16_t, static_cast<std::size_t>(kSoundPacketFrames) * kSoundChannels>;

    void startOver() noexcept;
    void decode(const std::uint8_t* packet, std::size_t len) noexcept;
    void add(Samples& samples) noexcept;
    void adapt(const SoundPacket& packet) noexcept;
    void setDepth(std::uint32_t frames) noexcept;
    void setLeastDepth(std::uint32_t frames) noexcept;

    PlaybackBuffer& buffer_;
    std::unique_ptr<::OpusDecoder, OpusDecoderDeleter> decoder_;
    std::unique_ptr<::OpusDecoder, OpusDecoderDeleter> fresh_;

    std::uint32_t next_ = 0U;
    std::uint32_t leastDepth_ = PlaybackBuffer::kMinDepthFrames;
    std::uint32_t depth_ = PlaybackBuffer::kMinDepthFrames;
    std::uint32_t dryBefore_ = 0U;
    std::uint32_t lastSendUs_ = 0U;
    std::uint32_t steady_ = 0U;
    bool hasSkipped_ = false;

    Samples samples_{};
    Samples skippedSamples_{};

    std::uint64_t concealed_ = 0ULL;
    std::uint64_t recovered_ = 0ULL;
    std::uint64_t skipped_ = 0ULL;
};

} // namespace dish::screen
