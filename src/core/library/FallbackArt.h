// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical 64-bit unsigned FNV-1a fallback artwork hash (D-104 / D-108) and
// codepoint-safe 1-2 character monogram derivation. Bit-identical across C++,
// Kotlin, Swift, TypeScript, and Python: folds ASCII uppercase bytes ONLY
// (0x41..0x5A |= 0x20) and indexes kFallbackPalette[8] via unsigned (h & 7ULL).

#pragma once

#include <cstdint>
#include <string>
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

namespace detail {

inline bool isAsciiSpace(unsigned char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline char asciiUpper(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 32U) : static_cast<char>(c);
}

inline bool startsWithAsciiIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) { return false; }
    for (std::size_t i = 0U; i < prefix.size(); ++i) {
        const auto a = static_cast<unsigned char>(text[i]);
        const auto b = static_cast<unsigned char>(prefix[i]);
        const auto la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a | 0x20U) : a;
        const auto lb = (b >= 'A' && b <= 'Z') ? static_cast<unsigned char>(b | 0x20U) : b;
        if (la != lb) { return false; }
    }
    return true;
}

// Appends one UTF-8 codepoint starting at `pos` (uppercased if ASCII) and advances `pos`.
inline void appendCodepointUpper(std::string_view s, std::size_t& pos, std::string& out) {
    if (pos >= s.size()) { return; }
    const auto lead = static_cast<unsigned char>(s[pos]);
    if (lead < 0x80U) {
        out.push_back(asciiUpper(lead));
        ++pos;
        return;
    }
    std::size_t cpLen = 1U;
    if ((lead & 0xE0U) == 0xC0U) {
        cpLen = 2U;
    } else if ((lead & 0xF0U) == 0xE0U) {
        cpLen = 3U;
    } else if ((lead & 0xF8U) == 0xF0U) {
        cpLen = 4U;
    }
    if (pos + cpLen > s.size()) { cpLen = s.size() - pos; }
    out.append(s.substr(pos, cpLen));
    pos += cpLen;
}

} // namespace detail

// Derives a codepoint-safe 1-2 character uppercase monogram for fallback tiles:
// strips a single leading English article ("the ", "an ", "a "), splits on
// whitespace, takes the first codepoint of words 1 & 2 for multi-word titles,
// and takes the first two codepoints of single-word titles.
inline std::string fallbackMonogram(std::string_view rawTitle) {
    std::size_t start = 0U;
    while (start < rawTitle.size() &&
           detail::isAsciiSpace(static_cast<unsigned char>(rawTitle[start]))) {
        ++start;
    }
    std::size_t end = rawTitle.size();
    while (end > start && detail::isAsciiSpace(static_cast<unsigned char>(rawTitle[end - 1U]))) {
        --end;
    }
    std::string_view title = rawTitle.substr(start, end - start);
    if (title.empty()) { return "?"; }

    // Strip a single leading article when followed by non-empty content.
    constexpr std::string_view kArticles[] = {"the ", "an ", "a "};
    for (const std::string_view article : kArticles) {
        if (title.size() > article.size() && detail::startsWithAsciiIgnoreCase(title, article)) {
            std::size_t next = article.size();
            while (next < title.size() &&
                   detail::isAsciiSpace(static_cast<unsigned char>(title[next]))) {
                ++next;
            }
            if (next < title.size()) {
                title = title.substr(next);
                break;
            }
        }
    }

    std::string_view word1;
    std::string_view word2;
    std::size_t i = 0U;
    while (i < title.size() && word2.empty()) {
        while (i < title.size() && detail::isAsciiSpace(static_cast<unsigned char>(title[i]))) {
            ++i;
        }
        if (i >= title.size()) { break; }
        const std::size_t wStart = i;
        while (i < title.size() && !detail::isAsciiSpace(static_cast<unsigned char>(title[i]))) {
            ++i;
        }
        if (word1.empty()) {
            word1 = title.substr(wStart, i - wStart);
        } else {
            word2 = title.substr(wStart, i - wStart);
        }
    }

    std::string result;
    if (!word2.empty()) {
        std::size_t p1 = 0U;
        std::size_t p2 = 0U;
        detail::appendCodepointUpper(word1, p1, result);
        detail::appendCodepointUpper(word2, p2, result);
    } else if (!word1.empty()) {
        std::size_t p1 = 0U;
        detail::appendCodepointUpper(word1, p1, result);
        detail::appendCodepointUpper(word1, p1, result);
    }
    return result.empty() ? std::string("?") : result;
}

} // namespace dish::library
