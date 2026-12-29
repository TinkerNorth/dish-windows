// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/ThemeBridge.h"

#include "UI/Theme.h"

namespace dish::chrome {

namespace {

QColor withAlphaF(QRgb base, qreal alpha) {
    QColor c = QColor::fromRgba(base);
    c.setAlphaF(static_cast<float>(qBound(0.0, alpha, 1.0)));
    return c;
}

} // namespace

ThemeBridge::ThemeBridge(QObject* parent) : QObject(parent) {}

QColor ThemeBridge::background() const { return QColor::fromRgba(dish::ui::Theme::background); }
QColor ThemeBridge::surface() const { return QColor::fromRgba(dish::ui::Theme::surface); }
QColor ThemeBridge::surfaceDim() const { return QColor::fromRgba(dish::ui::Theme::surfaceDim); }
QColor ThemeBridge::surfaceFloating() const {
    return QColor::fromRgba(dish::ui::Theme::surfaceFloating);
}
QColor ThemeBridge::controlFill() const { return QColor::fromRgba(dish::ui::Theme::controlFill); }
QColor ThemeBridge::primary() const { return QColor::fromRgba(dish::ui::Theme::primary); }
QColor ThemeBridge::primaryDark() const { return QColor::fromRgba(dish::ui::Theme::primaryDark); }
QColor ThemeBridge::onPrimary() const { return QColor::fromRgba(dish::ui::Theme::onPrimary); }
QColor ThemeBridge::primaryFill() const { return QColor::fromRgba(dish::ui::Theme::primaryFill); }
QColor ThemeBridge::onPrimaryFill() const {
    return QColor::fromRgba(dish::ui::Theme::onPrimaryFill);
}
QColor ThemeBridge::onSurface() const { return QColor::fromRgba(dish::ui::Theme::onSurface); }
QColor ThemeBridge::muted() const { return QColor::fromRgba(dish::ui::Theme::muted); }
QColor ThemeBridge::outline() const { return QColor::fromRgba(dish::ui::Theme::outline); }
QColor ThemeBridge::outlineStrong() const {
    return QColor::fromRgba(dish::ui::Theme::outlineStrong);
}
QColor ThemeBridge::outlineSubtle() const {
    return QColor::fromRgba(dish::ui::Theme::outlineSubtle);
}
QColor ThemeBridge::success() const { return QColor::fromRgba(dish::ui::Theme::success); }
QColor ThemeBridge::successFill() const { return QColor::fromRgba(dish::ui::Theme::successFill); }
QColor ThemeBridge::error() const { return QColor::fromRgba(dish::ui::Theme::error); }
QColor ThemeBridge::errorFill() const { return QColor::fromRgba(dish::ui::Theme::errorFill); }
QColor ThemeBridge::warning() const { return QColor::fromRgba(dish::ui::Theme::warning); }
QColor ThemeBridge::warningFill() const { return QColor::fromRgba(dish::ui::Theme::warningFill); }
QColor ThemeBridge::glyph() const { return QColor::fromRgba(dish::ui::Theme::glyph); }
bool ThemeBridge::glyphTinted() const {
    return dish::ui::Theme::glyph != DishTokens::kDark.brandGlyph;
}
QColor ThemeBridge::disabledFg() const { return QColor::fromRgba(dish::ui::Theme::disabledFg); }
QColor ThemeBridge::disabledFill() const { return QColor::fromRgba(dish::ui::Theme::disabledFill); }
QColor ThemeBridge::mutedStrong() const { return QColor::fromRgba(dish::ui::Theme::mutedStrong); }

QColor ThemeBridge::primaryHover() const {
    if (dish::ui::contrastThemeActive()) { return hoverWash(); }
    return withAlphaF(dish::ui::Theme::primary, DishTokens::Motion::hoverOpacity);
}

QColor ThemeBridge::primaryPress() const {
    if (dish::ui::contrastThemeActive()) { return pressWash(); }
    return withAlphaF(dish::ui::Theme::primary, DishTokens::Motion::pressedOpacity);
}

QColor ThemeBridge::accentWash24() const {
    if (dish::ui::contrastThemeActive()) { return hoverWash(); }
    return withAlphaF(dish::ui::Theme::primary, DishTokens::Motion::draggedOpacity);
}

QColor ThemeBridge::hoverWash() const { return QColor::fromRgba(dish::ui::Theme::hoverWash); }
QColor ThemeBridge::pressWash() const { return QColor::fromRgba(dish::ui::Theme::pressWash); }
QColor ThemeBridge::scrim() const { return QColor::fromRgba(dish::ui::Theme::scrim); }

QColor ThemeBridge::focusRing() const { return QColor::fromRgba(dish::ui::Theme::onSurface); }

QColor ThemeBridge::pulse() const { return QColor::fromRgba(dish::ui::Theme::pulse); }
QColor ThemeBridge::pulseFill() const { return QColor::fromRgba(dish::ui::Theme::pulseFill); }

QColor ThemeBridge::pulseEdge() const {
    if (dish::ui::contrastThemeActive()) { return QColor::fromRgba(dish::ui::Theme::outline); }
    return withAlphaF(dish::ui::Theme::pulse, 0.35);
}

QColor ThemeBridge::dimBackground() const {
    return QColor::fromRgba(dish::ui::Theme::dimBackground);
}
QColor ThemeBridge::dimText() const { return QColor::fromRgba(dish::ui::Theme::dimText); }
QColor ThemeBridge::dimCard() const { return QColor::fromRgba(dish::ui::Theme::dimCard); }
QColor ThemeBridge::pictureGround() const {
    return QColor::fromRgba(dish::ui::Theme::pictureGround);
}
QColor ThemeBridge::playPillSurface() const {
    return QColor::fromRgba(dish::ui::Theme::playPillSurface);
}
QColor ThemeBridge::playPillBorder() const {
    return QColor::fromRgba(dish::ui::Theme::playPillBorder);
}
QColor ThemeBridge::playPillText() const { return QColor::fromRgba(dish::ui::Theme::playPillText); }
QColor ThemeBridge::playPillMuted() const {
    return QColor::fromRgba(dish::ui::Theme::playPillMuted);
}
QColor ThemeBridge::playPillSuccess() const {
    return QColor::fromRgba(dish::ui::Theme::playPillSuccess);
}
QColor ThemeBridge::playPillDisabled() const {
    return QColor::fromRgba(dish::ui::Theme::playPillDisabled);
}
QColor ThemeBridge::playPillKeySurface() const {
    return QColor::fromRgba(dish::ui::Theme::playPillKeySurface);
}
QColor ThemeBridge::playPillHover() const {
    return dish::ui::contrastThemeActive() ? hoverWash()
                                           : QColor::fromRgba(DishTokens::kDark.hoverWash);
}
QColor ThemeBridge::playPillPrimary() const {
    return dish::ui::contrastThemeActive() ? primary()
                                           : QColor::fromRgba(DishTokens::kDark.primary);
}
QColor ThemeBridge::playPillWarning() const {
    return dish::ui::contrastThemeActive() ? warning()
                                           : QColor::fromRgba(DishTokens::kDark.warning);
}
QColor ThemeBridge::playPillError() const {
    return dish::ui::contrastThemeActive() ? error() : QColor::fromRgba(DishTokens::kDark.error);
}
QColor ThemeBridge::playPillActiveFill() const {
    return dish::ui::contrastThemeActive() ? primaryFill()
                                           : withAlphaF(DishTokens::kDark.primary, 0.22);
}
QColor ThemeBridge::playPillErrorFill() const {
    return dish::ui::contrastThemeActive() ? errorFill()
                                           : withAlphaF(DishTokens::kDark.error, 0.20);
}
QColor ThemeBridge::qrQuietZone() const { return QColor::fromRgba(dish::ui::Theme::qrQuietZone); }
QColor ThemeBridge::qrModule() const { return QColor::fromRgba(dish::ui::Theme::qrModule); }
QColor ThemeBridge::playTelemetrySurface() const { return telemetryHudScrim(); }
QColor ThemeBridge::playTelemetryBorder() const { return telemetryHudBorder(); }
QColor ThemeBridge::telemetryHudScrim() const {
    return QColor::fromRgba(dish::ui::Theme::telemetryHudScrim);
}
QColor ThemeBridge::telemetryHudBorder() const {
    return QColor::fromRgba(dish::ui::Theme::telemetryHudBorder);
}
QColor ThemeBridge::telemetryHudText() const {
    return QColor::fromRgba(dish::ui::Theme::telemetryHudText);
}
QColor ThemeBridge::telemetryHudMuted() const {
    return QColor::fromRgba(dish::ui::Theme::telemetryHudMuted);
}
QColor ThemeBridge::playOverlayScrim() const {
    return dish::ui::contrastThemeActive() ? QColor(Qt::transparent)
                                           : QColor::fromRgba(dish::ui::Theme::playOverlayScrim);
}
QColor ThemeBridge::playSummonHandle() const {
    return QColor::fromRgba(dish::ui::Theme::playSummonHandle);
}
QColor ThemeBridge::artTopScrim() const { return QColor::fromRgba(dish::ui::Theme::artTopScrim); }
QColor ThemeBridge::padArrangeScrim() const {
    return QColor::fromRgba(dish::ui::Theme::padArrangeScrim);
}
QColor ThemeBridge::touchCursorReticle() const {
    return QColor::fromRgba(dish::ui::Theme::touchCursorReticle);
}
QColor ThemeBridge::padOverlayFill() const {
    return QColor::fromRgba(dish::ui::Theme::padOverlayFill);
}
QColor ThemeBridge::padOverlayStroke() const {
    return QColor::fromRgba(dish::ui::Theme::padOverlayStroke);
}
QColor ThemeBridge::padOverlayHalo() const {
    return QColor::fromRgba(dish::ui::Theme::padOverlayHalo);
}
QColor ThemeBridge::padOverlayActiveFill() const {
    return QColor::fromRgba(dish::ui::Theme::padOverlayActiveFill);
}
QColor ThemeBridge::sessionPillFill() const {
    return QColor::fromRgba(dish::ui::Theme::sessionPillFill);
}
QColor ThemeBridge::sessionPillText() const {
    return QColor::fromRgba(dish::ui::Theme::sessionPillText);
}
QColor ThemeBridge::micChipLive() const { return QColor::fromRgba(dish::ui::Theme::micChipLive); }
QColor ThemeBridge::artScrim() const { return QColor::fromRgba(dish::ui::Theme::artScrim); }
QColor ThemeBridge::artOnScrim() const { return QColor::fromRgba(dish::ui::Theme::artOnScrim); }
QColor ThemeBridge::hotlight() const { return QColor::fromRgba(dish::ui::Theme::hotlight); }

bool ThemeBridge::contrastThemeActive() const { return dish::ui::contrastThemeActive(); }

int ThemeBridge::bandBorderWidth() const { return dish::ui::contrastThemeActive() ? 2 : 1; }

QColor ThemeBridge::shadowFloatingColor() const {
    return dish::ui::contrastThemeActive()
               ? QColor(Qt::transparent)
               : QColor::fromRgba(dish::ui::activeShadows().floating.color);
}
int ThemeBridge::shadowFloatingY() const { return dish::ui::activeShadows().floating.y; }
int ThemeBridge::shadowFloatingBlur() const { return dish::ui::activeShadows().floating.blur; }

QColor ThemeBridge::shadowOverlayColor() const {
    return dish::ui::contrastThemeActive()
               ? QColor(Qt::transparent)
               : QColor::fromRgba(dish::ui::activeShadows().overlay.color);
}
int ThemeBridge::shadowOverlayY() const { return dish::ui::activeShadows().overlay.y; }
int ThemeBridge::shadowOverlayBlur() const { return dish::ui::activeShadows().overlay.blur; }

void ThemeBridge::refresh() { emit paletteChanged(); }

QColor ThemeBridge::alpha(const QColor& c, qreal a) const {
    QColor out = c;
    out.setAlphaF(static_cast<float>(qBound(0.0, a, 1.0)));
    return out;
}

QColor ThemeBridge::fallbackStart(int paletteIndex) const {
    if (dish::ui::contrastThemeActive()) { return surface(); }
    const auto idx = static_cast<std::size_t>(paletteIndex) & 7U;
    return QColor::fromRgba(DishTokens::kFallbackPalette[idx].start);
}

QColor ThemeBridge::fallbackEnd(int paletteIndex) const {
    if (dish::ui::contrastThemeActive()) { return surface(); }
    const auto idx = static_cast<std::size_t>(paletteIndex) & 7U;
    return QColor::fromRgba(DishTokens::kFallbackPalette[idx].end);
}

} // namespace dish::chrome
