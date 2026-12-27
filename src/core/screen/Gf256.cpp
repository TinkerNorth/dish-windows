// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/Gf256.h"

#include "core/Bits.h"

#include <array>

#if defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#define DISH_GF_HAS_NEON 1
#elif defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define DISH_GF_HAS_X86 1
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

#if defined(DISH_GF_HAS_X86)
#if defined(__GNUC__) || defined(__clang__)
#define DISH_GF_TARGET_SSSE3 __attribute__((target("ssse3")))
#define DISH_GF_TARGET_AVX2 __attribute__((target("avx2")))
#else
#define DISH_GF_TARGET_SSSE3
#define DISH_GF_TARGET_AVX2
#endif

GfSimdLevel detectX86Simd() noexcept {
    bool hasSsse3 = false;
    bool hasAvx2 = false;
#if defined(_MSC_VER)
    std::array<int, 4> regs{};
    __cpuid(regs.data(), 0);
    const int maxLeaf = regs[0];
    if (maxLeaf >= 1) {
        __cpuid(regs.data(), 1);
        const auto ecx1 = static_cast<std::uint32_t>(regs[2]);
        hasSsse3 = (ecx1 & (1U << 9U)) != 0U;
        const bool hasOsXsave = (ecx1 & (1U << 27U)) != 0U;
        const bool hasAvx = (ecx1 & (1U << 28U)) != 0U;
        if (hasOsXsave && hasAvx && maxLeaf >= 7) {
            const unsigned long long xcr0 = _xgetbv(0U);
            const bool osYmmEnabled = (xcr0 & 0x6ULL) == 0x6ULL;
            if (osYmmEnabled) {
                __cpuidex(regs.data(), 7, 0);
                const auto ebx7 = static_cast<std::uint32_t>(regs[1]);
                hasAvx2 = (ebx7 & (1U << 5U)) != 0U;
            }
        }
    }
#else
    unsigned int eax = 0U;
    unsigned int ebx = 0U;
    unsigned int ecx = 0U;
    unsigned int edx = 0U;
    const unsigned int maxLeaf = __get_cpuid_max(0U, nullptr);
    if (maxLeaf >= 1U && __get_cpuid(1U, &eax, &ebx, &ecx, &edx) != 0) {
        hasSsse3 = (ecx & (1U << 9U)) != 0U;
        const bool hasOsXsave = (ecx & (1U << 27U)) != 0U;
        const bool hasAvx = (ecx & (1U << 28U)) != 0U;
        if (hasOsXsave && hasAvx && maxLeaf >= 7U &&
            __get_cpuid_count(7U, 0U, &eax, &ebx, &ecx, &edx) != 0) {
            unsigned int xcrLo = 0U;
            unsigned int xcrHi = 0U;
            __asm__ volatile("xgetbv" : "=a"(xcrLo), "=d"(xcrHi) : "c"(0U));
            if ((xcrLo & 0x6U) == 0x6U && (ebx & (1U << 5U)) != 0U) { hasAvx2 = true; }
        }
    }
#endif
    if (hasAvx2) { return GfSimdLevel::Avx2; }
    if (hasSsse3) { return GfSimdLevel::Ssse3; }
    return GfSimdLevel::Scalar;
}

DISH_GF_TARGET_SSSE3 void gfAddScaledSsse3(std::uint8_t* dst, const std::uint8_t* src,
                                           std::size_t len, std::uint8_t factor) noexcept {
    std::size_t i = 0U;
    if (factor == 1U) {
        for (; i + 16U <= len; i += 16U) {
            const __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
            const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_xor_si128(d, s));
        }
        for (; i < len; ++i) { dst[i] = bits::lowByte(bits::u32(dst[i]) ^ bits::u32(src[i])); }
        return;
    }

    const std::uint8_t* const loTab = kTables.lowNibble[factor].data();
    const std::uint8_t* const hiTab = kTables.highNibble[factor].data();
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
    for (; i < len; ++i) {
        const std::uint8_t s = src[i];
        const std::uint32_t scaled =
            bits::u32(loTab[bits::lowNibble(s)]) ^ bits::u32(hiTab[bits::highNibble(s)]);
        dst[i] = bits::lowByte(bits::u32(dst[i]) ^ scaled);
    }
}

