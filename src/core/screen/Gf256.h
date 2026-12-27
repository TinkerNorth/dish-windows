// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// GF(2^8) arithmetic with polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D), matching
// Satellite's Reed-Solomon Cauchy matrix (satellite/docs/contract.md §Frames, shards and parity)
// and GameStream's GF(2^8) FEC blocks. Uses runtime CPUID dispatch (AVX2 / SSSE3 on x86-64,
// NEON vqtbl1q_u8 on ARM64) so portable Windows builds always run SIMD RS parity.

#pragma once

#include <cstddef>
#include <cstdint>

namespace dish::screen {

enum class GfSimdLevel : std::uint8_t {
    Scalar = 0U,
    Ssse3 = 1U,
    Avx2 = 2U,
    Neon = 3U,
};

GfSimdLevel activeGfSimdLevel() noexcept;

std::uint8_t gfMul(std::uint8_t a, std::uint8_t b) noexcept;
std::uint8_t gfInv(std::uint8_t a) noexcept;

// Cauchy matrix entry for parity row `row` (0 <= row <= 255 - k) and data position `col` (0..k-1):
// inverse((255 - row) XOR col).
std::uint8_t cauchyEntry(std::uint8_t row, std::uint8_t col) noexcept;

// dst[i] ^= gfMul(src[i], factor) for i in [0, len) using the fastest runtime-supported SIMD.
void gfAddScaled(std::uint8_t* dst, const std::uint8_t* src, std::size_t len,
                 std::uint8_t factor) noexcept;

// Scalar reference implementation exposed for bit-exact SIMD verification tests.
void gfAddScaledScalar(std::uint8_t* dst, const std::uint8_t* src, std::size_t len,
                       std::uint8_t factor) noexcept;

} // namespace dish::screen
