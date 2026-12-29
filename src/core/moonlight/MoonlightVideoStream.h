// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room Moonlight RTP video receiver (UDP 47998):
//   - Parses 12-byte RTP + 4-byte ext + 16-byte NV_VIDEO_PACKET + 8-byte frame header
//   - Optional SS_ENC_VIDEO AES-128-GCM decryption (zero-alloc VideoAesGcmOpener)
//   - Multi-FEC block GF(2^8) Reed-Solomon recovery (up to 4 blocks/frame) using
//     Dish's runtime CPUID-dispatched SIMD Gf256 kernel
//   - Emits completed Annex-B / AV1 frames directly into dish::screen::DecoderLink
//     and produces 0x5502 FrameFecStatus / 0x0302 IDR / 0x0301 RFI feedback.
//
// Pure Qt-free C++20; zero locks and zero steady-state heap allocations.
// Written clean-room from MIT Wolf wire specs; ZERO GPL code.

#pragma once

#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/screen/ViewerLink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace dish::moonlight {

inline constexpr std::size_t kRtpHeaderBytes = 12U;
inline constexpr std::size_t kNvVideoReservedBytes = 4U;
inline constexpr std::size_t kNvVideoPacketBytes = 16U;
inline constexpr std::size_t kNvVideoFrameHeaderBytes = 8U;
inline constexpr std::size_t kNvVideoMinDatagramBytes =
    kRtpHeaderBytes + kNvVideoReservedBytes + kNvVideoPacketBytes;

inline constexpr std::uint8_t kNvFlagContainsPicData = 0x01U;
inline constexpr std::uint8_t kNvFlagEof = 0x02U;
inline constexpr std::uint8_t kNvFlagSof = 0x04U;

inline constexpr std::size_t kVideoMaxShardsPerBlock = 255U;
inline constexpr std::size_t kVideoMaxFecBlocks = 4U;
inline constexpr std::size_t kVideoMaxShardBytes = 1500U;
inline constexpr std::size_t kVideoSlabSlots = 4U;
inline constexpr std::uint64_t kRfiFallbackTimeoutUs = 250'000ULL;

struct ParsedVideoPacket {
    std::uint16_t rtpSeq = 0U;
    std::uint32_t rtpTimestamp = 0U;
    std::uint32_t streamPacketIndex = 0U;
    std::uint32_t frameIndex = 0U;
    std::uint8_t flags = 0U;
    std::uint8_t multiFecFlags = 0U;
    std::uint8_t blockIndex = 0U;
    std::uint8_t blockCount = 1U;
    std::uint16_t shardIndex = 0U;
    std::uint16_t dataShards = 0U;
    std::uint8_t fecPercentage = 0U;
    const std::uint8_t* payload = nullptr;
    std::size_t payloadLen = 0U;
};

// Pure parser for a Moonlight RTP video datagram (plain or post-SS_ENC_VIDEO decrypt).
bool parseVideoDatagram(const std::uint8_t* datagram, std::size_t len,
                        ParsedVideoPacket& out) noexcept;

// Pure serializer for tests and clean-room round-trip verification.
std::size_t encodeVideoDatagram(const ParsedVideoPacket& pkt, std::uint8_t* out,
                                std::size_t capacity) noexcept;

// Zero-allocation systematic Vandermonde RS parity matrix over GF(2^8) (poly 0x11D,
// alpha = 2; Luigi Rizzo / OpenFEC / GameStream / Sunshine / Apollo layout):
// builds the `parityShards x dataShards` parity submatrix of G = V * V_top^{-1}
// using caller-provided `scratch` (>= dataShards * dataShards * 2 bytes).
bool buildVandermondeParityInto(std::size_t dataShards, std::size_t parityShards,
                                std::uint8_t* scratch, std::size_t scratchCap,
                                std::uint8_t* parityOut, std::size_t parityCap) noexcept;

// Clean-room systematic Vandermonde RS parity matrix over GF(2^8) (poly 0x11D):
// builds the `parityShards x dataShards` parity submatrix of G = V * V_top^{-1}
// where V[r][c] = r^c in GF(2^8) (matching GameStream / Sunshine / Apollo / Wolf).
// Writes `parityShards * dataShards` bytes row-major into `parityOut`.
bool computeVideoVandermondeParity(std::size_t dataShards, std::size_t parityShards,
                                   std::uint8_t* parityOut, std::size_t parityCap);

// Computes `parityShards` systematic Vandermonde parity shards over `dataShards`
// equal-length (zero-padded to `shardBytes`) video FEC shards (each covering
// [NV_VIDEO_PACKET (16 B) | video payload]).
bool encodeVideoRsParity(const std::uint8_t* const* dataShardsPtr, const std::size_t* dataLens,
                         std::size_t dataShards, std::size_t parityShards, std::size_t shardBytes,
                         std::uint8_t* const* parityOut);

struct VideoFeedbackAction {
    bool sendFecStatus = false;
    FrameFecStatus fecStatus{};
    bool requestIdr = false;
    bool invalidateRefFrames = false;
    std::uint64_t rfiFirstFrame = 0ULL;
    std::uint64_t rfiLastFrame = 0ULL;
};

