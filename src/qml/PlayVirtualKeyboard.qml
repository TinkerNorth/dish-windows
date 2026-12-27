// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayVirtualKeyboard — D-99 lightweight built-in on-screen keyboard for
// Desktop Mode (summoned from Play Command Overlay or controller Y in Desktop
// Mode). Sends UTF-8 text via Protocol 7 MSG_TEXT or Moonlight UTF-8 text.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Rectangle {
    id: osk

    property bool keyboardOpen: false
    property bool shifted: false
    property string bufferText: ""

    signal textSubmitted(string text)
    signal specialKeyPressed(string keyToken)
    signal closeRequested()

    readonly property var rowsLower: [
        ["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"],
        ["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"],
        ["a", "s", "d", "f", "g", "h", "j", "k", "l", "-"],
        ["z", "x", "c", "v", "b", "n", "m", ".", "/", "@"]
    ]
    readonly property var rowsUpper: [
        ["!", "@", "#", "$", "%", "^", "&", "*", "(", ")"],
        ["Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"],
        ["A", "S", "D", "F", "G", "H", "J", "K", "L", "_"],
        ["Z", "X", "C", "V", "B", "N", "M", ",", ":", "?"]
    ]

    visible: osk.keyboardOpen
    enabled: osk.keyboardOpen
    radius: Tokens.radiusDialog
    color: Theme.playPillSurface
    border.width: Theme.contrastThemeActive ? 2 : 1
    border.color: Theme.playPillBorder

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
    }

    component KeyCap: AbstractButton {
        id: cap
        property bool accent: false
        implicitHeight: Tokens.minTouch
        leftPadding: Tokens.s3
        rightPadding: Tokens.s3
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.Button
        Accessible.name: cap.text

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusChip
                color: cap.accent ? Theme.playPillActiveFill
                     : cap.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: cap.accent ? Theme.playPillPrimary : Theme.playPillBorder
            }
            Face.FocusFace {
                anchors.fill: parent
                active: cap.visualFocus
                cornerRadius: Tokens.radiusChip
                contrastThemeActive: Theme.contrastThemeActive
                ringColor: Theme.playPillText
                innerColor: Theme.playPillSurface
            }
        }
        contentItem: Text {
            text: cap.text
            font.pixelSize: Tokens.textBody
            font.weight: Font.DemiBold
            color: cap.accent ? Theme.playPillPrimary : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Tokens.s5
        spacing: Tokens.s3

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: Tokens.minTouch
                radius: Tokens.radiusControl
                color: Theme.surface
                border.width: 1
                border.color: Theme.playPillBorder

                Text {
                    anchors.fill: parent
                    anchors.leftMargin: Tokens.s4
                    anchors.rightMargin: Tokens.s4
                    text: osk.bufferText.length > 0 ? osk.bufferText : qsTr("Type text to send to PC")
                    color: osk.bufferText.length > 0 ? Theme.onSurface : Theme.muted
                    font.pixelSize: Tokens.textBody
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideLeft
                }
            }

            KeyCap {
                text: qsTr("Send")
                accent: true
                enabled: osk.bufferText.length > 0
                onClicked: {
                    osk.textSubmitted(osk.bufferText);
                    osk.bufferText = "";
                }
            }

            KeyCap {
                text: qsTr("Close")
                onClicked: osk.closeRequested()
            }
        }

        Repeater {
            model: osk.shifted ? osk.rowsUpper : osk.rowsLower
            delegate: RowLayout {
                id: keyRow
                required property var modelData
                Layout.fillWidth: true
                spacing: Tokens.s2

                Repeater {
                    model: keyRow.modelData
                    delegate: KeyCap {
                        id: keyCap
                        required property string modelData
                        Layout.fillWidth: true
                        text: keyCap.modelData
                        onClicked: {
                            osk.bufferText += keyCap.modelData;
                            if (osk.shifted)
                                osk.shifted = false;
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            KeyCap {
                text: qsTr("Shift")
                accent: osk.shifted
                onClicked: osk.shifted = !osk.shifted
            }
            KeyCap {
                Layout.fillWidth: true
                text: qsTr("Space")
                onClicked: osk.bufferText += " "
            }
            KeyCap {
                text: qsTr("Backspace")
                onClicked: {
                    if (osk.bufferText.length > 0)
                        osk.bufferText = osk.bufferText.slice(0, -1);
                }
            }
            KeyCap {
                text: qsTr("Esc")
                onClicked: osk.specialKeyPressed("esc")
            }
            KeyCap {
                text: qsTr("Win")
                onClicked: osk.specialKeyPressed("win")
            }
        }
    }
}
