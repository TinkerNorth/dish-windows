// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The one button type, adapted onto Windows FluentWinUI3 through Dish.Kit.Face.
// States (hover, press, focus, disabled) are never variants — `enabled: false`
// is what UI Automation and Narrator report.

import QtQuick
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ButtonFace {
    id: control

    enum Variant { Primary, Outline, Destructive }
    enum Size { Normal, Small, Large }

    property int variant: DishButton.Outline
    property int size: DishButton.Normal

    readonly property bool compact: control.size === DishButton.Small
    readonly property bool large: control.size === DishButton.Large

    emphasized: control.variant === DishButton.Primary
    destructive: control.variant === DishButton.Destructive
    contrastThemeActive: Theme.contrastThemeActive
    cornerRadius: control.large ? Tokens.radiusCard : Tokens.radiusButton
    minButtonHeight: control.large ? 46 : control.compact ? 28 : Tokens.minTouch
    disabledAlpha: Tokens.disabledOpacity
    animDuration: Tokens.reducedMotion ? 0 : Tokens.durFast

    accentColor: Theme.primary
    accentHoverColor: Theme.primaryDark
    accentTextColor: Theme.onPrimary
    destructiveColor: Theme.error
    destructiveHoverWash: Theme.alpha(Theme.error, 0.12)
    destructivePressWash: Theme.alpha(Theme.error, 0.18)
    outlineColor: Theme.outline
    bottomEdgeColor: Theme.outlineStrong
    surfaceColor: Theme.surfaceDim
    hoverWashColor: Theme.hoverWash
    pressWashColor: Theme.pressWash
    foregroundColor: Theme.onSurface
    disabledColor: Theme.disabledFg
    focusRingColor: Theme.focusRing
    focusInnerColor: Theme.background

    font.pixelSize: control.large ? Tokens.textHeading
                  : control.compact ? Tokens.textDetail
                  : Tokens.textBody
    font.weight: control.large ? Font.DemiBold : Font.Normal
    leftPadding: control.compact ? Tokens.s5 : Tokens.s6
    rightPadding: control.compact ? Tokens.s5 : Tokens.s6
    topPadding: Tokens.s1
    bottomPadding: Tokens.s1

    Accessible.role: Accessible.Button
    Accessible.name: control.text
}
