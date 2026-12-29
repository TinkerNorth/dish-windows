// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Non-color design tokens (type scale, spacing, radii, durations, shell metrics,
// OS text scale) backed directly by DishTokens.h as the `Tokens` singleton.
// Registered by instance in QmlEntryPoint for LTCG safety.

#pragma once

#include "UI/AdaptiveLayout.h"
#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "core/screen/PlayLayout.h"

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <algorithm>
#include <cmath>

namespace dish::chrome {

class TokensBridge : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Tokens)
    QML_SINGLETON

    // ── Type scale (px, >= 12 px hard floor per D-75, scaled by textScale) ───
    Q_PROPERTY(int textDisplay READ textDisplay NOTIFY textScaleChanged)
    Q_PROPERTY(int textNumeric READ textNumeric NOTIFY textScaleChanged)
    Q_PROPERTY(int textTitle READ textTitle NOTIFY textScaleChanged)
    Q_PROPERTY(int textHero READ textHero NOTIFY textScaleChanged)
    Q_PROPERTY(int textHeading READ textHeading NOTIFY textScaleChanged)
    Q_PROPERTY(int textStatus READ textStatus NOTIFY textScaleChanged)
    Q_PROPERTY(int textBody READ textBody NOTIFY textScaleChanged)
    Q_PROPERTY(int textBase READ textBase NOTIFY textScaleChanged)
    Q_PROPERTY(int textSummary READ textSummary NOTIFY textScaleChanged)
    Q_PROPERTY(int textDetail READ textDetail NOTIFY textScaleChanged)
    Q_PROPERTY(int textCaption READ textCaption NOTIFY textScaleChanged)
    Q_PROPERTY(int textEyebrow READ textEyebrow NOTIFY textScaleChanged)
    Q_PROPERTY(int textMono READ textMono NOTIFY textScaleChanged)
    Q_PROPERTY(int textMonoDetail READ textMonoDetail NOTIFY textScaleChanged)
    Q_PROPERTY(qreal sectionLetterSpacing READ sectionLetterSpacing CONSTANT)
    Q_PROPERTY(QString monoFamily READ monoFamily CONSTANT)
    Q_PROPERTY(QString sansFamily READ sansFamily CONSTANT)
    Q_PROPERTY(QFont monoTabularFont READ monoTabularFont NOTIFY textScaleChanged)
    Q_PROPERTY(QFont monoTabularSemiBoldFont READ monoTabularSemiBoldFont NOTIFY textScaleChanged)

    // ── Text scale (Windows UISettings.TextScaleFactor 1.00–2.25 × user UI scale)
    Q_PROPERTY(qreal osTextScale READ osTextScale NOTIFY textScaleChanged)
    Q_PROPERTY(qreal userScale READ userScale NOTIFY textScaleChanged)
    Q_PROPERTY(qreal textScale READ textScale NOTIFY textScaleChanged)
    Q_PROPERTY(int desktopCardWidth READ desktopCardWidth CONSTANT)
    Q_PROPERTY(int cardWidth READ cardWidth NOTIFY textScaleChanged)
    Q_PROPERTY(int controllerCardHeight READ controllerCardHeight NOTIFY textScaleChanged)
    Q_PROPERTY(int bindingCardHeight READ bindingCardHeight NOTIFY textScaleChanged)
    Q_PROPERTY(int pcCardHeight READ pcCardHeight NOTIFY textScaleChanged)
    Q_PROPERTY(int playCardHeight READ playCardHeight NOTIFY textScaleChanged)
    Q_PROPERTY(int playAppRowHeight READ playAppRowHeight NOTIFY textScaleChanged)
    Q_PROPERTY(int playTileSidePadding READ playTileSidePadding NOTIFY textScaleChanged)
    Q_PROPERTY(int playWindowDefaultWidth READ playWindowDefaultWidth CONSTANT)
    Q_PROPERTY(int playWindowDefaultHeight READ playWindowDefaultHeight CONSTANT)
    Q_PROPERTY(int playWindowMinWidth READ playWindowMinWidth CONSTANT)
    Q_PROPERTY(int playWindowMinHeight READ playWindowMinHeight CONSTANT)

    // ── Spacing scale (px, backed by DishTokens::Space) ──────────────────────
    Q_PROPERTY(int s0 READ s0 CONSTANT)
    Q_PROPERTY(int s1 READ s1 CONSTANT)
    Q_PROPERTY(int s2 READ s2 CONSTANT)
    Q_PROPERTY(int s3 READ s3 CONSTANT)
    Q_PROPERTY(int s4 READ s4 CONSTANT)
    Q_PROPERTY(int s5 READ s5 CONSTANT)
    Q_PROPERTY(int s6 READ s6 CONSTANT)
    Q_PROPERTY(int s7 READ s7 CONSTANT)
    Q_PROPERTY(int s8 READ s8 CONSTANT)
    Q_PROPERTY(int s9 READ s9 CONSTANT)
    Q_PROPERTY(int s10 READ s10 CONSTANT)
    Q_PROPERTY(int s11 READ s11 CONSTANT)
    Q_PROPERTY(int s12 READ s12 CONSTANT)
    Q_PROPERTY(int s16 READ s16 CONSTANT)
    Q_PROPERTY(int s20 READ s20 CONSTANT)
    Q_PROPERTY(int s24 READ s24 CONSTANT)
    Q_PROPERTY(int pagePadding READ pagePadding CONSTANT)
    Q_PROPERTY(int pageInset READ pageInset CONSTANT)
    Q_PROPERTY(int cardInset READ cardInset CONSTANT)
    Q_PROPERTY(int cardInsetDense READ cardInsetDense CONSTANT)
    Q_PROPERTY(int cardGap READ cardGap CONSTANT)
    Q_PROPERTY(int sectionGap READ sectionGap CONSTANT)
    Q_PROPERTY(int rowGap READ rowGap CONSTANT)
    Q_PROPERTY(int clusterGap READ clusterGap CONSTANT)
    Q_PROPERTY(int menuMinWidth READ menuMinWidth CONSTANT)

    // ── Radii (px, backed by DishTokens::Radius) ─────────────────────────────
    Q_PROPERTY(int radiusChip READ radiusChip CONSTANT)
    Q_PROPERTY(int radiusButton READ radiusButton CONSTANT)
    Q_PROPERTY(int radiusControl READ radiusControl CONSTANT)
    Q_PROPERTY(int radiusCard READ radiusCard CONSTANT)
    Q_PROPERTY(int radiusTile READ radiusTile CONSTANT)
    Q_PROPERTY(int radiusDialog READ radiusDialog CONSTANT)
    Q_PROPERTY(int radiusFloating READ radiusFloating CONSTANT)
    Q_PROPERTY(int radiusPill READ radiusPill CONSTANT)
    Q_PROPERTY(int radiusBar READ radiusBar CONSTANT)

    // ── Glyph sizes (px, backed by DishTokens::Size) ─────────────────────────
    Q_PROPERTY(int glyphSm READ glyphSm CONSTANT)
    Q_PROPERTY(int glyphMd READ glyphMd CONSTANT)
    Q_PROPERTY(int glyphLg READ glyphLg CONSTANT)
    Q_PROPERTY(int glyphXl READ glyphXl CONSTANT)
    Q_PROPERTY(int glyphHero READ glyphHero CONSTANT)

    // ── Motion durations & opacities (backed by DishTokens::Motion) ──────────
    Q_PROPERTY(int durInstant READ durInstant CONSTANT)
    Q_PROPERTY(int durFast READ durFast CONSTANT)
    Q_PROPERTY(int durNormal READ durNormal CONSTANT)
    Q_PROPERTY(int durPulse READ durPulse CONSTANT)
    Q_PROPERTY(int durBusy READ durBusy CONSTANT)
    Q_PROPERTY(int durToast READ durToast CONSTANT)
    Q_PROPERTY(qreal hoverOpacity READ hoverOpacity CONSTANT)
    Q_PROPERTY(qreal pressedOpacity READ pressedOpacity CONSTANT)
    Q_PROPERTY(qreal draggedOpacity READ draggedOpacity CONSTANT)
    Q_PROPERTY(qreal disabledOpacity READ disabledOpacity CONSTANT)
    Q_PROPERTY(qreal touchOverlayDefaultOpacity READ touchOverlayDefaultOpacity CONSTANT)
    Q_PROPERTY(qreal touchOverlayActiveOpacity READ touchOverlayActiveOpacity CONSTANT)
    Q_PROPERTY(qreal touchPillIdleOpacity READ touchPillIdleOpacity CONSTANT)
    Q_PROPERTY(qreal pressScale READ pressScale CONSTANT)

    // ── Shell & layout metrics (backed by DishTokens::Size & Layout) ─────────
    Q_PROPERTY(int titleBarHeight READ titleBarHeight CONSTANT)
    Q_PROPERTY(int captionButtonWidth READ captionButtonWidth CONSTANT)
    Q_PROPERTY(int railCompact READ railCompact CONSTANT)
    Q_PROPERTY(int railExpanded READ railExpanded CONSTANT)
    Q_PROPERTY(int navItemHeight READ navItemHeight CONSTANT)
    Q_PROPERTY(int hitRow READ hitRow CONSTANT)
    Q_PROPERTY(int minTouch READ minTouch CONSTANT)
    Q_PROPERTY(int dotSize READ dotSize CONSTANT)
    Q_PROPERTY(int minWindowWidth READ minWindowWidth CONSTANT)
    Q_PROPERTY(int minWindowHeight READ minWindowHeight CONSTANT)
    Q_PROPERTY(int defaultWindowWidth READ defaultWindowWidth CONSTANT)
    Q_PROPERTY(int defaultWindowHeight READ defaultWindowHeight CONSTANT)
    Q_PROPERTY(int windowMedium READ windowMedium CONSTANT)
    Q_PROPERTY(int windowExpanded READ windowExpanded CONSTANT)
    Q_PROPERTY(int windowLarge READ windowLarge CONSTANT)
    Q_PROPERTY(int windowXlarge READ windowXlarge CONSTANT)
    Q_PROPERTY(int windowHeightCompact READ windowHeightCompact CONSTANT)
    Q_PROPERTY(int windowHeightMedium READ windowHeightMedium CONSTANT)
    Q_PROPERTY(int cardMinWidth READ cardMinWidth CONSTANT)
    Q_PROPERTY(int contentMaxReading READ contentMaxReading CONSTANT)
    Q_PROPERTY(int contentMaxGrid READ contentMaxGrid CONSTANT)
    Q_PROPERTY(int sheetMaxWidth READ sheetMaxWidth CONSTANT)
    Q_PROPERTY(int windowMinWidth READ windowMinWidth CONSTANT)
    Q_PROPERTY(int windowMinHeight READ windowMinHeight CONSTANT)
    Q_PROPERTY(int windowDefaultWidth READ windowDefaultWidth CONSTANT)
    Q_PROPERTY(int windowDefaultHeight READ windowDefaultHeight CONSTANT)
    Q_PROPERTY(int setupColumn READ setupColumn CONSTANT)
    Q_PROPERTY(int floatingBarMaxWidth READ floatingBarMaxWidth CONSTANT)
    Q_PROPERTY(int narrowBreakpoint READ narrowBreakpoint CONSTANT)
    Q_PROPERTY(int stackBreakpoint READ stackBreakpoint CONSTANT)
    Q_PROPERTY(int wideBreakpoint READ wideBreakpoint CONSTANT)

    // ── Handheld & TV tokens (D-100, backed by DishTokens::Size/Layout/Motion) ─
    Q_PROPERTY(int handheldNavBar READ handheldNavBar CONSTANT)
    Q_PROPERTY(int handheldPromptBar READ handheldPromptBar CONSTANT)
    Q_PROPERTY(int handheldDrawerWidth READ handheldDrawerWidth CONSTANT)
    Q_PROPERTY(qreal handheldFocusScale READ handheldFocusScale CONSTANT)
    Q_PROPERTY(int tvFocusRing READ tvFocusRing CONSTANT)
    Q_PROPERTY(qreal tvFocusScale READ tvFocusScale CONSTANT)
    Q_PROPERTY(int tvFocusDuration READ tvFocusDuration CONSTANT)
    Q_PROPERTY(int tvSafeMargin READ tvSafeMargin CONSTANT)

    // ── Rich library & inspector tokens (D-103 / D-104) ──────────────────────
    Q_PROPERTY(int desktopInspectorWidth READ desktopInspectorWidth CONSTANT)
    Q_PROPERTY(int posterCardMinWidth READ posterCardMinWidth CONSTANT)
    Q_PROPERTY(QColor artScrim READ artScrim NOTIFY artColorsChanged)
    Q_PROPERTY(QColor artOnScrim READ artOnScrim NOTIFY artColorsChanged)

    // The OS "animate controls inside windows" preference, inverted.
    Q_PROPERTY(bool reducedMotion READ reducedMotion NOTIFY reducedMotionChanged)
    // True while the main window is shown on screen (neither minimized nor hidden in tray);
    // kit animations gate on this so zero timers tick when the app is in the tray.
    Q_PROPERTY(
        bool windowVisible READ windowVisible WRITE setWindowVisible NOTIFY windowVisibleChanged)

  public:
    explicit TokensBridge(QObject* parent = nullptr);

    static constexpr int kMinTextPx = 12;
    static constexpr int kBaseControllerCardHeight = 218;
    static constexpr int kBaseBindingCardHeight = 266;
    static constexpr int kBasePcCardHeight = 174;
    static constexpr qreal kMinTextScale = 1.0;
    static constexpr qreal kMaxTextScale = 2.25;

    static int scaledTextPx(int basePx, qreal scale) noexcept {
        const int scaled = static_cast<int>(std::lround(static_cast<double>(basePx) * scale));
        return std::max(kMinTextPx, scaled);
    }

    // D-40 / qt-kit.md: 340 at 1.0x, else 4 * ceil(340 * s / 4).
    static int cardWidthForScale(qreal scale) noexcept {
        return dish::ui::cardWidthForScale(static_cast<double>(scale));
    }

    // D-080 Law 1 (amending D-65): monotonic auto-collapse whenever content
    // space beside the expanded rail falls below max(2 * cardWidth(s) + cardGap, 640).
    static bool railShouldAutoCollapse(int windowWidth, qreal scale,
                                       int scrollbarWidth = 16) noexcept {
        return dish::ui::railShouldAutoCollapse(windowWidth, static_cast<double>(scale),
                                                scrollbarWidth);
    }

    int textDisplay() const { return scaledTextPx(DishTokens::Text::display.size, textScale()); }
    int textNumeric() const { return scaledTextPx(DishTokens::Text::numeric.size, textScale()); }
    int textTitle() const { return scaledTextPx(DishTokens::Text::title.size, textScale()); }
    int textHero() const { return scaledTextPx(DishTokens::Text::title.size, textScale()); }
    int textHeading() const { return scaledTextPx(DishTokens::Text::heading.size, textScale()); }
    int textStatus() const { return scaledTextPx(DishTokens::Text::heading.size, textScale()); }
    int textBody() const { return scaledTextPx(DishTokens::Text::body.size, textScale()); }
    int textBase() const { return scaledTextPx(DishTokens::Text::body.size, textScale()); }
    int textSummary() const { return scaledTextPx(DishTokens::Text::detail.size, textScale()); }
    int textDetail() const { return scaledTextPx(DishTokens::Text::detail.size, textScale()); }
    int textCaption() const { return scaledTextPx(DishTokens::Text::caption.size, textScale()); }
    int textEyebrow() const { return scaledTextPx(DishTokens::Text::eyebrow.size, textScale()); }
    int textMono() const { return scaledTextPx(DishTokens::Text::mono.size, textScale()); }
    int textMonoDetail() const {
        return scaledTextPx(DishTokens::Text::monoDetail.size, textScale());
    }
    qreal sectionLetterSpacing() const { return DishTokens::Text::eyebrowTracking; }
    QString monoFamily() const;
    QString sansFamily() const;
    QFont monoTabularFont() const;
    QFont monoTabularSemiBoldFont() const;

    qreal osTextScale() const { return osTextScale_; }
    qreal userScale() const { return userScale_; }
    qreal textScale() const {
        return std::clamp(osTextScale_ * userScale_, kMinTextScale, kMaxTextScale);
    }
    int desktopCardWidth() const { return DishTokens::Layout::desktopCardWidth; }
    int cardWidth() const { return cardWidthForScale(textScale()); }
    int controllerCardHeight() const {
        return static_cast<int>(std::ceil(kBaseControllerCardHeight * textScale()));
    }
    int bindingCardHeight() const {
        return static_cast<int>(std::ceil(kBaseBindingCardHeight * textScale()));
    }
    int pcCardHeight() const {
        return static_cast<int>(std::ceil(kBasePcCardHeight * textScale()));
    }
    int playCardHeight() const {
        return dish::screen::playCardHeightForScale(static_cast<double>(textScale()));
    }
    int playAppRowHeight() const {
        return dish::screen::playAppRowHeightForScale(static_cast<double>(textScale()));
    }
    int playTileSidePadding() const {
        return dish::screen::playTileSidePaddingForScale(static_cast<double>(textScale()));
    }
    int playWindowDefaultWidth() const { return dish::screen::kPlayWindowDefaultWidth; }
    int playWindowDefaultHeight() const { return dish::screen::kPlayWindowDefaultHeight; }
    int playWindowMinWidth() const { return dish::screen::kPlayWindowMinWidth; }
    int playWindowMinHeight() const { return dish::screen::kPlayWindowMinHeight; }

    int s0() const { return DishTokens::Space::s0; }
    int s1() const { return DishTokens::Space::s1; }
    int s2() const { return DishTokens::Space::s2; }
    int s3() const { return DishTokens::Space::s3; }
    int s4() const { return DishTokens::Space::s4; }
    int s5() const { return DishTokens::Space::s5; }
    int s6() const { return DishTokens::Space::s6; }
    int s7() const { return DishTokens::Space::s6 + DishTokens::Space::s1; }
    int s8() const { return DishTokens::Space::s8; }
    int s9() const { return DishTokens::Space::s10; }
    int s10() const { return DishTokens::Space::s12; }
    int s11() const { return DishTokens::Space::s16; }
    int s12() const { return DishTokens::Space::s12; }
    int s16() const { return DishTokens::Space::s16; }
    int s20() const { return DishTokens::Space::s20; }
    int s24() const { return DishTokens::Space::s24; }
    int pagePadding() const { return DishTokens::Space::pageInset; }
    int pageInset() const { return DishTokens::Space::pageInset; }
    int cardInset() const { return DishTokens::Space::cardInset; }
    int cardInsetDense() const { return DishTokens::Space::cardInsetDense; }
    int cardGap() const { return DishTokens::Space::cardGap; }
    int sectionGap() const { return DishTokens::Space::sectionGap; }
    int rowGap() const { return DishTokens::Space::rowGap; }
    int clusterGap() const { return DishTokens::Space::clusterGap; }
    int menuMinWidth() const { return 180; }

    int radiusChip() const { return DishTokens::Radius::chip; }
    int radiusButton() const { return DishTokens::Radius::control; }
    int radiusControl() const { return DishTokens::Radius::control; }
    int radiusCard() const { return DishTokens::Radius::card; }
    int radiusTile() const { return DishTokens::Radius::tile; }
    int radiusDialog() const { return DishTokens::Radius::dialog; }
    int radiusFloating() const { return DishTokens::Radius::floating; }
    int radiusPill() const { return DishTokens::Radius::pill; }
    int radiusBar() const { return DishTokens::Radius::bar; }

    int glyphSm() const { return DishTokens::Size::glyphSm; }
    int glyphMd() const { return DishTokens::Size::glyphMd; }
    int glyphLg() const { return DishTokens::Size::glyphLg; }
    int glyphXl() const { return DishTokens::Size::glyphXl; }
    int glyphHero() const { return 76; }

    int durInstant() const { return DishTokens::Motion::instant; }
    int durFast() const { return DishTokens::Motion::fast; }
    int durNormal() const { return DishTokens::Motion::normal; }
    int durPulse() const { return DishTokens::Motion::pulse; }
    int durBusy() const { return DishTokens::Motion::busy; }
    int durToast() const { return DishTokens::Motion::toast; }
    qreal hoverOpacity() const { return DishTokens::Motion::hoverOpacity; }
    qreal pressedOpacity() const { return DishTokens::Motion::pressedOpacity; }
    qreal draggedOpacity() const { return DishTokens::Motion::draggedOpacity; }
    qreal disabledOpacity() const { return DishTokens::Motion::disabledOpacity; }
    qreal touchOverlayDefaultOpacity() const {
        return DishTokens::Motion::touchOverlayDefaultOpacity;
    }
    qreal touchOverlayActiveOpacity() const {
        return DishTokens::Motion::touchOverlayActiveOpacity;
    }
    qreal touchPillIdleOpacity() const { return DishTokens::Motion::touchPillIdleOpacity; }
    qreal pressScale() const { return DishTokens::Motion::pressScale; }

    int titleBarHeight() const { return DishTokens::Size::rowPointer; }
    int captionButtonWidth() const { return 46; }
    int railCompact() const { return DishTokens::Size::railCompact; }
    int railExpanded() const { return DishTokens::Size::railExpanded; }
    int navItemHeight() const { return 40; }
    int hitRow() const { return DishTokens::Size::rowPointer; }
    int minTouch() const { return DishTokens::Size::targetPointer; }
    int dotSize() const { return DishTokens::Size::statusDot; }

    int minWindowWidth() const { return DishTokens::Layout::windowMinWidth; }
    int minWindowHeight() const { return DishTokens::Layout::windowMinHeight; }
    int defaultWindowWidth() const { return DishTokens::Layout::windowDefaultWidth; }
    int defaultWindowHeight() const { return DishTokens::Layout::windowDefaultHeight; }
    int windowMedium() const { return DishTokens::Layout::windowMedium; }
    int windowExpanded() const { return DishTokens::Layout::windowExpanded; }
    int windowLarge() const { return DishTokens::Layout::windowLarge; }
    int windowXlarge() const { return DishTokens::Layout::windowXlarge; }
    int windowHeightCompact() const { return DishTokens::Layout::windowHeightCompact; }
    int windowHeightMedium() const { return DishTokens::Layout::windowHeightMedium; }
    int cardMinWidth() const { return DishTokens::Layout::cardMinWidth; }
    int contentMaxReading() const { return DishTokens::Layout::contentMaxReading; }
    int contentMaxGrid() const { return DishTokens::Layout::contentMaxGrid; }
    int sheetMaxWidth() const { return DishTokens::Layout::sheetMaxWidth; }
    int windowMinWidth() const { return DishTokens::Layout::windowMinWidth; }
    int windowMinHeight() const { return DishTokens::Layout::windowMinHeight; }
    int windowDefaultWidth() const { return DishTokens::Layout::windowDefaultWidth; }
    int windowDefaultHeight() const { return DishTokens::Layout::windowDefaultHeight; }
    int setupColumn() const { return DishTokens::Layout::setupColumn; }
    int floatingBarMaxWidth() const { return DishTokens::Layout::floatingBarMaxWidth; }
    int narrowBreakpoint() const { return 860; }
    int stackBreakpoint() const { return 760; }
    int wideBreakpoint() const { return DishTokens::Layout::windowDefaultWidth; }

    int handheldNavBar() const { return DishTokens::Size::handheldNavBar; }
    int handheldPromptBar() const { return DishTokens::Size::handheldPromptBar; }
    int handheldDrawerWidth() const { return DishTokens::Layout::handheldDrawerWidth; }
    qreal handheldFocusScale() const { return DishTokens::Motion::handheldFocusScale; }
    int tvFocusRing() const { return DishTokens::Size::tvFocusRing; }
    qreal tvFocusScale() const { return DishTokens::Motion::tvFocusScale; }
    int tvFocusDuration() const { return DishTokens::Motion::fast; }
    int tvSafeMargin() const { return DishTokens::Layout::tvSafeXAndroid; }
    int desktopInspectorWidth() const { return DishTokens::Layout::desktopInspectorWidth; }
    int posterCardMinWidth() const { return DishTokens::Layout::posterCardMinWidth; }
    QColor artScrim() const { return QColor::fromRgba(dish::ui::Theme::artScrim); }
    QColor artOnScrim() const { return QColor::fromRgba(dish::ui::Theme::artOnScrim); }

    bool reducedMotion() const { return reducedMotion_; }
    bool windowVisible() const { return windowVisible_; }

    void setUserScale(qreal scale);

    Q_INVOKABLE void setWindowVisible(bool visible);
    Q_INVOKABLE bool shouldAutoCollapseRail(int windowWidth, int scrollbarWidth = 16) const {
        return railShouldAutoCollapse(windowWidth, textScale(), scrollbarWidth);
    }
    Q_INVOKABLE void refreshMotionPreference();
    Q_INVOKABLE void refreshSystemPreferences();
    Q_INVOKABLE void refreshArtColors();

  signals:
    void reducedMotionChanged();
    void textScaleChanged();
    void windowVisibleChanged();
    void artColorsChanged();

  private:
    bool reducedMotion_ = false;
    bool windowVisible_ = true;
    qreal osTextScale_ = 1.0;
    qreal userScale_ = 1.0;
};

} // namespace dish::chrome
