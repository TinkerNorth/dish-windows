// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Theme.h"

#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#include <QAccessibilityHints>
#endif

#ifdef Q_OS_WIN
#include <QSettings>
#include <QVariant>
#include <windows.h>
#endif

namespace dish::ui {

namespace {

Appearance g_activeAppearance = Appearance::Dark;
bool g_contrastThemeActive = false;

#ifdef Q_OS_WIN
QRgb colorRefToRgb(COLORREF c) noexcept {
    return qRgb(static_cast<int>(GetRValue(c)), static_cast<int>(GetGValue(c)),
                static_cast<int>(GetBValue(c)));
}
#endif

} // namespace

ThemePalette paletteFromDishTokens(const DishTokens::Palette& p,
                                   const DishTokens::ComponentPalette& c, QRgb hotlight) noexcept {
    return ThemePalette{
        /*background*/ p.background,
        /*surface*/ p.surface,
        /*surfaceDim*/ p.surfaceDim,
        /*surfaceFloating*/ p.surfaceFloating,
        /*controlFill*/ p.controlFill,
        /*primary*/ p.primary,
        /*primaryDark*/ p.primaryStrong,
        /*onPrimary*/ p.onPrimary,
        /*primaryFill*/ p.primaryFill,
        /*onPrimaryFill*/ p.onPrimaryFill,
        /*onSurface*/ p.onSurface,
        /*muted*/ p.muted,
        /*outline*/ p.outline,
        /*outlineStrong*/ p.outlineStrong,
        /*outlineSubtle*/ p.outlineSubtle,
        /*success*/ p.success,
        /*successFill*/ p.successFill,
        /*error*/ p.error,
        /*errorFill*/ p.errorFill,
        /*warning*/ p.warning,
        /*warningFill*/ p.warningFill,
        /*pulse*/ p.pulse,
        /*pulseFill*/ p.pulseFill,
        /*glyph*/ p.brandGlyph,
        /*disabledFg*/ p.disabled,
        /*disabledFill*/ p.disabledFill,
        /*mutedStrong*/ p.mutedStrong,
        /*scrim*/ p.scrim,
        /*hoverWash*/ p.hoverWash,
        /*pressWash*/ p.pressWash,
        /*dimBackground*/ p.dimBackground,
        /*dimText*/ p.dimText,
        /*dimCard*/ p.dimCard,
        /*pictureGround*/ p.pictureGround,
        /*sessionPillFill*/ c.sessionPillFill,
        /*sessionPillText*/ c.sessionPillText,
        /*micChipLive*/ c.micChipLive,
        /*artScrim*/ c.artScrim,
        /*artOnScrim*/ c.artOnScrim,
        /*telemetryHudScrim*/ c.telemetryHudScrim,
        /*telemetryHudBorder*/ c.telemetryHudBorder,
        /*telemetryHudText*/ c.telemetryHudText,
        /*telemetryHudMuted*/ c.telemetryHudMuted,
        /*playOverlayScrim*/ c.playOverlayScrim,
        /*playSummonHandle*/ c.playSummonHandle,
        /*artTopScrim*/ c.artTopScrim,
        /*padArrangeScrim*/ c.padArrangeScrim,
        /*touchCursorReticle*/ c.touchCursorReticle,
        /*padOverlayFill*/ c.padOverlayFill,
        /*padOverlayStroke*/ c.padOverlayStroke,
        /*padOverlayHalo*/ c.padOverlayHalo,
        /*padOverlayActiveFill*/ c.padOverlayActiveFill,
        /*playPillSurface*/ c.playPillSurface,
        /*playPillText*/ c.playPillText,
        /*playPillMuted*/ c.playPillMuted,
        /*playPillSuccess*/ c.playPillSuccess,
        /*playPillDisabled*/ c.playPillDisabled,
        /*playPillKeySurface*/ c.playPillKeySurface,
        /*playPillBorder*/ c.playPillBorder,
        /*qrQuietZone*/ c.qrQuietZone,
        /*qrModule*/ c.qrModule,
        /*hotlight*/ hotlight,
    };
}

ThemePalette windowsContrastPalette(const WindowsSystemColors& sys) noexcept {
    const DishTokens::Palette p = DishTokens::paletteFromWindowsSystemColors(
        sys.window, sys.windowText, sys.buttonFace, sys.buttonText, sys.highlight,
        sys.highlightText, sys.grayText, sys.hotlight);
    const DishTokens::ComponentPalette c = DishTokens::componentPaletteForWindowsContrast(
        sys.window, sys.windowText, sys.highlight, sys.grayText, sys.buttonFace);
    return paletteFromDishTokens(p, c, p.hotlight);
}

const ThemePalette& darkPalette() {
    static const ThemePalette kDark = paletteFromDishTokens(
        DishTokens::kDark, DishTokens::kDarkComponents, DishTokens::kDark.primary);
    return kDark;
}

const ThemePalette& lightPalette() {
    static const ThemePalette kLight = paletteFromDishTokens(
        DishTokens::kLight, DishTokens::kLightComponents, DishTokens::kLight.primary);
    return kLight;
}

const ThemePalette& paletteFor(Appearance appearance) {
    return appearance == Appearance::Light ? lightPalette() : darkPalette();
}

const DishTokens::Shadows& activeShadows() {
    return g_activeAppearance == Appearance::Light ? DishTokens::kLightShadows
                                                   : DishTokens::kDarkShadows;
}

QRgb Theme::background = darkPalette().background;
QRgb Theme::surface = darkPalette().surface;
QRgb Theme::surfaceDim = darkPalette().surfaceDim;
QRgb Theme::surfaceFloating = darkPalette().surfaceFloating;
QRgb Theme::controlFill = darkPalette().controlFill;
QRgb Theme::primary = darkPalette().primary;
QRgb Theme::primaryDark = darkPalette().primaryDark;
QRgb Theme::onPrimary = darkPalette().onPrimary;
QRgb Theme::primaryFill = darkPalette().primaryFill;
QRgb Theme::onPrimaryFill = darkPalette().onPrimaryFill;
QRgb Theme::onSurface = darkPalette().onSurface;
QRgb Theme::muted = darkPalette().muted;
QRgb Theme::outline = darkPalette().outline;
QRgb Theme::outlineStrong = darkPalette().outlineStrong;
QRgb Theme::outlineSubtle = darkPalette().outlineSubtle;
QRgb Theme::success = darkPalette().success;
QRgb Theme::successFill = darkPalette().successFill;
QRgb Theme::error = darkPalette().error;
QRgb Theme::errorFill = darkPalette().errorFill;
QRgb Theme::warning = darkPalette().warning;
QRgb Theme::warningFill = darkPalette().warningFill;
QRgb Theme::pulse = darkPalette().pulse;
QRgb Theme::pulseFill = darkPalette().pulseFill;
QRgb Theme::glyph = darkPalette().glyph;
QRgb Theme::disabledFg = darkPalette().disabledFg;
QRgb Theme::disabledFill = darkPalette().disabledFill;
QRgb Theme::mutedStrong = darkPalette().mutedStrong;
QRgb Theme::scrim = darkPalette().scrim;
QRgb Theme::hoverWash = darkPalette().hoverWash;
QRgb Theme::pressWash = darkPalette().pressWash;
QRgb Theme::dimBackground = darkPalette().dimBackground;
QRgb Theme::dimText = darkPalette().dimText;
QRgb Theme::dimCard = darkPalette().dimCard;
QRgb Theme::pictureGround = darkPalette().pictureGround;
QRgb Theme::sessionPillFill = darkPalette().sessionPillFill;
QRgb Theme::sessionPillText = darkPalette().sessionPillText;
QRgb Theme::micChipLive = darkPalette().micChipLive;
QRgb Theme::artScrim = darkPalette().artScrim;
QRgb Theme::artOnScrim = darkPalette().artOnScrim;
QRgb Theme::telemetryHudScrim = darkPalette().telemetryHudScrim;
QRgb Theme::telemetryHudBorder = darkPalette().telemetryHudBorder;
QRgb Theme::telemetryHudText = darkPalette().telemetryHudText;
QRgb Theme::telemetryHudMuted = darkPalette().telemetryHudMuted;
QRgb Theme::playOverlayScrim = darkPalette().playOverlayScrim;
QRgb Theme::playSummonHandle = darkPalette().playSummonHandle;
QRgb Theme::artTopScrim = darkPalette().artTopScrim;
QRgb Theme::padArrangeScrim = darkPalette().padArrangeScrim;
QRgb Theme::touchCursorReticle = darkPalette().touchCursorReticle;
QRgb Theme::padOverlayFill = darkPalette().padOverlayFill;
QRgb Theme::padOverlayStroke = darkPalette().padOverlayStroke;
QRgb Theme::padOverlayHalo = darkPalette().padOverlayHalo;
QRgb Theme::padOverlayActiveFill = darkPalette().padOverlayActiveFill;
QRgb Theme::playPillSurface = darkPalette().playPillSurface;
QRgb Theme::playPillText = darkPalette().playPillText;
QRgb Theme::playPillMuted = darkPalette().playPillMuted;
QRgb Theme::playPillSuccess = darkPalette().playPillSuccess;
QRgb Theme::playPillDisabled = darkPalette().playPillDisabled;
QRgb Theme::playPillKeySurface = darkPalette().playPillKeySurface;
QRgb Theme::playPillBorder = darkPalette().playPillBorder;
QRgb Theme::qrQuietZone = darkPalette().qrQuietZone;
QRgb Theme::qrModule = darkPalette().qrModule;
QRgb Theme::hotlight = darkPalette().hotlight;

void setActivePalette(const ThemePalette& palette) {
    Theme::background = palette.background;
    Theme::surface = palette.surface;
    Theme::surfaceDim = palette.surfaceDim;
    Theme::surfaceFloating = palette.surfaceFloating;
    Theme::controlFill = palette.controlFill;
    Theme::primary = palette.primary;
    Theme::primaryDark = palette.primaryDark;
    Theme::onPrimary = palette.onPrimary;
    Theme::primaryFill = palette.primaryFill;
    Theme::onPrimaryFill = palette.onPrimaryFill;
    Theme::onSurface = palette.onSurface;
    Theme::muted = palette.muted;
    Theme::outline = palette.outline;
    Theme::outlineStrong = palette.outlineStrong;
    Theme::outlineSubtle = palette.outlineSubtle;
    Theme::success = palette.success;
    Theme::successFill = palette.successFill;
    Theme::error = palette.error;
    Theme::errorFill = palette.errorFill;
    Theme::warning = palette.warning;
    Theme::warningFill = palette.warningFill;
    Theme::pulse = palette.pulse;
    Theme::pulseFill = palette.pulseFill;
    Theme::glyph = palette.glyph;
    Theme::disabledFg = palette.disabledFg;
    Theme::disabledFill = palette.disabledFill;
    Theme::mutedStrong = palette.mutedStrong;
    Theme::scrim = palette.scrim;
    Theme::hoverWash = palette.hoverWash;
    Theme::pressWash = palette.pressWash;
    Theme::dimBackground = palette.dimBackground;
    Theme::dimText = palette.dimText;
    Theme::dimCard = palette.dimCard;
    Theme::pictureGround = palette.pictureGround;
    Theme::sessionPillFill = palette.sessionPillFill;
    Theme::sessionPillText = palette.sessionPillText;
    Theme::micChipLive = palette.micChipLive;
    Theme::artScrim = palette.artScrim;
    Theme::artOnScrim = palette.artOnScrim;
    Theme::telemetryHudScrim = palette.telemetryHudScrim;
    Theme::telemetryHudBorder = palette.telemetryHudBorder;
    Theme::telemetryHudText = palette.telemetryHudText;
    Theme::telemetryHudMuted = palette.telemetryHudMuted;
    Theme::playOverlayScrim = palette.playOverlayScrim;
    Theme::playSummonHandle = palette.playSummonHandle;
    Theme::artTopScrim = palette.artTopScrim;
    Theme::padArrangeScrim = palette.padArrangeScrim;
    Theme::touchCursorReticle = palette.touchCursorReticle;
    Theme::padOverlayFill = palette.padOverlayFill;
    Theme::padOverlayStroke = palette.padOverlayStroke;
    Theme::padOverlayHalo = palette.padOverlayHalo;
    Theme::padOverlayActiveFill = palette.padOverlayActiveFill;
    Theme::playPillSurface = palette.playPillSurface;
    Theme::playPillText = palette.playPillText;
    Theme::playPillMuted = palette.playPillMuted;
    Theme::playPillSuccess = palette.playPillSuccess;
    Theme::playPillDisabled = palette.playPillDisabled;
    Theme::playPillKeySurface = palette.playPillKeySurface;
    Theme::playPillBorder = palette.playPillBorder;
    Theme::qrQuietZone = palette.qrQuietZone;
    Theme::qrModule = palette.qrModule;
    Theme::hotlight = palette.hotlight;
}

Appearance activeAppearance() { return g_activeAppearance; }

bool contrastThemeActive() { return g_contrastThemeActive; }

void setContrastThemeActive(bool active) { g_contrastThemeActive = active; }

bool detectWindowsContrastTheme() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    if (auto* hints = QGuiApplication::styleHints()) {
        if (auto* accessibility = hints->accessibility()) {
            if (accessibility->contrastPreference() == Qt::ContrastPreference::HighContrast) {
                return true;
            }
        }
    }
#endif
#ifdef Q_OS_WIN
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) != FALSE) {
        return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0U;
    }
