// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Token parity contract: Dish's Theme palettes and UI metrics match generated
// DishTokens.h verbatim, respect the >= 12 px typography floor (D-75), and map
// Windows Contrast Theme system colours cleanly (D-46).

#include "UI/AdaptiveLayout.h"
#include "UI/DishTokens.h"
#include "UI/Theme.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <iterator>
#include <vector>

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
    CHECK(actual.surfaceFloating == expected.surfaceFloating);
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
    CHECK(actual.pictureGround == expected.pictureGround);
    CHECK(actual.sessionPillFill == comp.sessionPillFill);
    CHECK(actual.sessionPillText == comp.sessionPillText);
    CHECK(actual.micChipLive == comp.micChipLive);
    CHECK(actual.artScrim == comp.artScrim);
    CHECK(actual.artOnScrim == comp.artOnScrim);
    CHECK(actual.playPillSurface == comp.playPillSurface);
    CHECK(actual.playPillText == comp.playPillText);
    CHECK(actual.playPillMuted == comp.playPillMuted);
    CHECK(actual.playPillSuccess == comp.playPillSuccess);
    CHECK(actual.playPillDisabled == comp.playPillDisabled);
    CHECK(actual.playPillKeySurface == comp.playPillKeySurface);
    CHECK(actual.playPillBorder == comp.playPillBorder);
    CHECK(actual.qrQuietZone == comp.qrQuietZone);
    CHECK(actual.qrModule == comp.qrModule);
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

TEST_CASE("DishTokens Windows radii, motion, and shell metrics match Dish 1.0 (D-080)",
          "[tokens][metrics]") {
    CHECK(DishTokens::Radius::controlWindows == 4);
#ifdef Q_OS_WIN
    CHECK(DishTokens::Radius::control == 4);
#endif
    CHECK(DishTokens::Motion::disabledOpacity == Catch::Approx(0.38));
    CHECK(DishTokens::Motion::normal == 250);
    CHECK(DishTokens::Motion::busy == 1200);
    CHECK(DishTokens::Size::railCompact == 48);
    CHECK(DishTokens::Size::railExpanded == 236);

    // All 16 canonical D-080 layout tokens.
    CHECK(DishTokens::Layout::windowMedium == 600);
    CHECK(DishTokens::Layout::windowExpanded == 840);
    CHECK(DishTokens::Layout::windowLarge == 1200);
    CHECK(DishTokens::Layout::windowXlarge == 1600);
    CHECK(DishTokens::Layout::windowHeightCompact == 480);
    CHECK(DishTokens::Layout::windowHeightMedium == 900);
    CHECK(DishTokens::Layout::cardMinWidth == 328);
    CHECK(DishTokens::Layout::contentMaxReading == 680);
    CHECK(DishTokens::Layout::contentMaxGrid == 1440);
    CHECK(DishTokens::Layout::sheetMaxWidth == 560);
    CHECK(DishTokens::Layout::windowMinWidth == 640);
    CHECK(DishTokens::Layout::windowMinHeight == 560);
    CHECK(DishTokens::Layout::windowDefaultWidth == 1040);
    CHECK(DishTokens::Layout::windowDefaultHeight == 660);
    CHECK(DishTokens::Layout::desktopCardWidth == 340);
    CHECK(DishTokens::Layout::setupColumn == 600);
    CHECK(DishTokens::Layout::desktopInspectorWidth == 340);
    CHECK(DishTokens::Layout::posterCardMinWidth == 156);
    CHECK(DishTokens::kDarkComponents.artScrim == 0xCC060818u);
    CHECK(DishTokens::kDarkComponents.artOnScrim == 0xFFE6ECFFu);
    CHECK(DishTokens::kLightComponents.artScrim == 0xCC060818u);
    CHECK(DishTokens::kLightComponents.artOnScrim == 0xFFE6ECFFu);
}

