// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical 64-bit unsigned FNV-1a fallback artwork hash (D-104 / D-108).
// Bit-identical across C++, Kotlin, Swift, TypeScript, and Python: folds ASCII
// uppercase bytes ONLY (0x41..0x5A |= 0x20) and indexes kFallbackPalette[8] via
// unsigned (h & 7ULL).

#pragma once

#include <cstdint>
#include <string_view>

namespace dish::library {

inline constexpr std::uint64_t kFnv1a64OffsetBasis = 0xCBF29CE484222325ULL;
inline constexpr std::uint64_t kFnv1a64Prime = 0x00000100000001B3ULL;
inline constexpr int kFallbackPaletteCount = 8;

constexpr std::uint64_t fnv1a64AppId(std::string_view utf8) noexcept {
    std::uint64_t h = kFnv1a64OffsetBasis;
    for (const char ch : utf8) {
        const auto c = static_cast<unsigned char>(ch);
        const auto b = (c >= 0x41U && c <= 0x5AU) ? static_cast<std::uint8_t>(c | 0x20U)
                                                  : static_cast<std::uint8_t>(c);
        h ^= b;
        h *= kFnv1a64Prime;
    }
    return h;
}

constexpr int fallbackPaletteIndex(std::string_view appId) noexcept {
    return static_cast<int>(fnv1a64AppId(appId) & 7ULL);
}

} // namespace dish::library
