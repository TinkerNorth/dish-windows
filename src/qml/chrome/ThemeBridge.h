// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Exposes the Dish 1.0 colour and shadow palette (backed by DishTokens.h and
// Windows Contrast Themes, D-46) to QML as the `Theme` singleton.

#pragma once

#include <QColor>
#include <QObject>
#include <QtQml/qqmlregistration.h>

namespace dish::chrome {

class ThemeBridge : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Theme)
    QML_SINGLETON

    // NOTIFY, not CONSTANT: setThemeMode or QEvent::ThemeChange swaps the active
    // palette live, so every token re-reads when refresh() fires.
    Q_PROPERTY(QColor background READ background NOTIFY paletteChanged)
    Q_PROPERTY(QColor surface READ surface NOTIFY paletteChanged)
    Q_PROPERTY(QColor surfaceDim READ surfaceDim NOTIFY paletteChanged)
    Q_PROPERTY(QColor surfaceFloating READ surfaceFloating NOTIFY paletteChanged)
    Q_PROPERTY(QColor controlFill READ controlFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor primary READ primary NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryDark READ primaryDark NOTIFY paletteChanged)
    Q_PROPERTY(QColor onPrimary READ onPrimary NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryFill READ primaryFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor onPrimaryFill READ onPrimaryFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor onSurface READ onSurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor muted READ muted NOTIFY paletteChanged)
    Q_PROPERTY(QColor outline READ outline NOTIFY paletteChanged)
    Q_PROPERTY(QColor outlineStrong READ outlineStrong NOTIFY paletteChanged)
    Q_PROPERTY(QColor outlineSubtle READ outlineSubtle NOTIFY paletteChanged)
    Q_PROPERTY(QColor success READ success NOTIFY paletteChanged)
    Q_PROPERTY(QColor successFill READ successFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor error READ error NOTIFY paletteChanged)
    Q_PROPERTY(QColor errorFill READ errorFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor warning READ warning NOTIFY paletteChanged)
    Q_PROPERTY(QColor warningFill READ warningFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor glyph READ glyph NOTIFY paletteChanged)
    Q_PROPERTY(bool glyphTinted READ glyphTinted NOTIFY paletteChanged)
    Q_PROPERTY(QColor disabledFg READ disabledFg NOTIFY paletteChanged)
    Q_PROPERTY(QColor disabledFill READ disabledFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor mutedStrong READ mutedStrong NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryHover READ primaryHover NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryPress READ primaryPress NOTIFY paletteChanged)
    Q_PROPERTY(QColor accentWash24 READ accentWash24 NOTIFY paletteChanged)
    Q_PROPERTY(QColor hoverWash READ hoverWash NOTIFY paletteChanged)
    Q_PROPERTY(QColor pressWash READ pressWash NOTIFY paletteChanged)
    Q_PROPERTY(QColor scrim READ scrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor focusRing READ focusRing NOTIFY paletteChanged)
    Q_PROPERTY(QColor pulse READ pulse NOTIFY paletteChanged)
    Q_PROPERTY(QColor pulseFill READ pulseFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor pulseEdge READ pulseEdge NOTIFY paletteChanged)
    Q_PROPERTY(QColor dimBackground READ dimBackground NOTIFY paletteChanged)
    Q_PROPERTY(QColor dimText READ dimText NOTIFY paletteChanged)
    Q_PROPERTY(QColor dimCard READ dimCard NOTIFY paletteChanged)
    Q_PROPERTY(QColor pictureGround READ pictureGround NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillSurface READ playPillSurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillBorder READ playPillBorder NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillText READ playPillText NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillMuted READ playPillMuted NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillSuccess READ playPillSuccess NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillDisabled READ playPillDisabled NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillKeySurface READ playPillKeySurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillHover READ playPillHover NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillPrimary READ playPillPrimary NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillWarning READ playPillWarning NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillError READ playPillError NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillActiveFill READ playPillActiveFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillErrorFill READ playPillErrorFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor qrQuietZone READ qrQuietZone NOTIFY paletteChanged)
    Q_PROPERTY(QColor qrModule READ qrModule NOTIFY paletteChanged)
    Q_PROPERTY(QColor playTelemetrySurface READ playTelemetrySurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor playTelemetryBorder READ playTelemetryBorder NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudScrim READ telemetryHudScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudBorder READ telemetryHudBorder NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudText READ telemetryHudText NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudMuted READ telemetryHudMuted NOTIFY paletteChanged)
    Q_PROPERTY(QColor playOverlayScrim READ playOverlayScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor playSummonHandle READ playSummonHandle NOTIFY paletteChanged)
    Q_PROPERTY(QColor artTopScrim READ artTopScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor padArrangeScrim READ padArrangeScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor touchCursorReticle READ touchCursorReticle NOTIFY paletteChanged)
    Q_PROPERTY(QColor padOverlayFill READ padOverlayFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor padOverlayStroke READ padOverlayStroke NOTIFY paletteChanged)
    Q_PROPERTY(QColor padOverlayHalo READ padOverlayHalo NOTIFY paletteChanged)
    Q_PROPERTY(QColor padOverlayActiveFill READ padOverlayActiveFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor sessionPillFill READ sessionPillFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor sessionPillText READ sessionPillText NOTIFY paletteChanged)
    Q_PROPERTY(QColor micChipLive READ micChipLive NOTIFY paletteChanged)
    Q_PROPERTY(QColor artScrim READ artScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor artOnScrim READ artOnScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor hotlight READ hotlight NOTIFY paletteChanged)

    // Windows Contrast Themes (D-46): cards take a 1 px WindowText border and
    // warning/error bands take a 2 px WindowText border when active.
    Q_PROPERTY(bool contrastThemeActive READ contrastThemeActive NOTIFY paletteChanged)
    Q_PROPERTY(int bandBorderWidth READ bandBorderWidth NOTIFY paletteChanged)

    // DishTokens::Shadows
    Q_PROPERTY(QColor shadowFloatingColor READ shadowFloatingColor NOTIFY paletteChanged)
    Q_PROPERTY(int shadowFloatingY READ shadowFloatingY NOTIFY paletteChanged)
    Q_PROPERTY(int shadowFloatingBlur READ shadowFloatingBlur NOTIFY paletteChanged)
    Q_PROPERTY(QColor shadowOverlayColor READ shadowOverlayColor NOTIFY paletteChanged)
    Q_PROPERTY(int shadowOverlayY READ shadowOverlayY NOTIFY paletteChanged)
    Q_PROPERTY(int shadowOverlayBlur READ shadowOverlayBlur NOTIFY paletteChanged)

  public:
    explicit ThemeBridge(QObject* parent = nullptr);

    QColor background() const;
    QColor surface() const;
    QColor surfaceDim() const;
    QColor surfaceFloating() const;
    QColor controlFill() const;
    QColor primary() const;
    QColor primaryDark() const;
    QColor onPrimary() const;
    QColor primaryFill() const;
    QColor onPrimaryFill() const;
    QColor onSurface() const;
    QColor muted() const;
    QColor outline() const;
    QColor outlineStrong() const;
    QColor outlineSubtle() const;
    QColor success() const;
    QColor successFill() const;
    QColor error() const;
    QColor errorFill() const;
    QColor warning() const;
    QColor warningFill() const;
    QColor glyph() const;
    bool glyphTinted() const;
    QColor disabledFg() const;
    QColor disabledFill() const;
    QColor mutedStrong() const;
    QColor primaryHover() const;
    QColor primaryPress() const;
    QColor accentWash24() const;
    QColor hoverWash() const;
    QColor pressWash() const;
    QColor scrim() const;
    QColor focusRing() const;
    QColor pulse() const;
    QColor pulseFill() const;
    QColor pulseEdge() const;
    QColor dimBackground() const;
    QColor dimText() const;
    QColor dimCard() const;
    QColor pictureGround() const;
    QColor playPillSurface() const;
    QColor playPillBorder() const;
    QColor playPillText() const;
    QColor playPillMuted() const;
    QColor playPillSuccess() const;
    QColor playPillDisabled() const;
    QColor playPillKeySurface() const;
    QColor playPillHover() const;
    QColor playPillPrimary() const;
    QColor playPillWarning() const;
    QColor playPillError() const;
    QColor playPillActiveFill() const;
    QColor playPillErrorFill() const;
    QColor qrQuietZone() const;
    QColor qrModule() const;
    QColor playTelemetrySurface() const;
    QColor playTelemetryBorder() const;
    QColor telemetryHudScrim() const;
    QColor telemetryHudBorder() const;
    QColor telemetryHudText() const;
    QColor telemetryHudMuted() const;
    QColor playOverlayScrim() const;
    QColor playSummonHandle() const;
    QColor artTopScrim() const;
    QColor padArrangeScrim() const;
    QColor touchCursorReticle() const;
    QColor padOverlayFill() const;
    QColor padOverlayStroke() const;
    QColor padOverlayHalo() const;
    QColor padOverlayActiveFill() const;
    QColor sessionPillFill() const;
    QColor sessionPillText() const;
    QColor micChipLive() const;
    QColor artScrim() const;
    QColor artOnScrim() const;
    QColor hotlight() const;

    bool contrastThemeActive() const;
    int bandBorderWidth() const;

    QColor shadowFloatingColor() const;
    int shadowFloatingY() const;
    int shadowFloatingBlur() const;
    QColor shadowOverlayColor() const;
    int shadowOverlayY() const;
    int shadowOverlayBlur() const;

    // Call after setActiveAppearance or syncSystemContrastTheme swaps the palette.
    Q_INVOKABLE void refresh();

    Q_INVOKABLE QColor alpha(const QColor& c, qreal a) const;
    Q_INVOKABLE QColor fallbackStart(int paletteIndex) const;
    Q_INVOKABLE QColor fallbackEnd(int paletteIndex) const;

  signals:
    void paletteChanged();
};

} // namespace dish::chrome
