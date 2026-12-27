// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room Moonlight RTP audio receiver (UDP 48000):
//   - Parses 12-byte RTP header (PT=97 Opus data, PT=127 RS(6,4) FEC parity)
//   - RS(6,4) GF(2^8) Reed-Solomon recovery (4 data + 2 parity per 20 ms block)
//     using Dish's runtime-SIMD Gf256 kernel
//   - Optional SS_ENC_AUDIO AES-128-CBC decryption (zero-alloc AudioAesCbcOpener)
//   - Emits 5 ms 48 kHz Opus packets (2.0 / 5.1 / 7.1) directly into
//     dish::screen::SoundLink feeding SoundDecoder + PlaybackBuffer + PI resampler.
//
// Pure Qt-free C++20; zero locks and zero steady-state heap allocations.
// Written clean-room from MIT Wolf wire specs; ZERO GPL code.

#pragma once

#include "core/moonlight/MoonlightCrypto.h"
#include "core/screen/ViewerLink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace dish::moonlight {

inline constexpr std::uint8_t kAudioRtpPtOpus = 97U;
inline constexpr std::uint8_t kAudioRtpPtFec = 127U;
inline constexpr std::size_t kAudioRtpHeaderBytes = 12U;
inline constexpr std::size_t kAudioFecHeaderBytes = 12U;
inline constexpr std::size_t kAudioRsDataShards = 4U;
inline constexpr std::size_t kAudioRsParityShards = 2U;
inline constexpr std::size_t kAudioRsTotalShards = kAudioRsDataShards + kAudioRsParityShards;
inline constexpr std::size_t kAudioMaxShardBytes = 1024U;

// Systematic Vandermonde RS(6,4) parity matrix rows over GF(2^8) (poly 0x11D,
// alpha = 2; Luigi Rizzo / OpenFEC / GameStream / Sunshine / Apollo layout):
//   Row 0: {0x77, 0x40, 0x38, 0x0e}
//   Row 1: {0xc7, 0xa7, 0x0d, 0x6c}
// Exposed so clean-room encoders/tests produce matching RS(6,4) parity blocks.
const std::array<std::array<std::uint8_t, kAudioRsDataShards>, kAudioRsParityShards>&
audioRsParityMatrix() noexcept;

void encodeAudioRsParity(const std::array<const std::uint8_t*, kAudioRsDataShards>& data,
                         const std::array<std::size_t, kAudioRsDataShards>& dataLens,
                         std::size_t shardBytes, std::uint8_t* parity0Out,
                         std::uint8_t* parity1Out) noexcept;

class MoonlightAudioStream {
  public:
    explicit MoonlightAudioStream(screen::SoundLink& soundLink,
                                  std::uint8_t channels = screen::kSoundChannels);

    MoonlightAudioStream(const MoonlightAudioStream&) = delete;
    MoonlightAudioStream& operator=(const MoonlightAudioStream&) = delete;

    bool armEncryption(const std::array<std::uint8_t, crypto::kAesKey128>& key,
                       std::uint32_t rikeyId);
    void setChannels(std::uint8_t channels) noexcept { channels_ = channels; }
    void setSoundReadyCallback(void* ctx, void (*cb)(void*) noexcept) noexcept {
        soundReadyCtx_ = ctx;
        soundReadyCb_ = cb;
    }

    // Hot path (MediaReceive audio thread): zero locks, zero allocations.
    void onDatagram(const std::uint8_t* datagram, std::size_t len, std::uint64_t nowUs) noexcept;

    void reset() noexcept;

    std::uint64_t packetsEmitted() const noexcept { return packetsEmitted_; }
    std::uint64_t packetsRecoveredFec() const noexcept { return packetsRecoveredFec_; }

  private:
    struct RsBlock {
        bool active = false;
        std::uint16_t baseSeq = 0U;
        std::uint16_t shardBytes = 0U;
        std::array<bool, kAudioRsTotalShards> present{};
        std::array<bool, kAudioRsDataShards> emitted{};
        std::array<std::uint16_t, kAudioRsTotalShards> lengths{};
        std::array<std::array<std::uint8_t, kAudioMaxShardBytes>, kAudioRsTotalShards> shards{};
    };

    void startBlock(std::uint16_t baseSeq) noexcept;
    void emitDataShard(std::uint16_t rtpSeq, const std::uint8_t* payload, std::size_t len,
                       std::uint64_t nowUs) noexcept;
    void tryRecoverBlock(std::uint64_t nowUs) noexcept;

    screen::SoundLink& soundLink_;
    std::uint8_t channels_ = screen::kSoundChannels;
    std::unique_ptr<crypto::AudioAesCbcOpener> audioOpener_;
    RsBlock block_{};
    std::uint32_t nextSoundSeq_ = 1U;

    void* soundReadyCtx_ = nullptr;
    void (*soundReadyCb_)(void*) noexcept = nullptr;

    std::uint64_t packetsEmitted_ = 0ULL;
    std::uint64_t packetsRecoveredFec_ = 0ULL;
};

} // namespace dish::moonlight
