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

// Closed-form O(n^2) Cauchy inverse over GF(2^8).
// For M[r][c] = 1 / (x[r] XOR y[c]) with distinct x[r] = 255 - parityRows[r] and
// y[c] = missing[c], the inverse is:
//   inv[c][r] = (prod_k(x[r] XOR y[k]) / prod_{k!=r}(x[r] XOR x[k]))
//             * (prod_k(y[c] XOR x[k]) / prod_{k!=c}(y[c] XOR y[k]))
//             * (1 / (x[r] XOR y[c])).
bool invertCauchySubmatrix(const std::uint8_t* parityRows, const std::uint8_t* missingPos,
                           std::array<std::array<std::uint8_t, kMaxLost>, kMaxLost>& inv,
                           std::uint32_t n) noexcept {
    std::array<std::uint8_t, kMaxLost> x{};
    std::array<std::uint8_t, kMaxLost> y{};
    for (std::uint32_t i = 0; i < n; ++i) {
        x[i] = bits::lowByte(255U - bits::u32(parityRows[i]));
        y[i] = missingPos[i];
    }

    std::array<std::uint8_t, kMaxLost> rowWeight{};
    std::array<std::uint8_t, kMaxLost> colWeight{};

    for (std::uint32_t r = 0; r < n; ++r) {
        std::uint8_t num = 1U;
        std::uint8_t den = 1U;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint8_t xy = bits::lowByte(bits::u32(x[r]) ^ bits::u32(y[k]));
            if (xy == 0U) { return false; }
            num = gfMul(num, xy);
            if (k != r) {
                const std::uint8_t xx = bits::lowByte(bits::u32(x[r]) ^ bits::u32(x[k]));
                if (xx == 0U) { return false; }
                den = gfMul(den, xx);
            }
        }
        rowWeight[r] = gfMul(num, gfInv(den));
    }

    for (std::uint32_t c = 0; c < n; ++c) {
        std::uint8_t num = 1U;
        std::uint8_t den = 1U;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint8_t yx = bits::lowByte(bits::u32(y[c]) ^ bits::u32(x[k]));
            if (yx == 0U) { return false; }
            num = gfMul(num, yx);
            if (k != c) {
                const std::uint8_t yy = bits::lowByte(bits::u32(y[c]) ^ bits::u32(y[k]));
                if (yy == 0U) { return false; }
                den = gfMul(den, yy);
            }
        }
        colWeight[c] = gfMul(num, gfInv(den));
    }

    for (std::uint32_t c = 0; c < n; ++c) {
        const std::uint8_t cw = colWeight[c];
        for (std::uint32_t r = 0; r < n; ++r) {
            const std::uint8_t entry = cauchyEntry(parityRows[r], missingPos[c]);
            inv[c][r] = gfMul(gfMul(cw, rowWeight[r]), entry);
        }
    }
    return true;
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

    // Closed-form O(n^2) Cauchy inverse for M[r][c] = cauchyEntry(parityRows[r], missing[c]).
    std::array<std::array<std::uint8_t, kMaxLost>, kMaxLost> inverse{};
    if (!invertCauchySubmatrix(block.parityRows, missing.positions.data(), inverse, n)) { return; }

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
