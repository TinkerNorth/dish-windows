// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HandheldNavBar — D-100 48 px top navigation bar for Windows gaming handhelds
// (ROG Ally, Legion Go, MSI Claw). Replaces the desktop left rail with LB / RB
// shoulder-bumper tab switching and oversized touch/gamepad hit targets.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Rectangle {
    id: navBar

    property var destinations: []
    property int currentIndex: 0
    property string prevTabGlyph: "LB"
    property string nextTabGlyph: "RB"

    signal tabSelected(int index)

    implicitHeight: Tokens.handheldNavBar
    color: Theme.surface

    Rectangle {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 1
        color: Theme.outline
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Tokens.s4
        anchors.rightMargin: Tokens.s4
        spacing: Tokens.s3

        Rectangle {
            radius: Tokens.radiusChip
            color: Theme.surfaceVariant
            border.width: 1
            border.color: Theme.outline
            implicitWidth: lbText.implicitWidth + Tokens.s4
            implicitHeight: Tokens.s7

            Text {
                id: lbText
                anchors.centerIn: parent
                text: navBar.prevTabGlyph
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                font.weight: Font.DemiBold
                color: Theme.muted
            }
        }

        Repeater {
            model: navBar.destinations
            delegate: AbstractButton {
                id: tabBtn
                required property int index
                required property var modelData
                readonly property bool active: index === navBar.currentIndex

                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: Tokens.s1
                Layout.bottomMargin: Tokens.s1
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                Accessible.role: Accessible.PageTab
                Accessible.name: String(tabBtn.modelData.label || "")

                onClicked: navBar.tabSelected(tabBtn.index)

                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: Tokens.radiusChip
                        color: tabBtn.active ? Theme.primaryFill
                             : tabBtn.hovered ? Theme.primaryHover
                             : "transparent"
                        border.width: tabBtn.active ? 1 : 0
                        border.color: Theme.primary
                    }
                    Face.FocusFace {
                        anchors.fill: parent
                        active: tabBtn.visualFocus
                        cornerRadius: Tokens.radiusChip
                        contrastThemeActive: Theme.contrastThemeActive
                        ringColor: Theme.focusRing
                        innerColor: Theme.surface
                    }
                }

                contentItem: Label {
                    text: String(tabBtn.modelData.label || "")
                    font.pixelSize: Tokens.textBody
                    font.weight: tabBtn.active ? Font.DemiBold : Font.Normal
                    color: tabBtn.active ? Theme.onSurface : Theme.muted
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
            }
        }

        Rectangle {
            radius: Tokens.radiusChip
            color: Theme.surfaceVariant
            border.width: 1
            border.color: Theme.outline
            implicitWidth: rbText.implicitWidth + Tokens.s4
            implicitHeight: Tokens.s7

            Text {
                id: rbText
                anchors.centerIn: parent
                text: navBar.nextTabGlyph
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                font.weight: Font.DemiBold
                color: Theme.muted
            }
        }
    }
}
