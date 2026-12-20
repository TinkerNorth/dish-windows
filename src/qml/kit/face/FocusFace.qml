// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish.Kit.Face — Fluent 2 two-part keyboard focus visual (D-26, D-46).
// Shown on keyboard visualFocus only (never on mouse press). Renders the
// outer 2 px on-surface stroke (3 px out) and inner 1 px surface separator
// (1 px out) across Dark, Light, and Windows Contrast Themes alike.

import QtQuick
import QtQuick.Controls.FluentWinUI3 as Fluent

Item {
    id: focusFace

    property bool active: false
    property int cornerRadius: 4
    property bool contrastThemeActive: false
    property color ringColor: focusPalette.palette.windowText
    property color innerColor: focusPalette.palette.base

    Fluent.Control {
        id: focusPalette
        visible: false
        width: 0
        height: 0
    }

    visible: focusFace.active

    // Outer 2 px high-contrast stroke, 3 px out from the control bounds.
    Rectangle {
        anchors.fill: parent
        anchors.margins: -3
        radius: focusFace.cornerRadius + 3
        color: "transparent"
        border.width: 2
        border.color: focusFace.contrastThemeActive
                      ? focusPalette.palette.windowText
                      : focusFace.ringColor
    }

    // Inner 1 px surface separator between the outer stroke and the control.
    Rectangle {
        anchors.fill: parent
        anchors.margins: -1
        radius: focusFace.cornerRadius + 1
        color: "transparent"
        border.width: 1
        border.color: focusFace.contrastThemeActive
                      ? focusPalette.palette.window
                      : focusFace.innerColor
    }
}
