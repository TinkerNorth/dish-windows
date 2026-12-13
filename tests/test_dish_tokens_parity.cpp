// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Token parity contract: Dish's Theme palettes and UI metrics match generated
// DishTokens.h verbatim, respect the >= 12 px typography floor (D-75), and map
// Windows Contrast Theme system colours cleanly (D-46).

#include "UI/DishTokens.h"
#include "UI/Theme.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>

using dish::ui::darkPalette;
using dish::ui::lightPalette;
using dish::ui::ThemePalette;
using dish::ui::windowsContrastPalette;
using dish::ui::WindowsSystemColors;

namespace {

void checkMatchesTokenPalette(const ThemePalette& actual, const DishTokens::Palette& expected,
                              const DishTokens::ComponentPalette& comp) {
    CHECK(actual.background == expected.background);
    CHECK(actual.surface == expected.surface);
    CHECK(actual.surfaceDim == expected.surfaceDim);
    CHECK(actual.controlFill == expected.controlFill);
    CHECK(actual.onSurface == expected.onSurface);
    CHECK(actual.muted == expected.muted);
    CHECK(actual.mutedStrong == expected.mutedStrong);
    CHECK(actual.disabledFg == expected.disabled);
    CHECK(actual.disabledFill == expected.disabledFill);
    CHECK(actual.primary == expected.primary);
    CHECK(actual.primaryDark == expected.primaryStrong);
    CHECK(actual.onPrimary == expected.onPrimary);
    CHECK(actual.primaryFill == expected.primaryFill);
    CHECK(actual.onPrimaryFill == expected.onPrimaryFill);
    CHECK(actual.outline == expected.outline);
    CHECK(actual.outlineStrong == expected.outlineStrong);
    CHECK(actual.outlineSubtle == expected.outlineSubtle);
    CHECK(actual.success == expected.success);
    CHECK(actual.successFill == expected.successFill);
    CHECK(actual.warning == expected.warning);
    CHECK(actual.warningFill == expected.warningFill);
    CHECK(actual.error == expected.error);
    CHECK(actual.errorFill == expected.errorFill);
    CHECK(actual.pulse == expected.pulse);
    CHECK(actual.pulseFill == expected.pulseFill);
    CHECK(actual.glyph == expected.brandGlyph);
    CHECK(actual.scrim == expected.scrim);
    CHECK(actual.hoverWash == expected.hoverWash);
    CHECK(actual.pressWash == expected.pressWash);
    CHECK(actual.dimBackground == expected.dimBackground);
    CHECK(actual.dimText == expected.dimText);
    CHECK(actual.dimCard == expected.dimCard);
    CHECK(actual.sessionPillFill == comp.sessionPillFill);
    CHECK(actual.sessionPillText == comp.sessionPillText);
    CHECK(actual.micChipLive == comp.micChipLive);
}

} // namespace

TEST_CASE("Theme dark and light palettes match DishTokens.h verbatim", "[tokens][theme]") {
    checkMatchesTokenPalette(darkPalette(), DishTokens::kDark, DishTokens::kDarkComponents);
    checkMatchesTokenPalette(lightPalette(), DishTokens::kLight, DishTokens::kLightComponents);
}

TEST_CASE("DishTokens typography enforces the hard >= 12 px floor (D-75)", "[tokens][typography]") {
    const std::array<int, 10> sizes{
        DishTokens::Text::display.size,    DishTokens::Text::title.size,
        DishTokens::Text::heading.size,    DishTokens::Text::body.size,
        DishTokens::Text::detail.size,     DishTokens::Text::caption.size,
        DishTokens::Text::eyebrow.size,    DishTokens::Text::mono.size,
        DishTokens::Text::monoDetail.size, DishTokens::Text::numeric.size,
    };
    for (const int px : sizes) { CHECK(px >= 12); }
}

TEST_CASE("DishTokens Windows radii, motion, and shell metrics match Dish 1.0",
          "[tokens][metrics]") {
    CHECK(DishTokens::Radius::controlWindows == 4);
#ifdef Q_OS_WIN
    CHECK(DishTokens::Radius::control == 4);
#endif
    CHECK(DishTokens::Motion::disabledOpacity == Catch::Approx(0.38));
    CHECK(DishTokens::Motion::normal == 250);
    CHECK(DishTokens::Motion::busy == 1200);
    CHECK(DishTokens::Layout::windowDefaultWidth == 1040);
    CHECK(DishTokens::Layout::windowDefaultHeight == 680);
    CHECK(DishTokens::Layout::windowMinWidth == 900);
    CHECK(DishTokens::Layout::windowMinHeight == 620);
    CHECK(DishTokens::Layout::desktopCardWidth == 340);
    CHECK(DishTokens::Size::railCompact == 48);
}

TEST_CASE("Windows Contrast Theme maps all 8 Win32 system colours through DishTokens (D-46)",
          "[tokens][contrast]") {
    WindowsSystemColors sys;
    sys.window = 0xFF000000U;
    sys.windowText = 0xFFFFFFFFU;
    sys.buttonFace = 0xFF101010U;
    sys.buttonText = 0xFFFEFEFEU;
    sys.highlight = 0xFF1AEBFFU;
    sys.highlightText = 0xFF000000U;
    sys.grayText = 0xFF3FF23FU;
    sys.hotlight = 0xFFFFFF00U;

    const ThemePalette contrast = windowsContrastPalette(sys);
    const DishTokens::Palette expected = DishTokens::paletteFromWindowsSystemColors(
        sys.window, sys.windowText, sys.buttonFace, sys.buttonText, sys.highlight,
        sys.highlightText, sys.grayText);

    CHECK(contrast.background == expected.background);
    CHECK(contrast.surface == expected.surface);
    CHECK(contrast.onSurface == expected.onSurface);
    CHECK(contrast.primary == expected.primary);
    CHECK(contrast.onPrimary == expected.onPrimary);
    CHECK(contrast.primaryFill == sys.highlight);
    CHECK(contrast.onPrimaryFill == sys.highlightText);
    CHECK(contrast.disabledFg == expected.disabled);
    CHECK(contrast.outline == expected.outline);
    CHECK(contrast.hotlight == sys.hotlight);
    CHECK(contrast.sessionPillFill == sys.window);
    CHECK(contrast.sessionPillText == sys.windowText);
    CHECK(contrast.micChipLive == sys.windowText);
}
