// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-080 2D adaptive layout helpers shared between TokensBridge (QML) and
// the C++ unit test suite (dish_core links no QtQml).

#pragma once

#include "UI/DishTokens.h"

#include <algorithm>
#include <cmath>

namespace dish::ui {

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

} // namespace dish::ui
