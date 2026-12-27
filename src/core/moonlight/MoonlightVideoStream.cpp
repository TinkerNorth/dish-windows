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

// Cauchy element 1 / (x_i ^ y_j) matching standard GF(2^8) systematic RS layout.
std::uint8_t cauchyCoeff(std::uint8_t parityRow, std::uint8_t dataCol,
                         std::uint16_t dataShards) noexcept {
    const auto x = static_cast<unsigned int>(dataShards) + static_cast<unsigned int>(parityRow);
    return screen::gfInv(static_cast<std::uint8_t>(x ^ static_cast<unsigned int>(dataCol)));
}

bool invertSquareGf256(std::uint8_t* mat, std::size_t n) noexcept {
    // Augment in-place using Gauss-Jordan over GF(2^8) for small missing counts
    // (typically 1..16 lost shards per block), zero heap allocations.
    if (n == 0U || n > kVideoMaxShardsPerBlock) { return false; }
    std::array<std::uint8_t, kVideoMaxShardsPerBlock> tmpRow{};
    // Stored as n x (2n) row-major in `mat`.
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
      inverseMatrix_(std::size_t{64U} * std::size_t{128U}, 0U) {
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
    awaitingKeyframe_ = true;
    slotInUse_.fill(false);
    for (auto& b : blocks_) { b = BlockState{}; }
}

void MoonlightVideoStream::reclaimDecoderSlots() noexcept {
    std::uint8_t slot = 0U;
    while (decoderLink_.givenBack.tryPop(slot)) {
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

void MoonlightVideoStream::abortIncompleteFrame(VideoFeedbackAction& feedback) noexcept {
    if (!hasActiveFrame_) { return; }
    ++framesDropped_;
    counters_.framesLost.fetch_add(1ULL, std::memory_order_relaxed);
    feedback.requestIdr = true;
    if (lastCompletedFrame_ > 0U && activeFrameIndex_ > lastCompletedFrame_) {
        feedback.invalidateRefFrames = true;
        feedback.rfiFirstFrame = lastCompletedFrame_ + 1ULL;
        feedback.rfiLastFrame = activeFrameIndex_;
    }
    awaitingKeyframe_ = true;
    hasActiveFrame_ = false;
}

bool MoonlightVideoStream::reconstructBlock(std::uint8_t blockIdx) noexcept {
    BlockState& blk = blocks_[blockIdx];
    const std::uint16_t k = blk.dataShards;
    if (k == 0U || k >= kVideoMaxShardsPerBlock || blk.shardBytes == 0U) { return false; }

    std::size_t missingCount = 0U;
    for (std::uint16_t d = 0U; d < k; ++d) {
        if (!blk.present[d]) {
            if (missingCount >= 64U) { return false; }
            missingIndices_[missingCount++] = static_cast<std::uint8_t>(d);
        }
    }
    if (missingCount == 0U) { return true; }

    std::size_t parityCount = 0U;
    for (std::uint16_t s = k; s < kVideoMaxShardsPerBlock && parityCount < missingCount; ++s) {
        if (blk.present[s]) { parityIndices_[parityCount++] = static_cast<std::uint8_t>(s - k); }
    }
    if (parityCount < missingCount) { return false; }

    // Subtract known data shards from the selected parity shards into temporary
    // accumulators stored directly in the missing data shard buffers!
    const std::size_t shardLen = blk.shardBytes;
    const std::size_t m = missingCount;
    const std::size_t stride = m * 2U;
    std::memset(inverseMatrix_.data(), 0, m * stride);

    for (std::size_t r = 0U; r < m; ++r) {
        const std::uint8_t pRow = parityIndices_[r];
        std::uint8_t* dst = shardStorage(blockIdx, missingIndices_[r]);
        std::memcpy(dst, shardStorage(blockIdx, static_cast<std::uint16_t>(k + pRow)), shardLen);
        for (std::uint16_t d = 0U; d < k; ++d) {
            if (!blk.present[d]) { continue; }
            const std::uint8_t coeff = cauchyCoeff(pRow, static_cast<std::uint8_t>(d), k);
            screen::gfAddScaled(dst, shardStorage(blockIdx, d), shardLen, coeff);
        }
        for (std::size_t c = 0U; c < m; ++c) {
            inverseMatrix_[(r * stride) + c] = cauchyCoeff(pRow, missingIndices_[c], k);
        }
        inverseMatrix_[(r * stride) + m + r] = 1U;
    }

    if (!invertSquareGf256(inverseMatrix_.data(), m)) { return false; }

    // Apply inverse submatrix to recover missing data shards. We write into
    // parity scratch slots first (or an unused tail slot) if m > 1, then copy back.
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

    // For m >= 2, solve into temporary parity-slot scratch (using top of parity
    // space not occupied by active shards or swapping pairwise). Since m <= 64
    // and we already consumed the selected parity shards, use those exact parity
    // slots as temporary output buffers!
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
            if (b == 0U && d == 0U && chunkLen >= kNvVideoFrameHeaderBytes) {
                // 8-byte NV_VIDEO_FRAME_HEADER on shard 0 of block 0:
                // byte 1 = frameType (2 = IDR/keyframe, 1 = P-frame).
                isKeyframe = (src[1U] == 2U);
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

    screen::ReadyFrame ready{};
    ready.slot = slot;
    ready.life = decoderLife_;
    ready.frame = activeFrameIndex_;
    ready.keyframe = isKeyframe;
    ready.hdr10 = hdr10Active_;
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
        if (len <= kEncVideoHeaderBytes) { return; }
        const std::uint32_t pktIdx = bits::loadLe32(datagram);
        const std::uint8_t* tag = datagram + 4U;
        const std::uint8_t* ct = datagram + kEncVideoHeaderBytes;
        plain = videoOpener_->open(pktIdx, tag, ct, len - kEncVideoHeaderBytes, &plainLen);
        if (plain == nullptr) { return; }
    }

    ParsedVideoPacket pkt{};
    if (!parseVideoDatagram(plain, plainLen, pkt)) { return; }
    if (pkt.payloadLen > kVideoMaxShardBytes) { return; }

    // Ignore packets belonging to frames already completed.
    if (lastCompletedFrame_ != 0U && pkt.frameIndex <= lastCompletedFrame_) { return; }

    if (!hasActiveFrame_) {
        beginFrame(pkt.frameIndex, pkt.blockCount, nowUs);
    } else if (pkt.frameIndex > activeFrameIndex_) {
        abortIncompleteFrame(feedback);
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

    std::uint8_t* slotBuf = shardStorage(pkt.blockIndex, pkt.shardIndex);
    std::memset(slotBuf, 0, kVideoMaxShardBytes);
    std::memcpy(slotBuf, pkt.payload, pkt.payloadLen);
    blk.present[pkt.shardIndex] = true;
    blk.lengths[pkt.shardIndex] = static_cast<std::uint16_t>(pkt.payloadLen);
    blk.shardBytes = std::max(blk.shardBytes, static_cast<std::uint16_t>(pkt.payloadLen));
    blk.highestSeq = std::max(blk.highestSeq, pkt.rtpSeq);

    if (pkt.shardIndex < blk.dataShards) {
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