TEST_CASE("D-080 monotonic desktop rail auto-collapse prevents 2->1 column drops",
          "[tokens][layout][d080]") {
    // Card width scaling: 340 at 1.0x, 4 * ceil(340 * s / 4) above 1.0x.
    CHECK(dish::ui::cardWidthForScale(1.0) == 340);
    CHECK(dish::ui::cardWidthForScale(1.25) == 428);
    CHECK(dish::ui::cardWidthForScale(1.50) == 512);
    CHECK(dish::ui::cardWidthForScale(2.25) == 768);

    // Exact 1.0x boundary: 236 + 1 + 48 + (2*340 + 12) + 16 = 993 px.
    CHECK(dish::ui::railShouldAutoCollapse(640, 1.0));
    CHECK(dish::ui::railShouldAutoCollapse(900, 1.0));
    CHECK(dish::ui::railShouldAutoCollapse(992, 1.0));
    CHECK_FALSE(dish::ui::railShouldAutoCollapse(993, 1.0));
    CHECK_FALSE(dish::ui::railShouldAutoCollapse(1040, 1.0));

    // Scaled thresholds follow 2 * cardWidth(s) + cardGap monotonically.
    CHECK(dish::ui::railShouldAutoCollapse(1168, 1.25));
    CHECK_FALSE(dish::ui::railShouldAutoCollapse(1169, 1.25));
    CHECK(dish::ui::railShouldAutoCollapse(1336, 1.50));
    CHECK_FALSE(dish::ui::railShouldAutoCollapse(1337, 1.50));
    CHECK(dish::ui::railShouldAutoCollapse(1848, 2.25));
    CHECK_FALSE(dish::ui::railShouldAutoCollapse(1849, 2.25));

    // Monotonicity invariant: widening by 1 px never drops the grid column count.
    constexpr int kGap = DishTokens::Space::cardGap;
    for (const double scale : {1.0, 1.25, 1.50, 2.25}) {
        const int cardW = dish::ui::cardWidthForScale(scale);
        int prevCols = 0;
        for (int winW = DishTokens::Layout::windowMinWidth; winW <= 2560; ++winW) {
            const int railW = dish::ui::railShouldAutoCollapse(winW, scale)
                                  ? DishTokens::Size::railCompact
                                  : DishTokens::Size::railExpanded;
            const int rawCanvasW = winW - railW - 1 - (2 * DishTokens::Space::pageInset) - 16;
            const int canvasW = std::min(DishTokens::Layout::contentMaxGrid, rawCanvasW);
            const int cols = dish::ui::gridColumnCount(canvasW, cardW, kGap, 4);
            INFO("scale=" << scale << " winW=" << winW << " prevCols=" << prevCols);
            CHECK(cols >= prevCols);
            prevCols = cols;
        }
    }
}

TEST_CASE("D-080 launch dimension clamp respects screen work area and minimum floor",
          "[tokens][layout][d080]") {
    constexpr int kDefH = DishTokens::Layout::windowDefaultHeight;
    constexpr int kMinH = DishTokens::Layout::windowMinHeight;
    // 1920x1080 (work area height 1032) -> default 660.
    CHECK(dish::ui::clampLaunchDimension(kDefH, kMinH, 1032) == 660);
    // 1280x720 (work area height 672) -> 672 - 24 = 648.
    CHECK(dish::ui::clampLaunchDimension(kDefH, kMinH, 672) == 648);
    // 1366x768 at 125% (usable height 566) -> clamped to minimum floor 560.
    CHECK(dish::ui::clampLaunchDimension(kDefH, kMinH, 566) == 560);
    // Unknown/zero screen metric -> default 660.
    CHECK(dish::ui::clampLaunchDimension(kDefH, kMinH, 0) == 660);
}

