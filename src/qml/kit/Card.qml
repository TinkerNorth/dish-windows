// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The rounded, outlined panel backed by Dish.Kit.Face.ControlFace.
// Paints an opaque Theme.surface (or Window with 1 px WindowText edge under
// Windows Contrast Themes, D-46).

import QtQuick
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: card

    property bool filled: true
    property bool dense: false

    cornerRadius: Tokens.radiusCard
    fillColor: card.filled ? Theme.surface : "transparent"
    borderColor: Theme.outline
    band: false
    contrastThemeActive: Theme.contrastThemeActive
    focusRingColor: Theme.focusRing
    focusInnerColor: Theme.background

    topPadding: card.dense ? Tokens.cardInsetDense : Tokens.cardInset
    bottomPadding: card.dense ? Tokens.cardInsetDense : Tokens.cardInset
    leftPadding: card.dense ? Tokens.cardInsetDense : Tokens.cardInset
    rightPadding: card.dense ? Tokens.cardInsetDense : Tokens.cardInset
}