class MoonlightVideoStream {
  public:
    MoonlightVideoStream(screen::DecoderLink& decoderLink, screen::ViewerCounters& counters,
                         std::size_t maxFrameBytes = std::size_t{1024U} * std::size_t{1024U});

    MoonlightVideoStream(const MoonlightVideoStream&) = delete;
    MoonlightVideoStream& operator=(const MoonlightVideoStream&) = delete;

    // Optional SS_ENC_VIDEO decryption (cold path, before streaming starts).
    bool armEncryption(const std::array<std::uint8_t, crypto::kAesKey128>& key,
                       std::uint32_t rikeyId);
    void setFrameReadyCallback(void* ctx, void (*cb)(void*) noexcept) noexcept {
        frameReadyCtx_ = ctx;
        frameReadyCb_ = cb;
    }

    // Hot path (MediaReceive thread): zero locks, zero steady-state allocations.
    // Processes one UDP video datagram and populates `feedback` when a frame
    // completes or an unrecoverable gap requests IDR/RFI.
    void onDatagram(const std::uint8_t* datagram, std::size_t len, std::uint64_t nowUs,
                    VideoFeedbackAction& feedback) noexcept;

    // Reclaims returned frame slots from DecoderLink.
    void reclaimDecoderSlots() noexcept;

    void reset() noexcept;

    std::uint64_t framesCompleted() const noexcept { return framesCompleted_; }
    std::uint64_t framesRecoveredFec() const noexcept { return framesRecoveredFec_; }
    std::uint64_t framesDropped() const noexcept { return framesDropped_; }

  private:
    struct BlockState {
        std::uint16_t dataShards = 0U;
        std::uint8_t fecPct = 0U;
        std::uint16_t shardBytes = 0U;
        std::uint16_t receivedData = 0U;
        std::uint16_t receivedParity = 0U;
        std::uint16_t highestSeq = 0U;
        std::array<bool, kVideoMaxShardsPerBlock> present{};
        std::array<std::uint16_t, kVideoMaxShardsPerBlock> lengths{};
        bool completed = false;
        bool recoveredViaFec = false;
    };

    void beginFrame(std::uint32_t frameIndex, std::uint8_t blockCount,
                    std::uint64_t nowUs) noexcept;
    bool ensureParityMatrix(std::size_t dataShards, std::size_t minParityRows) noexcept;
    bool tryCompleteBlock(std::uint8_t blockIdx) noexcept;
    bool reconstructBlock(std::uint8_t blockIdx) noexcept;
    void finishFrame(std::uint64_t nowUs, VideoFeedbackAction& feedback) noexcept;
    void abortIncompleteFrame(std::uint64_t nowUs, VideoFeedbackAction& feedback) noexcept;
    std::uint8_t* shardStorage(std::uint8_t blockIdx, std::uint16_t shardIdx) noexcept;
    std::uint8_t claimFreeSlot() noexcept;

    screen::DecoderLink& decoderLink_;
    screen::ViewerCounters& counters_;
    std::size_t maxFrameBytes_ = 0U;
    std::unique_ptr<crypto::VideoAesGcmOpener> videoOpener_;

    // Pre-allocated slab storage for decoded frame payloads handed to DecoderLink.
    std::array<std::vector<std::uint8_t>, kVideoSlabSlots> frameSlabs_;
    std::array<bool, kVideoSlabSlots> slotInUse_{};

    // Pre-allocated block shard scratch for the single in-flight frame (zero allocs on RX).
    std::vector<std::uint8_t> blockBuffer_;
    std::array<BlockState, kVideoMaxFecBlocks> blocks_{};
    std::array<std::uint8_t, kVideoMaxShardsPerBlock> parityIndices_{};
    std::array<std::uint8_t, kVideoMaxShardsPerBlock> missingIndices_{};
    std::vector<std::uint8_t> inverseMatrix_;
    // Pre-allocated cached systematic Vandermonde parity matrix + scratch (zero allocs on RX).
    std::vector<std::uint8_t> parityMatrix_;
    std::vector<std::uint8_t> vandScratch_;
    std::size_t cachedDataShards_ = 0U;
    std::size_t cachedParityRows_ = 0U;

    bool hasActiveFrame_ = false;
    std::uint32_t activeFrameIndex_ = 0U;
    std::uint8_t activeBlockCount_ = 1U;
    std::uint64_t activeFrameStartUs_ = 0ULL;
    std::uint32_t lastCompletedFrame_ = 0U;
    std::uint32_t decoderLife_ = 0U;
    std::uint64_t rfiPendingSinceUs_ = 0ULL;
    bool awaitingKeyframe_ = true;

    void* frameReadyCtx_ = nullptr;
    void (*frameReadyCb_)(void*) noexcept = nullptr;

    std::uint64_t framesCompleted_ = 0ULL;
    std::uint64_t framesRecoveredFec_ = 0ULL;
    std::uint64_t framesDropped_ = 0ULL;
};

} // namespace dish::moonlight