TEST_CASE("D-65 / D-80 restored window geometry clamps to connected monitors and handles unplug",
          "[tokens][layout][d080]") {
    using dish::ui::clampRestoredWindowRect;
    using dish::ui::ScreenWorkArea;
    using dish::ui::WindowRect;

    const ScreenWorkArea primary{0, 0, 1920, 1040};
    const ScreenWorkArea leftSecondary{-1920, 0, 1920, 1040};
    const std::vector<ScreenWorkArea> dual{primary, leftSecondary};

    // Valid rect on primary stays put.
    const WindowRect kept = clampRestoredWindowRect(WindowRect{120, 80, 1100, 720}, dual, primary);
    const WindowRect expectedKept{120, 80, 1100, 720};
    CHECK(kept == expectedKept);

    // Valid rect on negative-X secondary monitor stays on secondary monitor.
    const WindowRect sec =
        clampRestoredWindowRect(WindowRect{-1500, 100, 1040, 660}, dual, primary);
    const WindowRect expectedSec{-1500, 100, 1040, 660};
    CHECK(sec == expectedSec);

    // Unplugged secondary monitor re-centers on primary while preserving size.
    const WindowRect unplugged =
        clampRestoredWindowRect(WindowRect{-1500, 100, 1040, 660}, {primary}, primary);
    CHECK(unplugged.width == 1040);
    CHECK(unplugged.height == 660);
    CHECK(unplugged.x == 440);
    CHECK(unplugged.y == 190);

    // Oversized saved window clamps to work area; undersized clamps to min bounds.
    const WindowRect huge =
        clampRestoredWindowRect(WindowRect{500, 300, 3000, 2000}, {primary}, primary);
    const WindowRect expectedHuge{0, 0, 1920, 1040};
    CHECK(huge == expectedHuge);

    const WindowRect tiny =
        clampRestoredWindowRect(WindowRect{100, 100, 200, 200}, {primary}, primary);
    const WindowRect expectedTiny{100, 100, DishTokens::Layout::windowMinWidth,
                                  DishTokens::Layout::windowMinHeight};
    CHECK(tiny == expectedTiny);

    // Invalid saved geometry returns centered launch default.
    const WindowRect fresh = clampRestoredWindowRect(WindowRect{}, {primary}, primary);
    CHECK(fresh.width == DishTokens::Layout::windowDefaultWidth);
    CHECK(fresh.height == DishTokens::Layout::windowDefaultHeight);
    CHECK(fresh.x >= primary.x);
    CHECK(fresh.y >= primary.y);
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
    CHECK(contrast.surfaceFloating == expected.surface);
    CHECK(contrast.onSurface == expected.onSurface);
    CHECK(contrast.primary == expected.primary);
    CHECK(contrast.onPrimary == expected.onPrimary);
    CHECK(contrast.primaryFill == sys.highlight);
    CHECK(contrast.onPrimaryFill == sys.highlightText);
    CHECK(contrast.disabledFg == expected.disabled);
    CHECK(contrast.outline == expected.outline);
    CHECK(contrast.pictureGround == 0xFF000000U);
    CHECK(contrast.hotlight == sys.hotlight);
    CHECK(contrast.sessionPillFill == sys.window);
    CHECK(contrast.sessionPillText == sys.windowText);
    CHECK(contrast.micChipLive == sys.windowText);
    CHECK(contrast.artScrim == sys.window);
    CHECK(contrast.artOnScrim == sys.windowText);
    // Wave 0 high-contrast mutedStrong inversion fix: mutedStrong tracks windowText, not grayText.
    CHECK(contrast.mutedStrong == sys.windowText);

    // Telemetry HUD & play overlay tokens + 8-stop fallback artwork palette match DishTokens.h.
    CHECK(std::size(DishTokens::kFallbackPalette) == 8U);
    const ThemePalette dark = darkPalette();
    CHECK(dark.telemetryHudScrim == DishTokens::kDarkComponents.telemetryHudScrim);
    CHECK(dark.telemetryHudBorder == DishTokens::kDarkComponents.telemetryHudBorder);
    CHECK(dark.telemetryHudText == DishTokens::kDarkComponents.telemetryHudText);
    CHECK(dark.telemetryHudMuted == DishTokens::kDarkComponents.telemetryHudMuted);
    CHECK(dark.playOverlayScrim == DishTokens::kDarkComponents.playOverlayScrim);
    CHECK(dark.playSummonHandle == DishTokens::kDarkComponents.playSummonHandle);
    CHECK(dark.artTopScrim == DishTokens::kDarkComponents.artTopScrim);
    CHECK(dark.padArrangeScrim == DishTokens::kDarkComponents.padArrangeScrim);
    CHECK(dark.touchCursorReticle == DishTokens::kDarkComponents.touchCursorReticle);
    CHECK(dark.padOverlayFill == DishTokens::kDarkComponents.padOverlayFill);
    CHECK(dark.padOverlayStroke == DishTokens::kDarkComponents.padOverlayStroke);
    CHECK(dark.padOverlayHalo == DishTokens::kDarkComponents.padOverlayHalo);
    CHECK(dark.padOverlayActiveFill == DishTokens::kDarkComponents.padOverlayActiveFill);
    CHECK(dark.playPillSurface == 0xEB0C1027u);
    CHECK(dark.playPillSuccess == 0xFF4ADE80u);
    CHECK(dark.playPillDisabled == 0xFF6C7799u);
    CHECK(dark.playPillKeySurface == 0xFF242B3Du);
    CHECK(dark.qrQuietZone == 0xFFFFFFFFu);
    CHECK(dark.qrModule == 0xFF000000u);

    // Light Mode MUST preserve dark-cinema playPill tokens verbatim (DRIFT-019, D-110).
    const ThemePalette light = lightPalette();
    CHECK(light.playPillSurface == DishTokens::kDarkComponents.playPillSurface);
    CHECK(light.playPillText == DishTokens::kDarkComponents.playPillText);
    CHECK(light.playPillMuted == DishTokens::kDarkComponents.playPillMuted);
    CHECK(light.playPillSuccess == DishTokens::kDarkComponents.playPillSuccess);
    CHECK(light.playPillDisabled == DishTokens::kDarkComponents.playPillDisabled);
    CHECK(light.playPillKeySurface == DishTokens::kDarkComponents.playPillKeySurface);
    CHECK(light.playPillBorder == DishTokens::kDarkComponents.playPillBorder);

    // 5-arg Windows Contrast Theme component mapping (ERR-UX-03).
    CHECK(contrast.playPillSurface == sys.window);
    CHECK(contrast.playPillText == sys.windowText);
    CHECK(contrast.playPillSuccess == sys.highlight);
    CHECK(contrast.playPillDisabled == sys.grayText);
    CHECK(contrast.playPillKeySurface == sys.buttonFace);
    CHECK(contrast.playPillBorder == sys.windowText);
    CHECK(contrast.qrQuietZone == 0xFFFFFFFFu);
    CHECK(contrast.qrModule == 0xFF000000u);
}

