// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cauchy Reed-Solomon block parity & zero-allocation rebuild over GF(2^8).

#pragma once

#include "core/screen/ScreenWire.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

struct MissingShards {
    std::array<std::uint8_t, kMaxBlockDataShards> positions{};
    std::uint32_t count = 0;
};

struct BlockShards {
    std::uint8_t* data = nullptr;
    std::size_t dataStride = 0;
    std::uint32_t dataCount = 0;
    const std::uint8_t* parity = nullptr;
    std::size_t parityStride = 0;
    const std::uint8_t* parityRows = nullptr;
    std::size_t shardBytes = 0;
};

// Computes one Cauchy parity row `row` over `dataCount` strided data shards into `out`
// (`shardBytes`).
void computeParityRow(const std::uint8_t* data, std::size_t dataStride, std::uint32_t dataCount,
                      std::size_t shardBytes, std::uint8_t row, std::uint8_t* out) noexcept;

// Rebuilds the `missing.count` absent data shards in `block` using the first `missing.count`
// parity shards in `block.parity` (with row indices in `block.parityRows`). Zero heap allocations.
void rebuildBlock(const BlockShards& block, const MissingShards& missing) noexcept;

} // namespace dish::screen
