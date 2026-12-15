// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish.Kit.Face — Windows FluentWinUI3 surface and band face adapter (D-26, D-46, D-76).
// Draws card panels, control fills, and warning/error bands with 1 px normal borders
// and 2 px WindowText band borders under active Windows Contrast Themes.

import QtQuick
import QtQuick.Controls.FluentWinUI3 as Fluent

Fluent.Control {
    id: face

    property int cornerRadius: 8
    property color fillColor: face.palette.base
    property color borderColor: face.palette.midlight
    property bool band: false
    property bool contrastThemeActive: false
    property bool showFocusRing: false
    property color focusRingColor: face.palette.windowText
    property color focusInnerColor: face.palette.base

    readonly property int resolvedBorderWidth: face.contrastThemeActive && face.band ? 2 : 1
    readonly property color resolvedFillColor: face.contrastThemeActive ? face.palette.window : face.fillColor
    readonly property color resolvedBorderColor: face.contrastThemeActive ? face.palette.windowText : face.borderColor

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: face.cornerRadius
            color: face.resolvedFillColor
            border.width: face.resolvedBorderWidth
            border.color: face.resolvedBorderColor
        }

        FocusFace {
            anchors.fill: parent
            active: face.showFocusRing
            cornerRadius: face.cornerRadius
            contrastThemeActive: face.contrastThemeActive
            ringColor: face.focusRingColor
            innerColor: face.focusInnerColor
        }
    }
}
