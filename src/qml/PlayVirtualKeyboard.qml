// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayVirtualKeyboard: D-99 lightweight built-in on-screen keyboard for
// Desktop Mode (summoned from Play Command Overlay or controller Y in Desktop
// Mode). Built on Kit.PlaySideDrawer (`dockBottom: true`, `Popup.Item`,
// `Popup.NoAutoClose`) so Escape, scrim clicks, and focus scoping stay unified.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.PlaySideDrawer {
    id: osk

    property bool keyboardOpen: false
    property bool shifted: false
    property string bufferText: ""

    signal textSubmitted(string text)
    signal specialKeyPressed(string keyToken)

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

    dockBottom: true
    drawerOpen: osk.keyboardOpen
    initialFocusItem: closeKeyBtn

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Tokens.s5
        spacing: Tokens.s2

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: Tokens.minTouch
                radius: Tokens.radiusControl
                color: Theme.playPillKeySurface
                border.width: 1
                border.color: Theme.playPillBorder

                Text {
                    anchors.fill: parent
                    anchors.leftMargin: Tokens.s4
                    anchors.rightMargin: Tokens.s4
                    text: osk.bufferText.length > 0 ? osk.bufferText : qsTr("Type text to send to PC")
                    color: osk.bufferText.length > 0 ? Theme.playPillText : Theme.playPillMuted
                    font.pixelSize: Tokens.textBody
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideLeft
                }
            }

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Send")
                active: true
                enabled: osk.bufferText.length > 0
                onClicked: {
                    osk.textSubmitted(osk.bufferText);
                    osk.bufferText = "";
                }
            }

            Kit.DarkCinemaButton {
                id: closeKeyBtn
                surface: "key"
                text: qsTr("Close")
                onClicked: osk.closeRequested("done")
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
                    delegate: Kit.DarkCinemaButton {
                        id: keyCap
                        required property string modelData
                        Layout.fillWidth: true
                        surface: "key"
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

        // Control, modifier, and navigation HID keys.
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Shift")
                active: osk.shifted
                onClicked: osk.shifted = !osk.shifted
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Tab")
                onClicked: osk.specialKeyPressed("tab")
            }
            Kit.DarkCinemaButton {
                Layout.fillWidth: true
                surface: "key"
                text: qsTr("Space")
                onClicked: osk.bufferText += " "
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Enter")
                active: true
                onClicked: {
                    if (osk.bufferText.length > 0) {
                        osk.textSubmitted(osk.bufferText);
                        osk.bufferText = "";
                    }
                    osk.specialKeyPressed("enter");
                }
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Backspace")
                onClicked: {
                    if (osk.bufferText.length > 0)
                        osk.bufferText = osk.bufferText.slice(0, -1);
                    else
                        osk.specialKeyPressed("backspace");
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Esc")
                onClicked: osk.specialKeyPressed("esc")
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Ctrl")
                onClicked: osk.specialKeyPressed("ctrl")
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Alt")
                onClicked: osk.specialKeyPressed("alt")
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Win")
                onClicked: osk.specialKeyPressed("win")
            }
            Item { Layout.fillWidth: true }
            Kit.DarkCinemaButton {
                surface: "key"
                text: "←"
                Accessible.name: qsTr("Left arrow")
                onClicked: osk.specialKeyPressed("left")
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: "↑"
                Accessible.name: qsTr("Up arrow")
                onClicked: osk.specialKeyPressed("up")
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: "↓"
                Accessible.name: qsTr("Down arrow")
                onClicked: osk.specialKeyPressed("down")
            }
            Kit.DarkCinemaButton {
                surface: "key"
                text: "→"
                Accessible.name: qsTr("Right arrow")
                onClicked: osk.specialKeyPressed("right")
            }
        }
    }
}
