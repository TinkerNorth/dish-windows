// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightAudioStream.h"

#include "core/Bits.h"
#include "core/screen/Gf256.h"

#include <algorithm>
#include <cstring>

namespace dish::moonlight {

namespace {

// Clean-room derivation of the systematic Vandermonde RS(6,4) parity matrix
// over GF(2^8) (primitive polynomial 0x11D, generator alpha = 2):
//   V[0] = [1, 0, 0, 0]
//   V[r][c] = alpha^((r - 1) * c)  for r = 1..5, c = 0..3
//   G = V * V_top^{-1}; parity rows = G[4..5][0..3].
// Yields Row 0 = {0x77, 0x40, 0x38, 0x0e}, Row 1 = {0xc7, 0xa7, 0x0d, 0x6c}.
using AudioParityMatrix =
    std::array<std::array<std::uint8_t, kAudioRsDataShards>, kAudioRsParityShards>;

std::uint8_t gfAlphaPow(std::size_t exp) noexcept {
    std::uint8_t val = 1U;
    const std::size_t reduced = exp % 255U;
    for (std::size_t i = 0U; i < reduced; ++i) { val = screen::gfMul(val, 2U); }
    return val;
}

AudioParityMatrix buildAudioVandermondeParity() noexcept {
    constexpr std::size_t k = kAudioRsDataShards;
    constexpr std::size_t n = kAudioRsTotalShards;

    std::array<std::array<std::uint8_t, k>, n> vand{};
    vand[0U][0U] = 1U;
    for (std::size_t r = 1U; r < n; ++r) {
        for (std::size_t c = 0U; c < k; ++c) { vand[r][c] = gfAlphaPow((r - 1U) * c); }
    }

    // Invert top k x k submatrix via Gauss-Jordan over GF(2^8).
    std::array<std::array<std::uint8_t, k * 2U>, k> aug{};
    for (std::size_t r = 0U; r < k; ++r) {
        for (std::size_t c = 0U; c < k; ++c) { aug[r][c] = vand[r][c]; }
        aug[r][k + r] = 1U;
    }
    for (std::size_t col = 0U; col < k; ++col) {
        std::size_t pivot = col;
        while (pivot < k && aug[pivot][col] == 0U) { ++pivot; }
        if (pivot != col && pivot < k) { std::swap(aug[col], aug[pivot]); }
        const std::uint8_t invPivot = screen::gfInv(aug[col][col]);
        for (std::size_t j = 0U; j < k * 2U; ++j) {
            aug[col][j] = screen::gfMul(aug[col][j], invPivot);
        }
        for (std::size_t r = 0U; r < k; ++r) {
            if (r == col) { continue; }
            const std::uint8_t factor = aug[r][col];
            if (factor == 0U) { continue; }
            for (std::size_t j = 0U; j < k * 2U; ++j) {
                aug[r][j] = static_cast<std::uint8_t>(
                    static_cast<unsigned int>(aug[r][j]) ^
                    static_cast<unsigned int>(screen::gfMul(factor, aug[col][j])));
            }
        }
    }

    AudioParityMatrix parity{};
    for (std::size_t p = 0U; p < kAudioRsParityShards; ++p) {
        for (std::size_t c = 0U; c < k; ++c) {
            unsigned int acc = 0U;
            for (std::size_t t = 0U; t < k; ++t) {
                acc ^= static_cast<unsigned int>(screen::gfMul(vand[k + p][t], aug[t][k + c]));
            }
            parity[p][c] = static_cast<std::uint8_t>(acc);
        }
    }
    return parity;
}

std::uint8_t audioParityCoeff(std::size_t parityRow, std::size_t dataCol) noexcept {
    return audioRsParityMatrix()[parityRow][dataCol];
}

bool seqAfter16(std::uint16_t a, std::uint16_t b) noexcept {
    return static_cast<std::int16_t>(a - b) > 0;
}

} // namespace

const std::array<std::array<std::uint8_t, kAudioRsDataShards>, kAudioRsParityShards>&
audioRsParityMatrix() noexcept {
    static const AudioParityMatrix kMatrix = buildAudioVandermondeParity();
    return kMatrix;
}

void encodeAudioRsParity(const std::array<const std::uint8_t*, kAudioRsDataShards>& data,
                         const std::array<std::size_t, kAudioRsDataShards>& dataLens,
                         std::size_t shardBytes, std::uint8_t* parity0Out,
                         std::uint8_t* parity1Out) noexcept {
    if (shardBytes == 0U || shardBytes > kAudioMaxShardBytes || parity0Out == nullptr ||
        parity1Out == nullptr) {
        return;
    }
    std::memset(parity0Out, 0, shardBytes);
    std::memset(parity1Out, 0, shardBytes);
    std::array<std::uint8_t, kAudioMaxShardBytes> padded{};
    for (std::size_t d = 0U; d < kAudioRsDataShards; ++d) {
        std::memset(padded.data(), 0, shardBytes);
        const std::size_t copyLen = std::min(dataLens[d], shardBytes);
        if (data[d] != nullptr && copyLen > 0U) { std::memcpy(padded.data(), data[d], copyLen); }
        screen::gfAddScaled(parity0Out, padded.data(), shardBytes, audioParityCoeff(0U, d));
        screen::gfAddScaled(parity1Out, padded.data(), shardBytes, audioParityCoeff(1U, d));
    }
}

MoonlightAudioStream::MoonlightAudioStream(screen::SoundLink& soundLink, std::uint8_t channels)
    : soundLink_(soundLink), channels_(channels) {}

bool MoonlightAudioStream::armEncryption(const std::array<std::uint8_t, crypto::kAesKey128>& key,
                                         std::uint32_t rikeyId) {
    audioOpener_ = std::make_unique<crypto::AudioAesCbcOpener>(key, rikeyId);
    if (!audioOpener_->ok()) {
        audioOpener_.reset();
        return false;
    }
    return true;
}

void MoonlightAudioStream::reset() noexcept {
    block_ = RsBlock{};
    nextSoundSeq_ = 1U;
}

void MoonlightAudioStream::startBlock(std::uint16_t baseSeq) noexcept {
    block_.active = true;
    block_.baseSeq = baseSeq;
    block_.shardBytes = 0U;
    block_.present.fill(false);
    block_.emitted.fill(false);
    block_.lengths.fill(0U);
}

void MoonlightAudioStream::emitDataShard(std::uint16_t rtpSeq, const std::uint8_t* payload,
                                         std::size_t len, std::uint64_t nowUs) noexcept {
    if (payload == nullptr || len == 0U) { return; }
    const std::uint8_t* opus = payload;
    std::size_t opusLen = len;
    if (audioOpener_ != nullptr) {
        opus = audioOpener_->open(rtpSeq, payload, len, &opusLen);
        if (opus == nullptr || opusLen == 0U) { return; }
    }
    if (opusLen > screen::kMediaInnerMaxBytes) { return; }

    screen::SoundPacket* const slot = soundLink_.packets.claim();
    if (slot == nullptr) { return; }
    slot->seq = nextSoundSeq_++;
    slot->sendTimeUs = bits::low32(nowUs);
    slot->primaryBytes = static_cast<std::uint16_t>(opusLen);
    slot->previousBytes = 0U;
    slot->channels = channels_;
    slot->pcm16 = false;
    std::memcpy(slot->bytes.data(), opus, opusLen);
    soundLink_.packets.publish();
    ++packetsEmitted_;
    if (soundReadyCb_ != nullptr) { soundReadyCb_(soundReadyCtx_); }
}

void MoonlightAudioStream::tryRecoverBlock(std::uint64_t nowUs) noexcept {
    if (!block_.active || block_.shardBytes == 0U) { return; }

    std::array<std::size_t, kAudioRsDataShards> missing{};
    std::size_t missingCount = 0U;
    for (std::size_t d = 0U; d < kAudioRsDataShards; ++d) {
        if (!block_.present[d]) { missing[missingCount++] = d; }
    }
    if (missingCount == 0U || missingCount > kAudioRsParityShards) { return; }

    std::array<std::size_t, kAudioRsParityShards> parities{};
    std::size_t parityCount = 0U;
    for (std::size_t p = 0U; p < kAudioRsParityShards; ++p) {
        if (block_.present[kAudioRsDataShards + p]) { parities[parityCount++] = p; }
    }
    if (parityCount < missingCount) { return; }

    const std::size_t shardLen = block_.shardBytes;
    // Lazily zero short shard tails only on packet loss (avoiding per-packet memset).
    for (std::size_t s = 0U; s < kAudioRsTotalShards; ++s) {
        if (block_.present[s] && block_.lengths[s] < shardLen) {
            std::memset(block_.shards[s].data() + block_.lengths[s], 0,
                        shardLen - block_.lengths[s]);
        }
    }

    if (missingCount == 1U) {
        const std::size_t m0 = missing[0U];
        const std::size_t p0 = parities[0U];
        std::uint8_t* dst = block_.shards[m0].data();
        std::memcpy(dst, block_.shards[kAudioRsDataShards + p0].data(), shardLen);
        for (std::size_t d = 0U; d < kAudioRsDataShards; ++d) {
            if (d == m0) { continue; }
            screen::gfAddScaled(dst, block_.shards[d].data(), shardLen, audioParityCoeff(p0, d));
        }
        const std::uint8_t inv = screen::gfInv(audioParityCoeff(p0, m0));
        if (inv != 1U) {
            for (std::size_t i = 0U; i < shardLen; ++i) { dst[i] = screen::gfMul(dst[i], inv); }
        }
        block_.present[m0] = true;
        block_.lengths[m0] = block_.shardBytes;
        ++packetsRecoveredFec_;
        if (!block_.emitted[m0]) {
            block_.emitted[m0] = true;
            emitDataShard(static_cast<std::uint16_t>(block_.baseSeq + m0), dst, shardLen, nowUs);
        }
        return;
    }

    // Two missing data shards recovered using both parity rows (2x2 closed-form inverse).
    const std::size_t m0 = missing[0U];
    const std::size_t m1 = missing[1U];
    std::array<std::uint8_t, kAudioMaxShardBytes> rhs0{};
    std::array<std::uint8_t, kAudioMaxShardBytes> rhs1{};
    std::memcpy(rhs0.data(), block_.shards[kAudioRsDataShards + 0U].data(), shardLen);
    std::memcpy(rhs1.data(), block_.shards[kAudioRsDataShards + 1U].data(), shardLen);

    for (std::size_t d = 0U; d < kAudioRsDataShards; ++d) {
        if (d == m0 || d == m1) { continue; }
        screen::gfAddScaled(rhs0.data(), block_.shards[d].data(), shardLen,
                            audioParityCoeff(0U, d));
        screen::gfAddScaled(rhs1.data(), block_.shards[d].data(), shardLen,
                            audioParityCoeff(1U, d));
    }

    const std::uint8_t a = audioParityCoeff(0U, m0);
    const std::uint8_t b = audioParityCoeff(0U, m1);
    const std::uint8_t c = audioParityCoeff(1U, m0);
    const std::uint8_t d = audioParityCoeff(1U, m1);
    const auto det = static_cast<std::uint8_t>(static_cast<unsigned int>(screen::gfMul(a, d)) ^
                                               static_cast<unsigned int>(screen::gfMul(b, c)));
    if (det == 0U) { return; }
    const std::uint8_t invDet = screen::gfInv(det);

    const std::uint8_t i00 = screen::gfMul(d, invDet);
    const std::uint8_t i01 = screen::gfMul(b, invDet);
    const std::uint8_t i10 = screen::gfMul(c, invDet);
    const std::uint8_t i11 = screen::gfMul(a, invDet);

    std::uint8_t* out0 = block_.shards[m0].data();
    std::uint8_t* out1 = block_.shards[m1].data();
    std::memset(out0, 0, shardLen);
    std::memset(out1, 0, shardLen);
    screen::gfAddScaled(out0, rhs0.data(), shardLen, i00);
    screen::gfAddScaled(out0, rhs1.data(), shardLen, i01);
    screen::gfAddScaled(out1, rhs0.data(), shardLen, i10);
    screen::gfAddScaled(out1, rhs1.data(), shardLen, i11);

    for (const std::size_t idx : {m0, m1}) {
        block_.present[idx] = true;
        block_.lengths[idx] = block_.shardBytes;
        ++packetsRecoveredFec_;
        if (!block_.emitted[idx]) {
            block_.emitted[idx] = true;
            emitDataShard(static_cast<std::uint16_t>(block_.baseSeq + idx),
                          block_.shards[idx].data(), shardLen, nowUs);
        }
    }
}

void MoonlightAudioStream::onDatagram(const std::uint8_t* datagram, std::size_t len,
                                      std::uint64_t nowUs) noexcept {
    if (datagram == nullptr || len <= kAudioRtpHeaderBytes) { return; }
    if (((static_cast<unsigned int>(datagram[0U]) >> 6U) & 0x03U) != 2U) { return; }

    const auto payloadType =
        static_cast<std::uint8_t>(static_cast<unsigned int>(datagram[1U]) & 0x7FU);
    const std::uint16_t rtpSeq = bits::loadBe16(datagram + 2U);

    if (payloadType == kAudioRtpPtFec) {
        if (len <= kAudioRtpHeaderBytes + kAudioFecHeaderBytes) { return; }
        const std::uint8_t* fecHdr = datagram + kAudioRtpHeaderBytes;
        const std::uint8_t shardIdx = fecHdr[0U];
        if (shardIdx >= kAudioRsParityShards) { return; }
        const std::uint16_t baseSeq = bits::loadBe16(fecHdr + 2U);
        const std::uint8_t* parity = fecHdr + kAudioFecHeaderBytes;
        const std::size_t parityLen = len - (kAudioRtpHeaderBytes + kAudioFecHeaderBytes);
        if (parityLen == 0U || parityLen > kAudioMaxShardBytes) { return; }

        if (!block_.active || seqAfter16(baseSeq, block_.baseSeq)) {
            startBlock(baseSeq);
        } else if (baseSeq != block_.baseSeq) {
            return;
        }
        const std::size_t slotIdx = kAudioRsDataShards + shardIdx;
        if (!block_.present[slotIdx]) {
            std::memcpy(block_.shards[slotIdx].data(), parity, parityLen);
            block_.present[slotIdx] = true;
            block_.lengths[slotIdx] = static_cast<std::uint16_t>(parityLen);
            block_.shardBytes = std::max(block_.shardBytes, static_cast<std::uint16_t>(parityLen));
            tryRecoverBlock(nowUs);
        }
        return;
    }

    if (payloadType != kAudioRtpPtOpus) { return; }
    const std::uint8_t* payload = datagram + kAudioRtpHeaderBytes;
    const std::size_t payloadLen = len - kAudioRtpHeaderBytes;
    if (payloadLen == 0U || payloadLen > kAudioMaxShardBytes) { return; }

    const auto baseSeq = static_cast<std::uint16_t>(static_cast<unsigned int>(rtpSeq) & ~3U);
    const auto offset = static_cast<std::size_t>(rtpSeq - baseSeq);
    if (!block_.active || seqAfter16(baseSeq, block_.baseSeq)) {
        startBlock(baseSeq);
    } else if (baseSeq != block_.baseSeq) {
        return;
    }

    if (!block_.present[offset]) {
        std::memcpy(block_.shards[offset].data(), payload, payloadLen);
        block_.present[offset] = true;
        block_.lengths[offset] = static_cast<std::uint16_t>(payloadLen);
        block_.shardBytes = std::max(block_.shardBytes, static_cast<std::uint16_t>(payloadLen));
        if (!block_.emitted[offset]) {
            block_.emitted[offset] = true;
            emitDataShard(rtpSeq, payload, payloadLen, nowUs);
        }
        tryRecoverBlock(nowUs);
    }
}

} // namespace dish::moonlight
