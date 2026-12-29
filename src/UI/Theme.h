// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Colour tokens backed directly by the generated DishTokens.h header (Dish 1.0)
// and Windows Contrast Themes (D-46). No hand-copied colour hexes live here.

#pragma once

#include "UI/DishTokens.h"

#include <QColor>
#include <QString>

#include <cstdint>

namespace dish::ui {

// The eight Win32 GetSysColor values read when a Windows Contrast Theme is active (D-46).
struct WindowsSystemColors {
    QRgb window = 0xFF000000U;
    QRgb windowText = 0xFFFFFFFFU;
    QRgb buttonFace = 0xFF000000U;
    QRgb buttonText = 0xFFFFFFFFU;
    QRgb highlight = 0xFF1AEBFFU;
    QRgb highlightText = 0xFF000000U;
    QRgb grayText = 0xFF3FF23FU;
    QRgb hotlight = 0xFFFFFF00U;
};

struct ThemePalette {
    QRgb background;
    QRgb surface;
    QRgb surfaceDim;
    QRgb surfaceFloating;
    QRgb controlFill;
    QRgb primary;
    QRgb primaryDark;
    QRgb onPrimary;
    QRgb primaryFill;
    QRgb onPrimaryFill;
    QRgb onSurface;
    QRgb muted;
    QRgb outline;
    QRgb outlineStrong;
    QRgb outlineSubtle;
    QRgb success;
    QRgb successFill;
    QRgb error;
    QRgb errorFill;
    QRgb warning;
    QRgb warningFill;
    QRgb pulse;
    QRgb pulseFill;
    QRgb glyph;
    QRgb disabledFg;
    QRgb disabledFill;
    QRgb mutedStrong;
    QRgb scrim;
    QRgb hoverWash;
    QRgb pressWash;
    QRgb dimBackground;
    QRgb dimText;
    QRgb dimCard;
    QRgb pictureGround;
    QRgb sessionPillFill;
    QRgb sessionPillText;
    QRgb micChipLive;
    QRgb artScrim;
    QRgb artOnScrim;
    QRgb telemetryHudScrim;
    QRgb telemetryHudBorder;
    QRgb telemetryHudText;
    QRgb telemetryHudMuted;
    QRgb playOverlayScrim;
    QRgb playSummonHandle;
    QRgb artTopScrim;
    QRgb padArrangeScrim;
    QRgb touchCursorReticle;
    QRgb padOverlayFill;
    QRgb padOverlayStroke;
    QRgb padOverlayHalo;
    QRgb padOverlayActiveFill;
    QRgb playPillSurface;
    QRgb playPillText;
    QRgb playPillMuted;
    QRgb playPillSuccess;
    QRgb playPillDisabled;
    QRgb playPillKeySurface;
    QRgb playPillBorder;
    QRgb qrQuietZone;
    QRgb qrModule;
    QRgb hotlight;
};

// The resolved half of ThemeMode: System is resolved to one of these before a
// palette is selected (unless a Windows Contrast Theme owns the colours).
enum class Appearance : std::uint8_t { Dark, Light };

ThemePalette paletteFromDishTokens(const DishTokens::Palette& palette,
                                   const DishTokens::ComponentPalette& components,
                                   QRgb hotlight) noexcept;
ThemePalette windowsContrastPalette(const WindowsSystemColors& sys) noexcept;

const ThemePalette& darkPalette();
const ThemePalette& lightPalette();
const ThemePalette& paletteFor(Appearance appearance);
const DishTokens::Shadows& activeShadows();

struct Theme {
    // Non-const statics aliasing the ACTIVE palette's fields, so call sites
    // resolve to the currently-applied appearance or active Windows Contrast Theme.
    static QRgb background;
    static QRgb surface;
    static QRgb surfaceDim;
    static QRgb surfaceFloating;
    static QRgb controlFill;
    static QRgb primary;
    static QRgb primaryDark;
    static QRgb onPrimary;
    static QRgb primaryFill;
    static QRgb onPrimaryFill;
    static QRgb onSurface;
    static QRgb muted;
    static QRgb outline;
    static QRgb outlineStrong;
    static QRgb outlineSubtle;
    static QRgb success;
    static QRgb successFill;
    static QRgb error;
    static QRgb errorFill;
    static QRgb warning;
    static QRgb warningFill;
    static QRgb pulse;
    static QRgb pulseFill;
    static QRgb glyph;
    static QRgb disabledFg;
    static QRgb disabledFill;
    static QRgb mutedStrong;
    static QRgb scrim;
    static QRgb hoverWash;
    static QRgb pressWash;
    static QRgb dimBackground;
    static QRgb dimText;
    static QRgb dimCard;
    static QRgb pictureGround;
    static QRgb sessionPillFill;
    static QRgb sessionPillText;
    static QRgb micChipLive;
    static QRgb artScrim;
    static QRgb artOnScrim;
    static QRgb telemetryHudScrim;
    static QRgb telemetryHudBorder;
    static QRgb telemetryHudText;
    static QRgb telemetryHudMuted;
    static QRgb playOverlayScrim;
    static QRgb playSummonHandle;
    static QRgb artTopScrim;
    static QRgb padArrangeScrim;
    static QRgb touchCursorReticle;
    static QRgb padOverlayFill;
    static QRgb padOverlayStroke;
    static QRgb padOverlayHalo;
    static QRgb padOverlayActiveFill;
    static QRgb playPillSurface;
    static QRgb playPillText;
    static QRgb playPillMuted;
    static QRgb playPillSuccess;
    static QRgb playPillDisabled;
    static QRgb playPillKeySurface;
    static QRgb playPillBorder;
    static QRgb qrQuietZone;
    static QRgb qrModule;
    static QRgb hotlight;
};

// Swaps the Theme::* tokens. Callers must re-read them: the QML ThemeBridge
// does so on refresh(), and the native chrome flips its immersive-dark attribute.
void setActivePalette(const ThemePalette& palette);

Appearance activeAppearance();
void setActiveAppearance(Appearance appearance);

// Windows Contrast Themes (D-46). When active, Dish maps GetSysColor through
// DishTokens::paletteFromWindowsSystemColors and stands down Qt palette /
// color-scheme overrides so Windows owns every system colour.
bool detectWindowsContrastTheme();
WindowsSystemColors readWindowsSystemColors();
bool contrastThemeActive();
void setContrastThemeActive(bool active);
void syncSystemContrastTheme();
void applyApplicationStylePalette(Appearance appearance, bool contrastActive);

// The OS appearance-preference seam. Injected as a std::function in tests so
// System resolution can be driven without touching the real registry.
Appearance detectSystemAppearance();

QString hex(QRgb c);

} // namespace dish::ui