#endif
    return false;
}

WindowsSystemColors readWindowsSystemColors() {
    WindowsSystemColors sys;
#ifdef Q_OS_WIN
    sys.window = colorRefToRgb(GetSysColor(COLOR_WINDOW));
    sys.windowText = colorRefToRgb(GetSysColor(COLOR_WINDOWTEXT));
    sys.buttonFace = colorRefToRgb(GetSysColor(COLOR_BTNFACE));
    sys.buttonText = colorRefToRgb(GetSysColor(COLOR_BTNTEXT));
    sys.highlight = colorRefToRgb(GetSysColor(COLOR_HIGHLIGHT));
    sys.highlightText = colorRefToRgb(GetSysColor(COLOR_HIGHLIGHTTEXT));
    sys.grayText = colorRefToRgb(GetSysColor(COLOR_GRAYTEXT));
    sys.hotlight = colorRefToRgb(GetSysColor(COLOR_HOTLIGHT));
#endif
    return sys;
}

void applyApplicationStylePalette(Appearance appearance, bool contrastActive) {
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) == nullptr) { return; }
    auto* hints = QGuiApplication::styleHints();
    if (contrastActive) {
        // D-46: stand down explicit colorScheme and palette overrides so
        // FluentWinUI3 and Windows own every system colour cleanly.
        if (hints != nullptr) { hints->setColorScheme(Qt::ColorScheme::Unknown); }
        QGuiApplication::setPalette(QPalette());
        return;
    }
    if (hints != nullptr) {
        hints->setColorScheme(appearance == Appearance::Light ? Qt::ColorScheme::Light
                                                              : Qt::ColorScheme::Dark);
    }
    const ThemePalette& p = paletteFor(appearance);
    QPalette pal;
    pal.setColor(QPalette::Window, QColor::fromRgba(p.background));
    pal.setColor(QPalette::WindowText, QColor::fromRgba(p.onSurface));
    pal.setColor(QPalette::Base, QColor::fromRgba(p.surface));
    pal.setColor(QPalette::AlternateBase, QColor::fromRgba(p.surfaceDim));
    pal.setColor(QPalette::Text, QColor::fromRgba(p.onSurface));
    pal.setColor(QPalette::Button, QColor::fromRgba(p.controlFill));
    pal.setColor(QPalette::ButtonText, QColor::fromRgba(p.onSurface));
    pal.setColor(QPalette::Midlight, QColor::fromRgba(p.outline));
    pal.setColor(QPalette::Dark, QColor::fromRgba(p.outlineStrong));
    pal.setColor(QPalette::Accent, QColor::fromRgba(p.primary));
    pal.setColor(QPalette::Highlight, QColor::fromRgba(p.primary));
    pal.setColor(QPalette::HighlightedText, QColor::fromRgba(p.onPrimary));
    pal.setColor(QPalette::PlaceholderText, QColor::fromRgba(p.muted));
    pal.setColor(QPalette::Link, QColor::fromRgba(p.hotlight));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, QColor::fromRgba(p.disabledFg));
    pal.setColor(QPalette::Disabled, QPalette::Text, QColor::fromRgba(p.disabledFg));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, QColor::fromRgba(p.disabledFg));
    QGuiApplication::setPalette(pal);
}

