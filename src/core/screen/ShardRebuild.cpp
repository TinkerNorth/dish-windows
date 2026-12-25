// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/ShardRebuild.h"

#include "core/Bits.h"
#include "core/screen/Gf256.h"

#include <array>
#include <cstring>

namespace dish::screen {

namespace {

constexpr std::uint32_t kMaxLost = kMaxBlockDataShards;

void invertSubmatrix(std::array<std::array<std::uint8_t, kMaxLost>, kMaxLost>& m,
                     std::array<std::array<std::uint8_t, kMaxLost>, kMaxLost>& inv,
                     std::uint32_t n) noexcept {
    for (std::uint32_t r = 0; r < n; ++r) {
        inv[r].fill(0U);
        inv[r][r] = 1U;
    }
    for (std::uint32_t col = 0; col < n; ++col) {
        std::uint32_t pivot = col;
        while (pivot < n && m[pivot][col] == 0U) { ++pivot; }
        if (pivot >= n) { return; }
        if (pivot != col) {
            std::swap(m[pivot], m[col]);
            std::swap(inv[pivot], inv[col]);
        }
        const std::uint8_t scale = gfInv(m[col][col]);
        if (scale != 1U) {
            for (std::uint32_t c = col; c < n; ++c) { m[col][c] = gfMul(m[col][c], scale); }
            for (std::uint32_t c = 0; c < n; ++c) { inv[col][c] = gfMul(inv[col][c], scale); }
        }
        for (std::uint32_t r = 0; r < n; ++r) {
            if (r == col) { continue; }
            const std::uint8_t factor = m[r][col];
            if (factor == 0U) { continue; }
            for (std::uint32_t c = col; c < n; ++c) {
                m[r][c] = bits::lowByte(bits::u32(m[r][c]) ^ bits::u32(gfMul(m[col][c], factor)));
            }
            for (std::uint32_t c = 0; c < n; ++c) {
                inv[r][c] =
                    bits::lowByte(bits::u32(inv[r][c]) ^ bits::u32(gfMul(inv[col][c], factor)));
            }
        }
    }
}

} // namespace

void computeParityRow(const std::uint8_t* data, std::size_t dataStride, std::uint32_t dataCount,
                      std::size_t shardBytes, std::uint8_t row, std::uint8_t* out) noexcept {
    std::memset(out, 0, shardBytes);
    for (std::uint32_t col = 0; col < dataCount; ++col) {
        const std::uint8_t coeff = cauchyEntry(row, static_cast<std::uint8_t>(col));
        gfAddScaled(out, data + (static_cast<std::size_t>(col) * dataStride), shardBytes, coeff);
    }
}

void rebuildBlock(const BlockShards& block, const MissingShards& missing) noexcept {
    const std::uint32_t n = missing.count;
    if (n == 0U || n > kMaxLost || block.shardBytes == 0U || block.shardBytes > kShardLimitProbed) {
        return;
    }

    std::array<bool, kMaxBlockDataShards> isMissing{};
    for (std::uint32_t i = 0; i < n; ++i) {
        if (missing.positions[i] >= block.dataCount) { return; }
        isMissing[missing.positions[i]] = true;
    }

    // Build Cauchy submatrix M[r][c] = cauchyEntry(parityRows[r], missing.positions[c]) and invert.
    std::array<std::array<std::uint8_t, kMaxLost>, kMaxLost> matrix{};
    std::array<std::array<std::uint8_t, kMaxLost>, kMaxLost> inverse{};
    for (std::uint32_t r = 0; r < n; ++r) {
        const std::uint8_t row = block.parityRows[r];
        for (std::uint32_t c = 0; c < n; ++c) {
            matrix[r][c] = cauchyEntry(row, missing.positions[c]);
        }
    }
    invertSubmatrix(matrix, inverse, n);

    // Zero destination slots for the missing data shards before accumulating contributions.
    for (std::uint32_t i = 0; i < n; ++i) {
        std::memset(block.data +
                        (static_cast<std::size_t>(missing.positions[i]) * block.dataStride),
                    0, block.shardBytes);
    }

    // For each parity shard r: form residual = parity[r] XOR sum_{present j} M(row_r, j) * data[j],
    // then scatter inv[c][r] * residual into missing shard c.
    std::array<std::uint8_t, kShardLimitProbed> residual{};
    for (std::uint32_t r = 0; r < n; ++r) {
        const std::uint8_t row = block.parityRows[r];
        std::memcpy(residual.data(),
                    block.parity + (static_cast<std::size_t>(r) * block.parityStride),
                    block.shardBytes);
        for (std::uint32_t j = 0; j < block.dataCount; ++j) {
            if (isMissing[j]) { continue; }
            const std::uint8_t coeff = cauchyEntry(row, static_cast<std::uint8_t>(j));
            gfAddScaled(residual.data(),
                        block.data + (static_cast<std::size_t>(j) * block.dataStride),
                        block.shardBytes, coeff);
        }
        for (std::uint32_t c = 0; c < n; ++c) {
            const std::uint8_t weight = inverse[c][r];
            if (weight == 0U) { continue; }
            std::uint8_t* const target =
                block.data + (static_cast<std::size_t>(missing.positions[c]) * block.dataStride);
            gfAddScaled(target, residual.data(), block.shardBytes, weight);
        }
    }
}

} // namespace dish::screen
