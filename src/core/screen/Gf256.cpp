// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/Gf256.h"

#include "core/Bits.h"

#include <array>

#if defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#define DISH_GF_NEON 1
#elif defined(__SSSE3__) || defined(__AVX__)
#include <tmmintrin.h>
#define DISH_GF_SSSE3 1
#endif

namespace dish::screen {

namespace {

constexpr std::uint32_t kPoly = 0x11DU;

struct GfTables {
    std::array<std::uint8_t, 510> exp{};
    std::array<std::uint8_t, 256> log{};
    std::array<std::uint8_t, 256> inv{};
    std::array<std::array<std::uint8_t, 16>, 256> lowNibble{};
    std::array<std::array<std::uint8_t, 16>, 256> highNibble{};

    constexpr GfTables() noexcept {
        std::uint32_t val = 1U;
        for (std::size_t i = 0; i < 255U; ++i) {
            exp[i] = bits::lowByte(val);
            exp[i + 255U] = bits::lowByte(val);
            log[val] = static_cast<std::uint8_t>(i);
            val <<= 1U;
            if ((val & 0x100U) != 0U) { val ^= kPoly; }
        }
        inv[0] = 0U;
        for (std::size_t a = 1; a < 256U; ++a) { inv[a] = exp[255U - log[a]]; }
        for (std::size_t f = 0; f < 256U; ++f) {
            for (std::size_t n = 0; n < 16U; ++n) {
                const auto lo = static_cast<std::uint8_t>(n);
                const auto hi = bits::lowByte(static_cast<std::uint32_t>(n) << 4U);
                lowNibble[f][n] =
                    (f == 0U || lo == 0U) ? 0U : exp[bits::u32(log[f]) + bits::u32(log[lo])];
                highNibble[f][n] =
                    (f == 0U || hi == 0U) ? 0U : exp[bits::u32(log[f]) + bits::u32(log[hi])];
            }
        }
    }
};

constexpr GfTables kTables{};

} // namespace

std::uint8_t gfMul(std::uint8_t a, std::uint8_t b) noexcept {
    if (a == 0U || b == 0U) { return 0U; }
    return kTables.exp[bits::u32(kTables.log[a]) + bits::u32(kTables.log[b])];
}

std::uint8_t gfInv(std::uint8_t a) noexcept { return kTables.inv[a]; }

std::uint8_t cauchyEntry(std::uint8_t row, std::uint8_t col) noexcept {
    const std::uint8_t denom = bits::lowByte((255U - bits::u32(row)) ^ bits::u32(col));
    return gfInv(denom);
}

void gfAddScaled(std::uint8_t* dst, const std::uint8_t* src, std::size_t len,
                 std::uint8_t factor) noexcept {
    if (factor == 0U || len == 0U) { return; }
    if (factor == 1U) {
        for (std::size_t i = 0; i < len; ++i) {
            dst[i] = bits::lowByte(bits::u32(dst[i]) ^ bits::u32(src[i]));
        }
        return;
    }

    const std::uint8_t* const loTab = kTables.lowNibble[factor].data();
    const std::uint8_t* const hiTab = kTables.highNibble[factor].data();
    std::size_t i = 0;

#if defined(DISH_GF_NEON)
    const uint8x16_t loTbl = vld1q_u8(loTab);
    const uint8x16_t hiTbl = vld1q_u8(hiTab);
    const uint8x16_t mask = vdupq_n_u8(0x0FU);
    for (; i + 16U <= len; i += 16U) {
        const uint8x16_t v = vld1q_u8(src + i);
        const uint8x16_t d = vld1q_u8(dst + i);
        const uint8x16_t lo = vqtbl1q_u8(loTbl, vandq_u8(v, mask));
        const uint8x16_t hi = vqtbl1q_u8(hiTbl, vshrq_n_u8(v, 4));
        vst1q_u8(dst + i, veorq_u8(d, veorq_u8(lo, hi)));
    }
#elif defined(DISH_GF_SSSE3)
    const __m128i loTbl = _mm_loadu_si128(reinterpret_cast<const __m128i*>(loTab));
    const __m128i hiTbl = _mm_loadu_si128(reinterpret_cast<const __m128i*>(hiTab));
    const __m128i mask = _mm_set1_epi8(0x0F);
    for (; i + 16U <= len; i += 16U) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
        const __m128i lo = _mm_shuffle_epi8(loTbl, _mm_and_si128(v, mask));
        const __m128i hi = _mm_shuffle_epi8(hiTbl, _mm_and_si128(_mm_srli_epi16(v, 4), mask));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i),
                         _mm_xor_si128(d, _mm_xor_si128(lo, hi)));
    }
#endif

    for (; i < len; ++i) {
        const std::uint8_t s = src[i];
        const std::uint32_t scaled =
            bits::u32(loTab[bits::lowNibble(s)]) ^ bits::u32(hiTab[bits::highNibble(s)]);
        dst[i] = bits::lowByte(bits::u32(dst[i]) ^ scaled);
    }
}

} // namespace dish::screen