TEST_CASE("DishTokens D-082 floating surface, radius, bar width, and shadows match Dish 1.0",
          "[tokens][d82]") {
    CHECK(DishTokens::Radius::floating == 24);
    CHECK(DishTokens::Layout::floatingBarMaxWidth == 520);
    CHECK(DishTokens::kDark.surfaceFloating != DishTokens::kLight.surfaceFloating);
    CHECK(DishTokens::kLightComponents.micChipLive == 0xFF9C271Bu);

    const dish::ui::Appearance previousAppearance = dish::ui::activeAppearance();
    dish::ui::setActiveAppearance(dish::ui::Appearance::Dark);
    CHECK(dish::ui::activeShadows().floating.blur == DishTokens::kDarkShadows.floating.blur);
    CHECK(dish::ui::activeShadows().floating.y == DishTokens::kDarkShadows.floating.y);
    CHECK(dish::ui::activeShadows().floating.color == DishTokens::kDarkShadows.floating.color);
    CHECK(dish::ui::activeShadows().overlay.blur == DishTokens::kDarkShadows.overlay.blur);
    CHECK(dish::ui::activeShadows().overlay.color == DishTokens::kDarkShadows.overlay.color);

    dish::ui::setActiveAppearance(dish::ui::Appearance::Light);
    CHECK(dish::ui::activeShadows().floating.blur == DishTokens::kLightShadows.floating.blur);
    CHECK(dish::ui::activeShadows().floating.y == DishTokens::kLightShadows.floating.y);
    CHECK(dish::ui::activeShadows().floating.color == DishTokens::kLightShadows.floating.color);
    CHECK(dish::ui::activeShadows().overlay.blur == DishTokens::kLightShadows.overlay.blur);
    CHECK(dish::ui::activeShadows().overlay.color == DishTokens::kLightShadows.overlay.color);

    dish::ui::setActiveAppearance(previousAppearance);
}
