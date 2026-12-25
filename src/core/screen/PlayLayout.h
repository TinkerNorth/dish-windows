// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free D-91 & D-94 desktop layout math:
// - Play card fixed box height, app row height, and tile horizontal inset per
//   DPI text-scale step (matching dish-design/renderers/qtkit.py exactly).
// - Dedicated Play window opening and restored bounds clamping (1280x720
//   default clamped to 85% of the host monitor's work area preserving 16:9,
//   480x270 minimum floor).

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dish::screen {

inline constexpr int kPlayWindowDefaultWidth = 1280;
inline constexpr int kPlayWindowDefaultHeight = 720;
inline constexpr int kPlayWindowMinWidth = 480;
inline constexpr int kPlayWindowMinHeight = 270;
inline constexpr double kPlayWindowMaxWorkFraction = 0.85;

struct PlayWindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    constexpr bool operator==(const PlayWindowRect&) const = default;
};

struct PlayScreenWorkArea {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    constexpr bool valid() const noexcept { return width > 0 && height > 0; }
};

namespace detail {

inline int qtkitLineHeight(int baseLh, double scale) noexcept {
    const double scaled = (static_cast<double>(baseLh) * scale) / 2.0 - 1e-9;
    return 2 * static_cast<int>(std::ceil(scaled));
}

} // namespace detail

// Exact dish-design/renderers/qtkit.py `box(s)["app_side"]`:
// round(8 * s) -> 8, 10, 12, 14, 16, 18 across 1.00..2.25.
inline int playTileSidePaddingForScale(double scale) noexcept {
    const double s = std::clamp(scale, 1.0, 2.25);
    return static_cast<int>(std::lround(8.0 * s));
}

// Exact dish-design/renderers/qtkit.py `box(s)["app"]`:
// 2 * 8 + 24 + 4 + 2 * line(16).
inline int playAppRowHeightForScale(double scale) noexcept {
    const double s = std::clamp(scale, 1.0, 2.25);
    constexpr int kAppPad = 8;
    constexpr int kAppGlyph = 24;
    constexpr int kAppGap = 4;
    const int lhDetail = detail::qtkitLineHeight(16, s);
    return (2 * kAppPad) + kAppGlyph + kAppGap + (2 * lhDetail);
}

// Exact dish-design/renderers/qtkit.py `box(s)["play"]`:
// [206, 230, 252, 276, 296, 320] across [1.00, 1.25, 1.50, 1.75, 2.00, 2.25].
inline int playCardHeightForScale(double scale) noexcept {
    const double s = std::clamp(scale, 1.0, 2.25);
    constexpr int kBorder = 1;
    constexpr int kPad = 16;
    const int lhName = detail::qtkitLineHeight(22, s);
    const int lhBody = detail::qtkitLineHeight(20, s);
    const int lhDetail = detail::qtkitLineHeight(16, s);
    const int control = std::max(32, lhBody + 12);
    const int band = control + 8;
    const int head = lhName + 2 + lhDetail;
    const int appRow = playAppRowHeightForScale(s);
    return kBorder + kPad + head + 8 + band + 8 + appRow + kPad + kBorder;
}

// D-94: Opens centered on the display holding the main window at 1280x720
// clamped to 85% of that display's available work area while preserving 16:9,
// floor 480x270. Restores clamped windowed size across openings.
inline PlayWindowRect clampPlayWindowRect(const PlayWindowRect& saved,
                                          const std::vector<PlayScreenWorkArea>& screens,
                                          const PlayScreenWorkArea& hostWindowScreen) noexcept {
    const auto resolveFallback = [&]() -> PlayScreenWorkArea {
        if (hostWindowScreen.valid()) { return hostWindowScreen; }
        for (const auto& s : screens) {
            if (s.valid()) { return s; }
        }
        return PlayScreenWorkArea{0, 0, kPlayWindowDefaultWidth, kPlayWindowDefaultHeight};
    };

    const auto centeredDefault = [&](const PlayScreenWorkArea& work) -> PlayWindowRect {
        const double maxW = static_cast<double>(work.width) * kPlayWindowMaxWorkFraction;
        const double maxH = static_cast<double>(work.height) * kPlayWindowMaxWorkFraction;
        const double scaleW = maxW / static_cast<double>(kPlayWindowDefaultWidth);
        const double scaleH = maxH / static_cast<double>(kPlayWindowDefaultHeight);
        const double fitScale = std::min({1.0, scaleW, scaleH});

        int w =
            static_cast<int>(std::floor(static_cast<double>(kPlayWindowDefaultWidth) * fitScale));
        int h =
            static_cast<int>(std::floor(static_cast<double>(kPlayWindowDefaultHeight) * fitScale));
        w = std::clamp(w, std::min(kPlayWindowMinWidth, work.width), work.width);
        h = std::clamp(h, std::min(kPlayWindowMinHeight, work.height), work.height);
        const int x = work.x + std::max(0, (work.width - w) / 2);
        const int y = work.y + std::max(0, (work.height - h) / 2);
        return PlayWindowRect{x, y, w, h};
    };

    const PlayScreenWorkArea fallbackWork = resolveFallback();
    if (saved.width <= 0 || saved.height <= 0) { return centeredDefault(fallbackWork); }

    constexpr int kMinOverlapW = 64;
    constexpr int kMinOverlapH = 40;
    std::int64_t bestArea = 0;
    PlayScreenWorkArea bestScreen{};
    bool foundOverlap = false;

    const auto checkScreen = [&](const PlayScreenWorkArea& screen) {
        if (!screen.valid()) { return; }
        const int left = std::max(saved.x, screen.x);
        const int top = std::max(saved.y, screen.y);
        const int right = std::min(saved.x + saved.width, screen.x + screen.width);
        const int bottom = std::min(saved.y + saved.height, screen.y + screen.height);
        const int overlapW = right - left;
        const int overlapH = bottom - top;
        if (overlapW < kMinOverlapW || overlapH < kMinOverlapH) { return; }
        const auto area = static_cast<std::int64_t>(overlapW) * overlapH;
        if (area > bestArea) {
            bestArea = area;
            bestScreen = screen;
            foundOverlap = true;
        }
    };

    for (const auto& s : screens) { checkScreen(s); }
    if (!foundOverlap) { checkScreen(hostWindowScreen); }

    const PlayScreenWorkArea target = foundOverlap ? bestScreen : fallbackWork;
    const int minW = std::min(kPlayWindowMinWidth, target.width);
    const int minH = std::min(kPlayWindowMinHeight, target.height);
    const int clampedW = std::clamp(saved.width, minW, target.width);
    const int clampedH = std::clamp(saved.height, minH, target.height);

    if (!foundOverlap) {
        const int x = target.x + std::max(0, (target.width - clampedW) / 2);
        const int y = target.y + std::max(0, (target.height - clampedH) / 2);
        return PlayWindowRect{x, y, clampedW, clampedH};
    }

    const int maxX = target.x + std::max(0, target.width - clampedW);
    const int maxY = target.y + std::max(0, target.height - clampedH);
    const int clampedX = std::clamp(saved.x, target.x, maxX);
    const int clampedY = std::clamp(saved.y, target.y, maxY);
    return PlayWindowRect{clampedX, clampedY, clampedW, clampedH};
}

} // namespace dish::screen
