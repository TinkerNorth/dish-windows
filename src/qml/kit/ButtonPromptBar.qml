// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ButtonPromptBar — D-100 36 px contextual bottom button prompt bar for
// Windows gaming handhelds. Dynamically adapts glyphs to the active controller
// family (Xbox A/B/X/Y, PlayStation Cross/Circle/Square/Triangle, Nintendo).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Rectangle {
    id: promptBar

    property string confirmGlyph: "A"
    property string confirmLabel: qsTr("Select")
    property string backGlyph: "B"
    property string backLabel: qsTr("Back")
    property bool showBack: false
    property string secondaryGlyph: "X"
    property string secondaryLabel: qsTr("Scan")
    property bool showSecondary: true
    property string tertiaryGlyph: "Y"
    property string tertiaryLabel: ""
    property bool showTertiary: false

    implicitHeight: Tokens.handheldPromptBar
    color: Theme.surface

    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 1
        color: Theme.outline
    }

    component PromptChip: RowLayout {
        id: chip
        property string glyphText: ""
        property string actionText: ""
        spacing: Tokens.s2

        Rectangle {
            radius: Tokens.radiusPill
            color: Theme.surfaceDim
            border.width: 1
            border.color: Theme.outline
            implicitWidth: Math.max(Tokens.s6, glyphLbl.implicitWidth + Tokens.s3)
            implicitHeight: Tokens.s6

            Text {
                id: glyphLbl
                anchors.centerIn: parent
                text: chip.glyphText
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                font.weight: Font.DemiBold
                color: Theme.onSurface
            }
        }

        Label {
            text: chip.actionText
            font.pixelSize: Tokens.textDetail
            color: Theme.muted
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Tokens.s6
        anchors.rightMargin: Tokens.s6
        spacing: Tokens.s6

        PromptChip {
            glyphText: promptBar.confirmGlyph
            actionText: promptBar.confirmLabel
        }

        PromptChip {
            visible: promptBar.showBack
            glyphText: promptBar.backGlyph
            actionText: promptBar.backLabel
        }

        PromptChip {
            visible: promptBar.showSecondary && promptBar.secondaryLabel.length > 0
            glyphText: promptBar.secondaryGlyph
            actionText: promptBar.secondaryLabel
        }

        PromptChip {
            visible: promptBar.showTertiary && promptBar.tertiaryLabel.length > 0
            glyphText: promptBar.tertiaryGlyph
            actionText: promptBar.tertiaryLabel
        }

        Item { Layout.fillWidth: true }
    }
}