DISH_GF_TARGET_AVX2 void gfAddScaledAvx2(std::uint8_t* dst, const std::uint8_t* src,
                                         std::size_t len, std::uint8_t factor) noexcept {
    std::size_t i = 0U;
    if (factor == 1U) {
        for (; i + 32U <= len; i += 32U) {
            const __m256i s = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i));
            const __m256i d = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_xor_si256(d, s));
        }
        _mm256_zeroupper();
        for (; i + 16U <= len; i += 16U) {
            const __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
            const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_xor_si128(d, s));
        }
        for (; i < len; ++i) { dst[i] = bits::lowByte(bits::u32(dst[i]) ^ bits::u32(src[i])); }
        return;
    }

    const std::uint8_t* const loTab = kTables.lowNibble[factor].data();
    const std::uint8_t* const hiTab = kTables.highNibble[factor].data();
    const __m128i lo128 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(loTab));
    const __m128i hi128 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(hiTab));
    const __m256i loTbl = _mm256_broadcastsi128_si256(lo128);
    const __m256i hiTbl = _mm256_broadcastsi128_si256(hi128);
    const __m256i mask256 = _mm256_set1_epi8(0x0F);

    for (; i + 32U <= len; i += 32U) {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i));
        const __m256i d = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        const __m256i lo = _mm256_shuffle_epi8(loTbl, _mm256_and_si256(v, mask256));
        const __m256i hi =
            _mm256_shuffle_epi8(hiTbl, _mm256_and_si256(_mm256_srli_epi16(v, 4), mask256));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i),
                            _mm256_xor_si256(d, _mm256_xor_si256(lo, hi)));
    }
    _mm256_zeroupper();

    const __m128i mask128 = _mm_set1_epi8(0x0F);
    for (; i + 16U <= len; i += 16U) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
        const __m128i lo = _mm_shuffle_epi8(lo128, _mm_and_si128(v, mask128));
        const __m128i hi = _mm_shuffle_epi8(hi128, _mm_and_si128(_mm_srli_epi16(v, 4), mask128));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i),
                         _mm_xor_si128(d, _mm_xor_si128(lo, hi)));
    }
    for (; i < len; ++i) {
        const std::uint8_t s = src[i];
        const std::uint32_t scaled =
            bits::u32(loTab[bits::lowNibble(s)]) ^ bits::u32(hiTab[bits::highNibble(s)]);
        dst[i] = bits::lowByte(bits::u32(dst[i]) ^ scaled);
    }
}
#endif

