// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-080 2D adaptive layout helpers shared between TokensBridge (QML) and
// the C++ unit test suite (dish_core links no QtQml).

#pragma once

#include "UI/DishTokens.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dish::ui {

struct WindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    constexpr bool operator==(const WindowRect&) const = default;
};

struct ScreenWorkArea {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    constexpr bool valid() const noexcept { return width > 0 && height > 0; }
};

// D-40 / qt-kit.md: 340 at 1.0x, else 4 * ceil(340 * s / 4).
inline int cardWidthForScale(double scale) noexcept {
    if (scale <= 1.0001) { return DishTokens::Layout::desktopCardWidth; }
    const double raw = static_cast<double>(DishTokens::Layout::desktopCardWidth) * scale;
    return 4 * static_cast<int>(std::ceil(raw / 4.0));
}

// D-080 Law 1 (amending D-65): monotonic reactive desktop rail auto-collapse.
// Collapses the 236 px rail to 48 px whenever content space beside the expanded
// rail cannot fit two full cards plus gap (or 640 px):
//   windowWidth - railExpanded - 1 - 2 * pageInset - scrollbar <
//       max(2 * cardWidth(scale) + cardGap, 640)
// At 1.00x: 2 * 340 + 12 = 692 -> threshold 236 + 1 + 48 + 692 + 16 = 993 px.
inline bool railShouldAutoCollapse(int windowWidth, double scale,
                                   int scrollbarWidth = 16) noexcept {
    const int available = windowWidth - DishTokens::Size::railExpanded - 1 -
                          (2 * DishTokens::Space::pageInset) - scrollbarWidth;
    const int twoCards = (2 * cardWidthForScale(scale)) + DishTokens::Space::cardGap;
    return available < std::max(twoCards, 640);
}

// D-080 Law 1: Content-Space Grid Law.
// columns = clamp(floor((availableCanvasWidth + cardGap) / (cardMinWidth + cardGap)), 1, maxCols).
constexpr int gridColumnCount(int availableCanvasWidth, int cardMinWidth, int cardGap,
                              int maxColumns) noexcept {
    const int stride = cardMinWidth + cardGap;
    if (stride <= 0 || maxColumns <= 1) { return 1; }
    const int raw = (availableCanvasWidth + cardGap) / stride;
    return std::clamp(raw, 1, maxColumns);
}

// D-080 Law 5: desktop launch dimension clamped to available screen work area minus inset.
constexpr int clampLaunchDimension(int defaultSize, int minSize, int availableScreenSize,
                                   int margin = DishTokens::Space::pageInset) noexcept {
    if (availableScreenSize <= 0) { return std::max(minSize, defaultSize); }
    const int capped = std::min(defaultSize, availableScreenSize - margin);
    return std::max(minSize, capped);
}

// D-65 / D-80: Clamps a persisted desktop window rect to the monitor work area
// it overlaps most (or centers on the primary monitor if the previous monitor
// was disconnected or saved geometry is invalid). Guarantees the restored
// window is at least (minWidth, minHeight) and fits fully inside the work area
// so the title bar is never stranded off-screen.
inline WindowRect
clampRestoredWindowRect(const WindowRect& saved, const std::vector<ScreenWorkArea>& screens,
                        const ScreenWorkArea& primaryScreen,
                        int minWidth = DishTokens::Layout::windowMinWidth,
                        int minHeight = DishTokens::Layout::windowMinHeight,
                        int defaultWidth = DishTokens::Layout::windowDefaultWidth,
                        int defaultHeight = DishTokens::Layout::windowDefaultHeight) noexcept {
    const auto resolveTargetWork = [&]() -> ScreenWorkArea {
        if (primaryScreen.valid()) { return primaryScreen; }
        for (const auto& screen : screens) {
            if (screen.valid()) { return screen; }
        }
        return ScreenWorkArea{0, 0, std::max(minWidth, defaultWidth),
                              std::max(minHeight, defaultHeight)};
    };

    const auto centeredDefault = [&](const ScreenWorkArea& work) -> WindowRect {
        const int w = clampLaunchDimension(defaultWidth, minWidth, work.width);
        const int h = clampLaunchDimension(defaultHeight, minHeight, work.height);
        const int x = work.x + std::max(0, (work.width - w) / 2);
        const int y = work.y + std::max(0, (work.height - h) / 2);
        return WindowRect{x, y, w, h};
    };

    const ScreenWorkArea fallbackWork = resolveTargetWork();
    if (saved.width <= 0 || saved.height <= 0) { return centeredDefault(fallbackWork); }

    constexpr int kMinOverlapW = 64;
    constexpr int kMinOverlapH = 40;
    std::int64_t bestArea = 0;
    ScreenWorkArea bestScreen{};
    bool foundOverlap = false;

    const auto checkScreen = [&](const ScreenWorkArea& screen) {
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

    for (const auto& screen : screens) { checkScreen(screen); }
    if (!foundOverlap) { checkScreen(primaryScreen); }

    const ScreenWorkArea target = foundOverlap ? bestScreen : fallbackWork;
    const int maxW = std::max(minWidth, target.width);
    const int maxH = std::max(minHeight, target.height);
    const int clampedW = std::clamp(saved.width, minWidth, maxW);
    const int clampedH = std::clamp(saved.height, minHeight, maxH);

    if (!foundOverlap) {
        const int x = target.x + std::max(0, (target.width - clampedW) / 2);
        const int y = target.y + std::max(0, (target.height - clampedH) / 2);
        return WindowRect{x, y, clampedW, clampedH};
    }

    const int maxX = target.x + std::max(0, target.width - clampedW);
    const int maxY = target.y + std::max(0, target.height - clampedH);
    const int clampedX = std::clamp(saved.x, target.x, maxX);
    const int clampedY = std::clamp(saved.y, target.y, maxY);
    return WindowRect{clampedX, clampedY, clampedW, clampedH};
}

} // namespace dish::ui
