// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightVideoStream.h"

#include "core/Bits.h"
#include "core/screen/Gf256.h"

#include <algorithm>
#include <cstring>

namespace dish::moonlight {

namespace {

constexpr std::size_t kEncVideoHeaderBytes = 20U; // packetIndex(4 LE) + tag(16)
constexpr std::size_t kMaxRecoverMissing = 64U;

std::uint8_t gfAlphaPow(std::size_t exp) noexcept {
    std::uint8_t val = 1U;
    const std::size_t reduced = exp % 255U;
    for (std::size_t i = 0U; i < reduced; ++i) { val = screen::gfMul(val, 2U); }
    return val;
}

bool invertSquareGf256(std::uint8_t* mat, std::size_t n) noexcept {
    // Gauss-Jordan over GF(2^8) on an n x (2n) row-major augmented matrix; zero allocs.
    std::array<std::uint8_t, kVideoMaxShardsPerBlock * 2U> tmpRow{};
    if (n == 0U || n > kVideoMaxShardsPerBlock) { return false; }
    const std::size_t stride = n * 2U;
    for (std::size_t col = 0U; col < n; ++col) {
        std::size_t pivot = col;
        while (pivot < n && mat[(pivot * stride) + col] == 0U) { ++pivot; }
        if (pivot == n) { return false; }
        if (pivot != col) {
            std::memcpy(tmpRow.data(), mat + (col * stride), stride);
            std::memcpy(mat + (col * stride), mat + (pivot * stride), stride);
            std::memcpy(mat + (pivot * stride), tmpRow.data(), stride);
        }
        const std::uint8_t invPivot = screen::gfInv(mat[(col * stride) + col]);
        for (std::size_t j = 0U; j < stride; ++j) {
            mat[(col * stride) + j] = screen::gfMul(mat[(col * stride) + j], invPivot);
        }
        for (std::size_t row = 0U; row < n; ++row) {
            if (row == col) { continue; }
            const std::uint8_t factor = mat[(row * stride) + col];
            if (factor == 0U) { continue; }
            screen::gfAddScaled(mat + (row * stride), mat + (col * stride), stride, factor);
        }
    }
    return true;
}

} // namespace

bool buildVandermondeParityInto(std::size_t dataShards, std::size_t parityShards,
                                std::uint8_t* scratch, std::size_t scratchCap,
                                std::uint8_t* parityOut, std::size_t parityCap) noexcept {
    const std::size_t k = dataShards;
    const std::size_t m = parityShards;
    if (k == 0U || m == 0U || (k + m) > kVideoMaxShardsPerBlock) { return false; }
    const std::size_t stride = k * 2U;
    if (scratch == nullptr || scratchCap < (k * stride) || parityOut == nullptr ||
        parityCap < (m * k)) {
        return false;
    }

    // Build augmented top k x k Luigi Rizzo Vandermonde block [V_top | I_k] over GF(2^8)
    // (primitive polynomial 0x11D, generator alpha = 2), matching Sunshine & MoonlightAudioStream:
    //   V[0] = [1, 0, ..., 0]
    //   V[r][c] = alpha^((r - 1) * c) for r = 1 .. k + m - 1, c = 0 .. k - 1
    //   G = V * V_top^{-1}; parity rows = G[k .. k + m - 1][0 .. k - 1].
    std::memset(scratch, 0, k * stride);
    scratch[0U] = 1U;
    scratch[k] = 1U;
    for (std::size_t r = 1U; r < k; ++r) {
        for (std::size_t c = 0U; c < k; ++c) {
            scratch[(r * stride) + c] = gfAlphaPow((r - 1U) * c);
        }
        scratch[(r * stride) + k + r] = 1U;
    }
    if (!invertSquareGf256(scratch, k)) { return false; }

    // Multiply bottom m Vandermonde rows (r = k .. k + m - 1) by V_top^{-1}.
    for (std::size_t p = 0U; p < m; ++p) {
        const std::size_t rowIdx = k + p;
        std::uint8_t* outRow = parityOut + (p * k);
        std::memset(outRow, 0, k);
        for (std::size_t t = 0U; t < k; ++t) {
            const std::uint8_t v = gfAlphaPow((rowIdx - 1U) * t);
            if (v != 0U) { screen::gfAddScaled(outRow, scratch + (t * stride) + k, k, v); }
        }
    }
    return true;
}

bool computeVideoVandermondeParity(std::size_t dataShards, std::size_t parityShards,
                                   std::uint8_t* parityOut, std::size_t parityCap) {
    if (dataShards == 0U || parityShards == 0U ||
        (dataShards + parityShards) > kVideoMaxShardsPerBlock) {
        return false;
    }
    std::vector<std::uint8_t> scratch(dataShards * dataShards * 2U, 0U);
    return buildVandermondeParityInto(dataShards, parityShards, scratch.data(), scratch.size(),
                                      parityOut, parityCap);
}

bool encodeVideoRsParity(const std::uint8_t* const* dataShardsPtr, const std::size_t* dataLens,
                         std::size_t dataShards, std::size_t parityShards, std::size_t shardBytes,
                         std::uint8_t* const* parityOut) {
    if (dataShardsPtr == nullptr || dataLens == nullptr || parityOut == nullptr ||
        shardBytes == 0U || shardBytes > kVideoMaxShardBytes || dataShards == 0U ||
        parityShards == 0U || (dataShards + parityShards) > kVideoMaxShardsPerBlock) {
        return false;
    }
    std::vector<std::uint8_t> parityMat(parityShards * dataShards, 0U);
    if (!computeVideoVandermondeParity(dataShards, parityShards, parityMat.data(),
                                       parityMat.size())) {
        return false;
    }
    std::array<std::uint8_t, kVideoMaxShardBytes> padded{};
    for (std::size_t p = 0U; p < parityShards; ++p) {
        if (parityOut[p] == nullptr) { return false; }
        std::memset(parityOut[p], 0, shardBytes);
    }
    for (std::size_t d = 0U; d < dataShards; ++d) {
        const std::size_t copyLen = std::min(dataLens[d], shardBytes);
        const std::uint8_t* src = dataShardsPtr[d];
        if (src == nullptr || copyLen == 0U) { continue; }
        if (copyLen < shardBytes) {
            std::memcpy(padded.data(), src, copyLen);
            std::memset(padded.data() + copyLen, 0, shardBytes - copyLen);
            src = padded.data();
        }
        for (std::size_t p = 0U; p < parityShards; ++p) {
            const std::uint8_t coeff = parityMat[(p * dataShards) + d];
            if (coeff != 0U) { screen::gfAddScaled(parityOut[p], src, shardBytes, coeff); }
        }
    }
    return true;
}

bool parseVideoDatagram(const std::uint8_t* datagram, std::size_t len,
                        ParsedVideoPacket& out) noexcept {
    if (datagram == nullptr || len < kNvVideoMinDatagramBytes) { return false; }
    // Verify RTP version 2.
    if (((static_cast<unsigned int>(datagram[0]) >> 6U) & 0x03U) != 2U) { return false; }

    out.rtpSeq = bits::loadBe16(datagram + 2U);
    out.rtpTimestamp = bits::loadBe32(datagram + 4U);

    const std::uint8_t* nv = datagram + kRtpHeaderBytes + kNvVideoReservedBytes;
    out.streamPacketIndex = bits::loadLe32(nv + 0U);
    out.frameIndex = bits::loadLe32(nv + 4U);
    out.flags = nv[8U];
    out.multiFecFlags = nv[10U];
    const auto multiBlocks = static_cast<unsigned int>(nv[11U]);
    out.blockIndex = static_cast<std::uint8_t>((multiBlocks >> 4U) & 0x03U);
    out.blockCount = static_cast<std::uint8_t>(((multiBlocks >> 6U) & 0x03U) + 1U);

    const std::uint32_t fecInfo = bits::loadLe32(nv + 12U);
    out.fecPercentage = static_cast<std::uint8_t>((fecInfo >> 4U) & 0xFFU);
    out.shardIndex = static_cast<std::uint16_t>((fecInfo >> 12U) & 0x3FFU);
    out.dataShards = static_cast<std::uint16_t>((fecInfo >> 22U) & 0x3FFU);

    out.payload = datagram + kNvVideoMinDatagramBytes;
    out.payloadLen = len - kNvVideoMinDatagramBytes;
    return out.blockIndex < kVideoMaxFecBlocks && out.blockCount <= kVideoMaxFecBlocks &&
           out.blockIndex < out.blockCount;
}

std::size_t encodeVideoDatagram(const ParsedVideoPacket& pkt, std::uint8_t* out,
                                std::size_t capacity) noexcept {
    const std::size_t total = kNvVideoMinDatagramBytes + pkt.payloadLen;
    if (out == nullptr || capacity < total) { return 0U; }
    std::memset(out, 0, kNvVideoMinDatagramBytes);
    out[0U] = 0x80U; // RTP v2
    out[1U] = 96U;   // Dynamic video payload type
    bits::storeBe16(out + 2U, pkt.rtpSeq);
    bits::storeBe32(out + 4U, pkt.rtpTimestamp);

    std::uint8_t* nv = out + kRtpHeaderBytes + kNvVideoReservedBytes;
    bits::storeLe32(nv + 0U, pkt.streamPacketIndex);
    bits::storeLe32(nv + 4U, pkt.frameIndex);
    nv[8U] = pkt.flags;
    nv[10U] = pkt.multiFecFlags;
    const unsigned int blkIdx = static_cast<unsigned int>(pkt.blockIndex) & 0x03U;
    const unsigned int blkCnt =
        (pkt.blockCount > 0U ? static_cast<unsigned int>(pkt.blockCount - 1U) : 0U) & 0x03U;
    nv[11U] = static_cast<std::uint8_t>((blkIdx << 4U) | (blkCnt << 6U));
    const std::uint32_t fecInfo = (static_cast<std::uint32_t>(pkt.fecPercentage) << 4U) |
                                  ((static_cast<std::uint32_t>(pkt.shardIndex) & 0x3FFU) << 12U) |
                                  ((static_cast<std::uint32_t>(pkt.dataShards) & 0x3FFU) << 22U);
    bits::storeLe32(nv + 12U, fecInfo);
    if (pkt.payloadLen > 0U && pkt.payload != nullptr) {
        std::memcpy(out + kNvVideoMinDatagramBytes, pkt.payload, pkt.payloadLen);
    }
    return total;
}

MoonlightVideoStream::MoonlightVideoStream(screen::DecoderLink& decoderLink,
                                           screen::ViewerCounters& counters,
                                           std::size_t maxFrameBytes)
    : decoderLink_(decoderLink), counters_(counters),
      maxFrameBytes_(std::max<std::size_t>(maxFrameBytes, std::size_t{64U} * std::size_t{1024U})),
      blockBuffer_(kVideoMaxFecBlocks * kVideoMaxShardsPerBlock * kVideoMaxShardBytes, 0U),
      inverseMatrix_(kMaxRecoverMissing * (kMaxRecoverMissing * 2U), 0U),
      parityMatrix_(kVideoMaxShardsPerBlock * kVideoMaxShardsPerBlock, 0U),
      vandScratch_(kVideoMaxShardsPerBlock * kVideoMaxShardsPerBlock * 2U, 0U) {
    for (auto& slab : frameSlabs_) { slab.resize(maxFrameBytes_, 0U); }
}

bool MoonlightVideoStream::armEncryption(const std::array<std::uint8_t, crypto::kAesKey128>& key,
                                         std::uint32_t rikeyId) {
    videoOpener_ = std::make_unique<crypto::VideoAesGcmOpener>(key, rikeyId);
    if (!videoOpener_->ok()) {
        videoOpener_.reset();
        return false;
    }
    return true;
}

void MoonlightVideoStream::reset() noexcept {
    hasActiveFrame_ = false;
    activeFrameIndex_ = 0U;
    activeBlockCount_ = 1U;
    lastCompletedFrame_ = 0U;
    rfiPendingSinceUs_ = 0ULL;
    awaitingKeyframe_ = true;
    slotInUse_.fill(false);
    for (auto& b : blocks_) { b = BlockState{}; }
}

void MoonlightVideoStream::reclaimDecoderSlots() noexcept {
    while (const std::uint8_t* cell = decoderLink_.givenBack.front()) {
        const std::uint8_t slot = *cell;
        decoderLink_.givenBack.release();
        if (slot < kVideoSlabSlots) { slotInUse_[slot] = false; }
    }
    decoderLife_ = decoderLink_.life.load(std::memory_order_acquire);
}

std::uint8_t* MoonlightVideoStream::shardStorage(std::uint8_t blockIdx,
                                                 std::uint16_t shardIdx) noexcept {
    const std::size_t idx =
        (static_cast<std::size_t>(blockIdx) * kVideoMaxShardsPerBlock) + shardIdx;
    return blockBuffer_.data() + (idx * kVideoMaxShardBytes);
}

std::uint8_t MoonlightVideoStream::claimFreeSlot() noexcept {
    reclaimDecoderSlots();
    for (std::uint8_t i = 0U; i < kVideoSlabSlots; ++i) {
        if (!slotInUse_[i]) {
            slotInUse_[i] = true;
            return i;
        }
    }
    return static_cast<std::uint8_t>(kVideoSlabSlots);
}

void MoonlightVideoStream::beginFrame(std::uint32_t frameIndex, std::uint8_t blockCount,
                                      std::uint64_t nowUs) noexcept {
    hasActiveFrame_ = true;
    activeFrameIndex_ = frameIndex;
    activeBlockCount_ = std::clamp<std::uint8_t>(blockCount, 1U, kVideoMaxFecBlocks);
    activeFrameStartUs_ = nowUs;
    for (std::uint8_t b = 0U; b < activeBlockCount_; ++b) { blocks_[b] = BlockState{}; }
}

void MoonlightVideoStream::abortIncompleteFrame(std::uint64_t nowUs,
                                                VideoFeedbackAction& feedback) noexcept {
    if (!hasActiveFrame_) { return; }
    ++framesDropped_;
    counters_.framesLost.fetch_add(1ULL, std::memory_order_relaxed);
    if (lastCompletedFrame_ > 0U && activeFrameIndex_ > lastCompletedFrame_) {
        // Request Reference Frame Invalidation (RFI) and keep accepting valid
        // RFI-recovered P-frames (`awaitingKeyframe_` stays false). If no frame
        // recovers within `kRfiFallbackTimeoutUs`, escalate to an IDR request.
        if (rfiPendingSinceUs_ == 0ULL) { rfiPendingSinceUs_ = nowUs; }
        if (nowUs >= rfiPendingSinceUs_ && (nowUs - rfiPendingSinceUs_) >= kRfiFallbackTimeoutUs) {
            feedback.requestIdr = true;
            awaitingKeyframe_ = true;
            rfiPendingSinceUs_ = 0ULL;
        } else {
            feedback.invalidateRefFrames = true;
            feedback.rfiFirstFrame = lastCompletedFrame_ + 1ULL;
            feedback.rfiLastFrame = activeFrameIndex_;
        }
    } else {
        feedback.requestIdr = true;
        awaitingKeyframe_ = true;
        rfiPendingSinceUs_ = 0ULL;
    }
    hasActiveFrame_ = false;
}

bool MoonlightVideoStream::ensureParityMatrix(std::size_t dataShards,
                                              std::size_t minParityRows) noexcept {
    if (dataShards == 0U || minParityRows == 0U ||
        (dataShards + minParityRows) > kVideoMaxShardsPerBlock) {
        return false;
    }
    if (cachedDataShards_ == dataShards && cachedParityRows_ >= minParityRows) { return true; }
    const std::size_t targetParity =
        std::min(kVideoMaxShardsPerBlock - dataShards, std::max(minParityRows, std::size_t{32U}));
    if (!buildVandermondeParityInto(dataShards, targetParity, vandScratch_.data(),
                                    vandScratch_.size(), parityMatrix_.data(),
                                    parityMatrix_.size())) {
        cachedDataShards_ = 0U;
        cachedParityRows_ = 0U;
        return false;
    }
    cachedDataShards_ = dataShards;
    cachedParityRows_ = targetParity;
    return true;
}

bool MoonlightVideoStream::reconstructBlock(std::uint8_t blockIdx) noexcept {
    BlockState& blk = blocks_[blockIdx];
    const std::uint16_t k = blk.dataShards;
    if (k == 0U || k >= kVideoMaxShardsPerBlock || blk.shardBytes == 0U) { return false; }

    std::size_t missingCount = 0U;
    for (std::uint16_t d = 0U; d < k; ++d) {
        if (!blk.present[d]) {
            if (missingCount >= kMaxRecoverMissing) { return false; }
            missingIndices_[missingCount++] = static_cast<std::uint8_t>(d);
        }
    }
    if (missingCount == 0U) { return true; }

    std::size_t parityCount = 0U;
    std::size_t maxParityRow = 0U;
    for (std::uint16_t s = k; s < kVideoMaxShardsPerBlock && parityCount < missingCount; ++s) {
        if (blk.present[s]) {
            const auto pRow = static_cast<std::uint8_t>(s - k);
            parityIndices_[parityCount++] = pRow;
            maxParityRow = std::max<std::size_t>(maxParityRow, pRow);
        }
    }
    if (parityCount < missingCount) { return false; }
    if (!ensureParityMatrix(k, maxParityRow + 1U)) { return false; }

    // Lazily zero short shard tails only when packet loss forces RS recovery.
    const std::size_t shardLen = blk.shardBytes;
    for (std::uint16_t d = 0U; d < k; ++d) {
        if (blk.present[d] && blk.lengths[d] < shardLen) {
            std::memset(shardStorage(blockIdx, d) + blk.lengths[d], 0, shardLen - blk.lengths[d]);
        }
    }
    for (std::size_t r = 0U; r < missingCount; ++r) {
        const auto sIdx = static_cast<std::uint16_t>(k + parityIndices_[r]);
        if (blk.lengths[sIdx] < shardLen) {
            std::memset(shardStorage(blockIdx, sIdx) + blk.lengths[sIdx], 0,
                        shardLen - blk.lengths[sIdx]);
        }
    }

    // Subtract known data shards from the selected parity shards into temporary
    // accumulators stored directly in the missing data shard buffers.
    const std::size_t m = missingCount;
    const std::size_t stride = m * 2U;
    std::memset(inverseMatrix_.data(), 0, m * stride);

    for (std::size_t r = 0U; r < m; ++r) {
        const std::uint8_t pRow = parityIndices_[r];
        const std::uint8_t* pRowCoeffs =
            parityMatrix_.data() + (static_cast<std::size_t>(pRow) * k);
        std::uint8_t* dst = shardStorage(blockIdx, missingIndices_[r]);
        std::memcpy(dst, shardStorage(blockIdx, static_cast<std::uint16_t>(k + pRow)), shardLen);
        for (std::uint16_t d = 0U; d < k; ++d) {
            if (!blk.present[d]) { continue; }
            const std::uint8_t coeff = pRowCoeffs[d];
            if (coeff != 0U) {
                screen::gfAddScaled(dst, shardStorage(blockIdx, d), shardLen, coeff);
            }
        }
        for (std::size_t c = 0U; c < m; ++c) {
            inverseMatrix_[(r * stride) + c] = pRowCoeffs[missingIndices_[c]];
        }
        inverseMatrix_[(r * stride) + m + r] = 1U;
    }

    if (!invertSquareGf256(inverseMatrix_.data(), m)) { return false; }

    // Apply inverse submatrix to recover missing data shards.
    if (m == 1U) {
        const std::uint8_t inv = inverseMatrix_[1U];
        std::uint8_t* dst = shardStorage(blockIdx, missingIndices_[0U]);
        if (inv != 1U) {
            for (std::size_t i = 0U; i < shardLen; ++i) { dst[i] = screen::gfMul(dst[i], inv); }
        }
        blk.present[missingIndices_[0U]] = true;
        blk.lengths[missingIndices_[0U]] = blk.shardBytes;
        blk.recoveredViaFec = true;
        return true;
    }

    // For m >= 2, solve into the already-consumed parity shard buffers, then copy back.
    for (std::size_t r = 0U; r < m; ++r) {
        std::uint8_t* tmpOut =
            shardStorage(blockIdx, static_cast<std::uint16_t>(k + parityIndices_[r]));
        std::memset(tmpOut, 0, shardLen);
        for (std::size_t c = 0U; c < m; ++c) {
            const std::uint8_t coeff = inverseMatrix_[(r * stride) + m + c];
            if (coeff != 0U) {
                screen::gfAddScaled(tmpOut, shardStorage(blockIdx, missingIndices_[c]), shardLen,
                                    coeff);
            }
        }
    }
    for (std::size_t r = 0U; r < m; ++r) {
        std::memcpy(shardStorage(blockIdx, missingIndices_[r]),
                    shardStorage(blockIdx, static_cast<std::uint16_t>(k + parityIndices_[r])),
                    shardLen);
        blk.present[missingIndices_[r]] = true;
        blk.lengths[missingIndices_[r]] = blk.shardBytes;
    }
    blk.recoveredViaFec = true;
    return true;
}

bool MoonlightVideoStream::tryCompleteBlock(std::uint8_t blockIdx) noexcept {
    BlockState& blk = blocks_[blockIdx];
    if (blk.completed) { return true; }
    if (blk.dataShards == 0U) { return false; }
    if (blk.receivedData == blk.dataShards) {
        blk.completed = true;
        return true;
    }
    if (static_cast<std::uint32_t>(blk.receivedData) + blk.receivedParity >= blk.dataShards) {
        if (reconstructBlock(blockIdx)) {
            blk.completed = true;
            return true;
        }
    }
    return false;
}

void MoonlightVideoStream::finishFrame(std::uint64_t nowUs,
                                       VideoFeedbackAction& feedback) noexcept {
    const std::uint8_t slot = claimFreeSlot();
    if (slot >= kVideoSlabSlots) {
        ++framesDropped_;
        hasActiveFrame_ = false;
        return;
    }

    std::uint8_t* dst = frameSlabs_[slot].data();
    std::size_t writePos = 0U;
    bool isKeyframe = false;
    bool anyFecRecovered = false;
    std::uint16_t totalData = 0U;
    std::uint16_t receivedData = 0U;
    std::uint16_t receivedParity = 0U;
    std::uint16_t highestSeq = 0U;
    std::uint8_t fecPct = 0U;

    for (std::uint8_t b = 0U; b < activeBlockCount_; ++b) {
        const BlockState& blk = blocks_[b];
        anyFecRecovered = anyFecRecovered || blk.recoveredViaFec;
        totalData = static_cast<std::uint16_t>(totalData + blk.dataShards);
        receivedData = static_cast<std::uint16_t>(receivedData + blk.receivedData);
        receivedParity = static_cast<std::uint16_t>(receivedParity + blk.receivedParity);
        highestSeq = std::max(highestSeq, blk.highestSeq);
        fecPct = std::max(fecPct, blk.fecPct);

        for (std::uint16_t d = 0U; d < blk.dataShards; ++d) {
            const std::uint8_t* src = shardStorage(b, d);
            std::size_t chunkLen = blk.lengths[d];
            // Data shards store [NV_VIDEO_PACKET (16 B) | payload] so RS FEC
            // matches GameStream / Sunshine / Apollo / Wolf; strip the 16-byte
            // header now that FEC reconstruction has completed.
            if (chunkLen < kNvVideoPacketBytes) {
                slotInUse_[slot] = false;
                ++framesDropped_;
                hasActiveFrame_ = false;
                return;
            }
            src += kNvVideoPacketBytes;
            chunkLen -= kNvVideoPacketBytes;
            if (b == 0U && d == 0U && chunkLen >= kNvVideoFrameHeaderBytes) {
                // 8-byte short frame header on shard 0 of block 0:
                // byte 0 = headerType (0x01), bytes 1-2 = processing latency (0.1 ms),
                // byte 3 = frameType (1=P, 2=IDR, 4=intra-refresh, 5=RFI P-frame).
                if (src[0U] == 0x01U) {
                    const std::uint16_t enc100us = bits::loadLe16(src + 1U);
                    if (enc100us > 0U) {
                        counters_.encodeUs.store(static_cast<std::uint32_t>(enc100us) * 100U,
                                                 std::memory_order_relaxed);
                    }
                    isKeyframe = (src[3U] == 2U);
                } else {
                    isKeyframe = (src[3U] == 2U || src[1U] == 2U);
                }
                src += kNvVideoFrameHeaderBytes;
                chunkLen -= kNvVideoFrameHeaderBytes;
            }
            if (writePos + chunkLen > maxFrameBytes_) {
                slotInUse_[slot] = false;
                ++framesDropped_;
                hasActiveFrame_ = false;
                return;
            }
            std::memcpy(dst + writePos, src, chunkLen);
            writePos += chunkLen;
        }
    }

    if (awaitingKeyframe_ && !isKeyframe) {
        slotInUse_[slot] = false;
        feedback.requestIdr = true;
        hasActiveFrame_ = false;
        return;
    }
    awaitingKeyframe_ = false;
    rfiPendingSinceUs_ = 0ULL;

    screen::ReadyFrame ready{};
    ready.slot = slot;
    ready.life = decoderLife_;
    ready.frame = activeFrameIndex_;
    ready.keyframe = isKeyframe;
    ready.hdr10 = counters_.hdr10Active.load(std::memory_order_acquire);
    ready.bytes = dst;
    ready.len = static_cast<std::uint32_t>(writePos);
    if (!decoderLink_.ready.tryPush(ready)) {
        slotInUse_[slot] = false;
        ++framesDropped_;
    } else {
        ++framesCompleted_;
        if (anyFecRecovered) {
            ++framesRecoveredFec_;
            counters_.framesRepaired.fetch_add(1ULL, std::memory_order_relaxed);
        }
        counters_.heardUs.store(nowUs, std::memory_order_relaxed);
        lastCompletedFrame_ = activeFrameIndex_;
        if (frameReadyCb_ != nullptr) { frameReadyCb_(frameReadyCtx_); }
    }

    feedback.sendFecStatus = true;
    feedback.fecStatus.frameIndex = activeFrameIndex_;
    feedback.fecStatus.highestReceivedSeq = highestSeq;
    feedback.fecStatus.nextContiguousSeq = static_cast<std::uint16_t>(highestSeq + 1U);
    feedback.fecStatus.missingPacketsBeforeHighest =
        totalData > receivedData ? static_cast<std::uint16_t>(totalData - receivedData) : 0U;
    feedback.fecStatus.totalDataPackets = totalData;
    feedback.fecStatus.totalParityPackets =
        static_cast<std::uint16_t>(((static_cast<std::uint32_t>(totalData) * fecPct) + 99U) / 100U);
    feedback.fecStatus.receivedDataPackets = receivedData;
    feedback.fecStatus.receivedParityPackets = receivedParity;
    feedback.fecStatus.fecPercentage = fecPct;
    feedback.fecStatus.multiFecBlockIndex =
        activeBlockCount_ > 0U ? static_cast<std::uint8_t>(activeBlockCount_ - 1U) : 0U;
    feedback.fecStatus.multiFecBlockCount = activeBlockCount_;

    hasActiveFrame_ = false;
}

void MoonlightVideoStream::onDatagram(const std::uint8_t* datagram, std::size_t len,
                                      std::uint64_t nowUs, VideoFeedbackAction& feedback) noexcept {
    feedback = VideoFeedbackAction{};
    reclaimDecoderSlots();
    if (datagram == nullptr || len < kNvVideoMinDatagramBytes) { return; }

    const std::uint8_t* plain = datagram;
    std::size_t plainLen = len;
    if (videoOpener_ != nullptr) {
        if (len < kEncVideoHeaderBytes + kNvVideoMinDatagramBytes) { return; }
        const std::uint32_t pktIdx = bits::loadLe32(datagram);
        const std::uint8_t* tag = datagram + 4U;
        const std::uint8_t* ct = datagram + kEncVideoHeaderBytes;
        plain = videoOpener_->open(pktIdx, tag, ct, len - kEncVideoHeaderBytes, &plainLen);
        if (plain == nullptr) { return; }
    }

    ParsedVideoPacket pkt{};
    if (!parseVideoDatagram(plain, plainLen, pkt)) { return; }

    // Ignore packets belonging to frames already completed.
    if (lastCompletedFrame_ != 0U && pkt.frameIndex <= lastCompletedFrame_) { return; }

    if (!hasActiveFrame_) {
        beginFrame(pkt.frameIndex, pkt.blockCount, nowUs);
    } else if (pkt.frameIndex > activeFrameIndex_) {
        abortIncompleteFrame(nowUs, feedback);
        beginFrame(pkt.frameIndex, pkt.blockCount, nowUs);
    } else if (pkt.frameIndex < activeFrameIndex_) {
        return;
    }

    BlockState& blk = blocks_[pkt.blockIndex];
    const std::uint16_t effectiveDataShards = pkt.dataShards > 0U ? pkt.dataShards : 1U;
    if (blk.dataShards == 0U) {
        blk.dataShards = effectiveDataShards;
        blk.fecPct = pkt.fecPercentage;
    }
    if (pkt.shardIndex >= kVideoMaxShardsPerBlock) { return; }
    if (blk.present[pkt.shardIndex]) { return; }

    // Data shards retain their 16-byte NV_VIDEO_PACKET header in the FEC buffer
    // (stripped in finishFrame); parity shards store their raw parity payload
    // which already spans [NV_VIDEO_PACKET | data payload].
    const bool isDataShard = pkt.shardIndex < blk.dataShards;
    const std::uint8_t* const shardSrc =
        isDataShard ? (plain + kRtpHeaderBytes + kNvVideoReservedBytes) : pkt.payload;
    const std::size_t shardLen =
        isDataShard ? (kNvVideoPacketBytes + pkt.payloadLen) : pkt.payloadLen;
    if (shardLen > kVideoMaxShardBytes) { return; }

    std::uint8_t* slotBuf = shardStorage(pkt.blockIndex, pkt.shardIndex);
    std::memcpy(slotBuf, shardSrc, shardLen);
    blk.present[pkt.shardIndex] = true;
    blk.lengths[pkt.shardIndex] = static_cast<std::uint16_t>(shardLen);
    blk.shardBytes = std::max(blk.shardBytes, static_cast<std::uint16_t>(shardLen));
    blk.highestSeq = std::max(blk.highestSeq, pkt.rtpSeq);

    if (isDataShard) {
        ++blk.receivedData;
    } else {
        ++blk.receivedParity;
    }

    if (!tryCompleteBlock(pkt.blockIndex)) { return; }

    for (std::uint8_t b = 0U; b < activeBlockCount_; ++b) {
        if (!blocks_[b].completed) { return; }
    }
    finishFrame(nowUs, feedback);
}

} // namespace dish::moonlight