#if defined(DISH_GF_HAS_NEON)
void gfAddScaledNeon(std::uint8_t* dst, const std::uint8_t* src, std::size_t len,
                     std::uint8_t factor) noexcept {
    std::size_t i = 0U;
    if (factor == 1U) {
        for (; i + 64U <= len; i += 64U) {
            vst1q_u8(dst + i, veorq_u8(vld1q_u8(dst + i), vld1q_u8(src + i)));
            vst1q_u8(dst + i + 16U, veorq_u8(vld1q_u8(dst + i + 16U), vld1q_u8(src + i + 16U)));
            vst1q_u8(dst + i + 32U, veorq_u8(vld1q_u8(dst + i + 32U), vld1q_u8(src + i + 32U)));
            vst1q_u8(dst + i + 48U, veorq_u8(vld1q_u8(dst + i + 48U), vld1q_u8(src + i + 48U)));
        }
        for (; i + 16U <= len; i += 16U) {
            vst1q_u8(dst + i, veorq_u8(vld1q_u8(dst + i), vld1q_u8(src + i)));
        }
        for (; i < len; ++i) { dst[i] = bits::lowByte(bits::u32(dst[i]) ^ bits::u32(src[i])); }
        return;
    }

    const std::uint8_t* const loTab = kTables.lowNibble[factor].data();
    const std::uint8_t* const hiTab = kTables.highNibble[factor].data();
    const uint8x16_t loTbl = vld1q_u8(loTab);
    const uint8x16_t hiTbl = vld1q_u8(hiTab);
    const uint8x16_t mask = vdupq_n_u8(0x0FU);
    for (; i + 64U <= len; i += 64U) {
        for (std::size_t lane = 0U; lane < 64U; lane += 16U) {
            const uint8x16_t v = vld1q_u8(src + i + lane);
            const uint8x16_t d = vld1q_u8(dst + i + lane);
            const uint8x16_t lo = vqtbl1q_u8(loTbl, vandq_u8(v, mask));
            const uint8x16_t hi = vqtbl1q_u8(hiTbl, vshrq_n_u8(v, 4));
            vst1q_u8(dst + i + lane, veorq_u8(d, veorq_u8(lo, hi)));
        }
    }
    for (; i + 16U <= len; i += 16U) {
        const uint8x16_t v = vld1q_u8(src + i);
        const uint8x16_t d = vld1q_u8(dst + i);
        const uint8x16_t lo = vqtbl1q_u8(loTbl, vandq_u8(v, mask));
        const uint8x16_t hi = vqtbl1q_u8(hiTbl, vshrq_n_u8(v, 4));
        vst1q_u8(dst + i, veorq_u8(d, veorq_u8(lo, hi)));
    }
    for (; i < len; ++i) {
        const std::uint8_t s = src[i];
        const std::uint32_t scaled =
            bits::u32(loTab[bits::lowNibble(s)]) ^ bits::u32(hiTab[bits::highNibble(s)]);
        dst[i] = bits::lowByte(bits::u32(dst[i]) ^ scaled);
    }
}
#endif

} // namespace

GfSimdLevel activeGfSimdLevel() noexcept {
#if defined(DISH_GF_HAS_NEON)
    return GfSimdLevel::Neon;
#elif defined(DISH_GF_HAS_X86)
    static const GfSimdLevel kLevel = detectX86Simd();
    return kLevel;
#else
    return GfSimdLevel::Scalar;
#endif
}

std::uint8_t gfMul(std::uint8_t a, std::uint8_t b) noexcept {
    if (a == 0U || b == 0U) { return 0U; }
    return kTables.exp[bits::u32(kTables.log[a]) + bits::u32(kTables.log[b])];
}

std::uint8_t gfInv(std::uint8_t a) noexcept { return kTables.inv[a]; }

std::uint8_t cauchyEntry(std::uint8_t row, std::uint8_t col) noexcept {
    const std::uint8_t denom = bits::lowByte((255U - bits::u32(row)) ^ bits::u32(col));
    return gfInv(denom);
}

void gfAddScaledScalar(std::uint8_t* dst, const std::uint8_t* src, std::size_t len,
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
    for (std::size_t i = 0; i < len; ++i) {
        const std::uint8_t s = src[i];
        const std::uint32_t scaled =
            bits::u32(loTab[bits::lowNibble(s)]) ^ bits::u32(hiTab[bits::highNibble(s)]);
        dst[i] = bits::lowByte(bits::u32(dst[i]) ^ scaled);
    }
}

void gfAddScaled(std::uint8_t* dst, const std::uint8_t* src, std::size_t len,
                 std::uint8_t factor) noexcept {
    if (factor == 0U || len == 0U) { return; }
#if defined(DISH_GF_HAS_NEON)
    gfAddScaledNeon(dst, src, len, factor);
#elif defined(DISH_GF_HAS_X86)
    switch (activeGfSimdLevel()) {
    case GfSimdLevel::Avx2:
        gfAddScaledAvx2(dst, src, len, factor);
        return;
    case GfSimdLevel::Ssse3:
        gfAddScaledSsse3(dst, src, len, factor);
        return;
    case GfSimdLevel::Scalar:
    case GfSimdLevel::Neon:
        break;
    }
    gfAddScaledScalar(dst, src, len, factor);
#else
    gfAddScaledScalar(dst, src, len, factor);
#endif
}

} // namespace dish::screen
