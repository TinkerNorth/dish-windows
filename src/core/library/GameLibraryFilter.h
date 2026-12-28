// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free D-104 offline rich game library sorting, filtering, search,
// pinned-launcher separation, formatting, and deterministic typographic
// fallback helpers.

#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace dish::library {

enum class LibrarySortMode : std::uint8_t {
    Default = 0U, // Running desc -> Recently played desc -> Most played desc -> Name A-Z
    RecentlyPlayed = 1U,
    MostPlayed = 2U,
    Name = 3U,
};

inline constexpr std::string_view librarySortModeName(LibrarySortMode mode) noexcept {
    switch (mode) {
    case LibrarySortMode::RecentlyPlayed:
        return "recently_played";
    case LibrarySortMode::MostPlayed:
        return "most_played";
    case LibrarySortMode::Name:
        return "name";
    case LibrarySortMode::Default:
        break;
    }
    return "default";
}

inline constexpr LibrarySortMode parseLibrarySortMode(std::string_view token) noexcept {
    if (token == "recently_played") { return LibrarySortMode::RecentlyPlayed; }
    if (token == "most_played") { return LibrarySortMode::MostPlayed; }
    if (token == "name") { return LibrarySortMode::Name; }
    return LibrarySortMode::Default;
}

struct LibraryAppEntry {
    std::string id;
    std::string name;
    std::string sortTitle;
    std::string kind;
    std::string
        source; // "system"|"steam"|"playnite"|"heroic"|"lutris"|"epic"|"gog"|"xbox"|"custom"|"moonlight"
    std::string category; // "desktop"|"launcher"|"game"
    bool running = false;
    bool closing = false;
    bool stillRunning = false;
    bool closable = true;
    bool installed = true;
    bool favorite = false;
    bool hidden = false;
    bool hdrSupported = false;
    bool hasCustomSettings = false;
    std::int64_t lastPlayedEpochSec = 0;
    std::uint32_t playtimeMinutes = 0U;
    std::uint64_t sizeOnDiskBytes = 0ULL;
    int releaseYear = 0;
    std::vector<std::string> genres;
    bool hasCoverArt = false;
    std::string coverEtag;
    bool hasHeroArt = false;
    std::string heroEtag;
    bool hasLogoArt = false;
    std::string logoEtag;
    bool hasIconArt = false;
    std::string iconEtag;
    std::string sessionModeHint;

    bool operator==(const LibraryAppEntry&) const = default;
};

namespace detail {

inline std::string toLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char rawCh : input) {
        const auto ch = static_cast<unsigned char>(rawCh);
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

inline std::string normalizedSortKey(const LibraryAppEntry& entry) {
    const std::string_view raw =
        entry.sortTitle.empty() ? std::string_view(entry.name) : std::string_view(entry.sortTitle);
    return toLowerAscii(raw);
}

inline bool containsInsensitive(std::string_view haystack, std::string_view needleLower) {
    if (needleLower.empty()) { return true; }
    const std::string lowerHay = toLowerAscii(haystack);
    return lowerHay.find(needleLower) != std::string::npos;
}

} // namespace detail

// True for Desktop and full-screen launchers pinned in the 16:9 top strip (D-104).
inline bool isPinnedTopEntry(const LibraryAppEntry& entry) noexcept {
    if (entry.id == "desktop" || entry.kind == "desktop" || entry.category == "desktop") {
        return true;
    }
    if (entry.category == "launcher" || entry.kind == "steamBigPicture" ||
        entry.kind == "playnite") {
        return true;
    }
    return false;
}

inline bool matchesLibrarySearch(const LibraryAppEntry& entry, std::string_view query) {
    if (query.empty()) { return true; }
    const std::string q = detail::toLowerAscii(query);
    if (detail::containsInsensitive(entry.name, q)) { return true; }
    if (!entry.sortTitle.empty() && detail::containsInsensitive(entry.sortTitle, q)) {
        return true;
    }
    if (!entry.source.empty() && detail::containsInsensitive(entry.source, q)) { return true; }
    for (const auto& genre : entry.genres) {
        if (detail::containsInsensitive(genre, q)) { return true; }
    }
    return false;
}

inline bool matchesLibraryFilterChip(const LibraryAppEntry& entry, std::string_view chip) noexcept {
    if (chip.empty() || chip == "all") { return true; }
    if (chip == "installed") { return entry.installed; }
    if (chip == "running") { return entry.running; }
    if (chip == "custom_settings") { return entry.hasCustomSettings; }
    if (chip == "favorites") { return entry.favorite; }
    return entry.source == chip;
}

inline bool compareLibraryEntries(const LibraryAppEntry& a, const LibraryAppEntry& b,
                                  LibrarySortMode mode) {
    const auto nameLess = [&]() {
        const std::string ka = detail::normalizedSortKey(a);
        const std::string kb = detail::normalizedSortKey(b);
        if (ka != kb) { return ka < kb; }
        return a.id < b.id;
    };

    switch (mode) {
    case LibrarySortMode::Name:
        return nameLess();
    case LibrarySortMode::RecentlyPlayed:
        if (a.lastPlayedEpochSec != b.lastPlayedEpochSec) {
            return a.lastPlayedEpochSec > b.lastPlayedEpochSec;
        }
        return nameLess();
    case LibrarySortMode::MostPlayed:
        if (a.playtimeMinutes != b.playtimeMinutes) {
            return a.playtimeMinutes > b.playtimeMinutes;
        }
        return nameLess();
    case LibrarySortMode::Default:
        break;
    }

    // D-104 §6.2 default sort:
    // Running desc -> Recently played desc -> Most played desc -> Name A-Z asc.
    if (a.running != b.running) { return a.running && !b.running; }
    if (a.lastPlayedEpochSec != b.lastPlayedEpochSec) {
        return a.lastPlayedEpochSec > b.lastPlayedEpochSec;
    }
    if (a.playtimeMinutes != b.playtimeMinutes) { return a.playtimeMinutes > b.playtimeMinutes; }
    return nameLess();
}

