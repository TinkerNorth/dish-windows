// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish.Kit.Face — Windows FluentWinUI3 button face adapter (D-26, D-76).
// Wraps QtQuick.Controls.FluentWinUI3.Button while guarding FluentWinUI3's
// 98 px default button implicitWidth, applying 4 px Windows control radius,
// regular 400 weight, arrow cursor, and D-46 contrast-theme pairing.

import QtQuick
import QtQuick.Controls.FluentWinUI3 as Fluent

Fluent.Button {
    id: control

    property bool emphasized: false
    property bool destructive: false
    property bool contrastThemeActive: false
    property int cornerRadius: 4
    property int minButtonHeight: 32
    property real disabledAlpha: 0.38
    property int animDuration: 120

    property color accentColor: control.palette.accent
    property color accentHoverColor: control.palette.accent
    property color accentTextColor: control.palette.highlightedText
    property color destructiveColor: control.palette.text
    property color destructiveHoverWash: "transparent"
    property color destructivePressWash: "transparent"
    property color outlineColor: control.palette.midlight
    property color bottomEdgeColor: control.palette.dark
    property color surfaceColor: control.palette.button
    property color hoverWashColor: "transparent"
    property color pressWashColor: "transparent"
    property color foregroundColor: control.palette.buttonText
    property color disabledColor: control.palette.placeholderText
    property color focusRingColor: control.palette.windowText
    property color focusInnerColor: control.palette.base

    readonly property color resolvedForeground: !control.enabled
        ? control.disabledColor
        : control.emphasized
            ? control.accentTextColor
            : control.destructive
                ? control.destructiveColor
                : control.foregroundColor

    highlighted: control.emphasized
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    font.weight: Font.Normal

    // Guard FluentWinUI3's 98 px minimum button width so compact actions
    // (Edit, Bind, Retry, Skip) size cleanly to their label plus padding.
    implicitWidth: Math.max(control.implicitContentWidth + control.leftPadding + control.rightPadding,
                            control.minButtonHeight)
    implicitHeight: Math.max(control.implicitContentHeight + control.topPadding + control.bottomPadding,
                             control.minButtonHeight)

    opacity: control.enabled ? 1.0 : (control.contrastThemeActive ? 1.0 : control.disabledAlpha)

    // Enter activates a focused button (Windows convention).
    Keys.onReturnPressed: control.clicked()
    Keys.onEnterPressed: control.clicked()

    contentItem: Text {
        text: control.text
        font: control.font
        color: control.resolvedForeground
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: control.cornerRadius
            color: control.contrastThemeActive
                ? (control.emphasized ? control.palette.highlight : control.palette.button)
                : control.emphasized
                    ? (!control.enabled ? control.surfaceColor
                       : control.down || control.hovered ? control.accentHoverColor
                       : control.accentColor)
                    : control.destructive
                        ? (!control.enabled ? control.surfaceColor
                           : control.down ? Qt.tint(control.surfaceColor, control.destructivePressWash)
                           : control.hovered ? Qt.tint(control.surfaceColor, control.destructiveHoverWash)
                           : control.surfaceColor)
                        : (!control.enabled ? control.surfaceColor
                           : control.down ? Qt.tint(control.surfaceColor, control.pressWashColor)
                           : control.hovered ? Qt.tint(control.surfaceColor, control.hoverWashColor)
                           : control.surfaceColor)
            border.width: control.contrastThemeActive
                ? 1
                : (control.emphasized ? (control.visualFocus ? 1 : 0) : 1)
            border.color: control.contrastThemeActive
                ? (control.emphasized ? control.palette.highlightedText : control.palette.buttonText)
                : control.emphasized
                    ? control.accentColor
                    : control.destructive
                        ? control.resolvedForeground
                        : control.outlineColor

            // Fluent elevation foot on standard buttons (D-84.2).
            Rectangle {
                visible: !control.contrastThemeActive
                         && !control.emphasized
                         && !control.destructive
                         && control.enabled
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: Math.max(1, Math.round(control.cornerRadius / 2))
                anchors.rightMargin: Math.max(1, Math.round(control.cornerRadius / 2))
                height: 1
                color: control.bottomEdgeColor
            }

            Behavior on color {
                enabled: control.animDuration > 0
                ColorAnimation { duration: control.animDuration }
            }
        }

        FocusFace {
            anchors.fill: parent
            active: control.visualFocus
            cornerRadius: control.cornerRadius
            contrastThemeActive: control.contrastThemeActive
            ringColor: control.focusRingColor
            innerColor: control.focusInnerColor
        }
    }
}