void setActiveAppearance(Appearance appearance) {
    g_activeAppearance = appearance;
    if (g_contrastThemeActive) {
        setActivePalette(windowsContrastPalette(readWindowsSystemColors()));
    } else {
        setActivePalette(paletteFor(appearance));
    }
    applyApplicationStylePalette(appearance, g_contrastThemeActive);
}

void syncSystemContrastTheme() {
    g_contrastThemeActive = detectWindowsContrastTheme();
    setActiveAppearance(g_activeAppearance);
}

Appearance detectSystemAppearance() {
#ifdef Q_OS_WIN
    // AppsUseLightTheme is 1 for light, 0 for dark.
    QSettings personalize(
        QStringLiteral(
            "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
        QSettings::NativeFormat);
    const QVariant appsLight = personalize.value(QStringLiteral("AppsUseLightTheme"));
    if (appsLight.isValid()) {
        return appsLight.toInt() != 0 ? Appearance::Light : Appearance::Dark;
    }
#endif
    // Fall back to the Qt style hint where the registry value is missing.
    if (auto* hints = QGuiApplication::styleHints()) {
        if (hints->colorScheme() == Qt::ColorScheme::Light) { return Appearance::Light; }
        if (hints->colorScheme() == Qt::ColorScheme::Dark) { return Appearance::Dark; }
    }
    return Appearance::Dark;
}

QString hex(QRgb c) {
    return QStringLiteral("#%1%2%3")
        .arg(qRed(c), 2, 16, QLatin1Char('0'))
        .arg(qGreen(c), 2, 16, QLatin1Char('0'))
        .arg(qBlue(c), 2, 16, QLatin1Char('0'));
}

} // namespace dish::ui
