// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish.Kit.Face — Fluent two-part keyboard focus visual (D-26, D-46).
// Shown on keyboard visualFocus only (never on mouse press). Under a Windows
// Contrast Theme, renders the outer WindowText stroke and inner Window stroke
// matching WinUI 3's FocusVisualPrimary/Secondary pair.

import QtQuick
import QtQuick.Controls.FluentWinUI3 as Fluent

Item {
    id: focusFace

    property bool active: false
    property int cornerRadius: 4
    property bool contrastThemeActive: false
    property color ringColor: focusPalette.palette.accent
    property color innerColor: focusPalette.palette.window

    Fluent.Control {
        id: focusPalette
        visible: false
        width: 0
        height: 0
    }

    visible: focusFace.active

    // Outer focus ring
    Rectangle {
        anchors.fill: parent
        anchors.margins: -2
        radius: focusFace.cornerRadius + 2
        color: "transparent"
        border.width: 2
        border.color: focusFace.contrastThemeActive ? focusPalette.palette.windowText : focusFace.ringColor
    }

    // Inner contrast separator (Fluent two-part visual under Contrast Themes)
    Rectangle {
        anchors.fill: parent
        anchors.margins: 0
        radius: focusFace.cornerRadius
        visible: focusFace.contrastThemeActive
        color: "transparent"
        border.width: 1
        border.color: focusFace.innerColor
    }
}