struct FilteredLibraryView {
    std::vector<LibraryAppEntry> pinnedTop; // 16:9 top strip (Desktop + launchers)
    std::vector<LibraryAppEntry> posters;   // 2:3 portrait poster grid (games/apps)
};

inline FilteredLibraryView filterAndSortLibrary(const std::vector<LibraryAppEntry>& entries,
                                                std::string_view searchQuery,
                                                std::string_view filterChip,
                                                LibrarySortMode sortMode) {
    FilteredLibraryView view;
    for (const auto& entry : entries) {
        if (entry.hidden && !entry.running) { continue; }
        if (!matchesLibraryFilterChip(entry, filterChip)) { continue; }
        if (!matchesLibrarySearch(entry, searchQuery)) { continue; }
        if (isPinnedTopEntry(entry)) {
            view.pinnedTop.push_back(entry);
        } else {
            view.posters.push_back(entry);
        }
    }

    // Keep Desktop first in pinnedTop, then running launchers, then A-Z.
    std::sort(view.pinnedTop.begin(), view.pinnedTop.end(),
              [](const LibraryAppEntry& a, const LibraryAppEntry& b) {
                  const bool aDesk =
                      (a.id == "desktop" || a.kind == "desktop" || a.category == "desktop");
                  const bool bDesk =
                      (b.id == "desktop" || b.kind == "desktop" || b.category == "desktop");
                  if (aDesk != bDesk) { return aDesk && !bDesk; }
                  if (a.running != b.running) { return a.running && !b.running; }
                  return detail::normalizedSortKey(a) < detail::normalizedSortKey(b);
              });

    std::sort(view.posters.begin(), view.posters.end(),
              [sortMode](const LibraryAppEntry& a, const LibraryAppEntry& b) {
                  return compareLibraryEntries(a, b, sortMode);
              });
    return view;
}

// Returns active source slugs present on this PC in deterministic order
// (excluding "system", which belongs to the pinned Desktop card).
inline std::vector<std::string>
collectAvailableSourceChips(const std::vector<LibraryAppEntry>& entries) {
    std::set<std::string> seen;
    for (const auto& entry : entries) {
        if (entry.hidden && !entry.running) { continue; }
        if (!entry.source.empty() && entry.source != "system") { seen.insert(entry.source); }
    }
    return {seen.begin(), seen.end()};
}

// Deterministic 1-2 character monogram for typographic fallback poster tiles (D-104).
inline std::string deterministicFallbackMonogram(std::string_view title) {
    std::string out;
    bool atWordStart = true;
    for (const char rawCh : title) {
        const auto ch = static_cast<unsigned char>(rawCh);
        if (std::isalnum(ch) != 0) {
            if (atWordStart) {
                out.push_back(static_cast<char>(std::toupper(ch)));
                if (out.size() == 2U) { break; }
                atWordStart = false;
            }
        } else {
            atWordStart = true;
        }
    }
    if (out.empty()) { return "?"; }
    return out;
}

// Deterministic FNV-1a accent bucket in [0, 5] for typographic fallback posters.
inline int deterministicFallbackAccentIndex(std::string_view key) noexcept {
    std::uint32_t hash = 2166136261U;
    for (const char rawCh : key) {
        const auto ch = static_cast<unsigned char>(rawCh);
        hash ^= static_cast<std::uint32_t>(ch);
        hash *= 16777619U;
    }
    return static_cast<int>(hash % 6U);
}

inline std::string formatPlaytimeMinutes(std::uint32_t minutes) {
    if (minutes == 0U) { return {}; }
    if (minutes < 60U) { return std::to_string(minutes) + " min"; }
    const double hours = static_cast<double>(minutes) / 60.0;
    if (hours >= 100.0) {
        const auto wholeHours = static_cast<std::uint64_t>(std::llround(hours));
        return std::to_string(wholeHours) + " h";
    }
    const auto tenths = static_cast<std::uint64_t>(std::llround(hours * 10.0));
    return std::to_string(tenths / 10ULL) + '.' + std::to_string(tenths % 10ULL) + " h";
}

inline std::string formatInstallSizeBytes(std::uint64_t bytes) {
    if (bytes == 0ULL) { return {}; }
    constexpr double kMiB = 1024.0 * 1024.0;
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    if (static_cast<double>(bytes) >= kGiB) {
        const auto tenths =
            static_cast<std::uint64_t>(std::llround((static_cast<double>(bytes) / kGiB) * 10.0));
        return std::to_string(tenths / 10ULL) + '.' + std::to_string(tenths % 10ULL) + " GB";
    }
    const double mb = std::max(1.0, static_cast<double>(bytes) / kMiB);
    const auto wholeMb = static_cast<std::uint64_t>(std::llround(mb));
    return std::to_string(wholeMb) + " MB";
}

} // namespace dish::library
