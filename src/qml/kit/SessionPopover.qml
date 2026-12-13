// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SessionPopover — multi-PC session status flyout anchored to the header pill
// (S0..S9, D-69). Pure kit component: consumes immutable entries & emits intents.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Popup {
    id: popover

    property var entries: []
    property string keepAwakeReach: "off"
    property string summaryTitle: ""

    signal openPcRequested(string pcId)
    signal connectPcRequested(string pcId, string kind)
    signal disconnectPcRequested(string pcId, string kind)

    width: 320
    padding: Tokens.cardInset
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outlineStrong
    }

    contentItem: ColumnLayout {
        spacing: Tokens.s4

        Text {
            text: popover.summaryTitle
            font.pixelSize: Tokens.textHeading
            font.weight: Font.DemiBold
            color: Theme.onSurface
            Layout.fillWidth: true
        }

        Text {
            visible: popover.keepAwakeReach !== "off"
            text: popover.keepAwakeReach === "display"
                  ? qsTr("Keeping PC and display awake while active")
                  : qsTr("Keeping PC awake while active")
            font.pixelSize: Tokens.textDetail
            color: Theme.mutedStrong
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        Repeater {
            model: popover.entries
            delegate: Rectangle {
                id: rowItem
                required property var modelData
                readonly property bool isLive: Boolean(modelData.liveLink)
                readonly property string pcId: String(modelData.id || "")
                readonly property string pcKind: String(modelData.kind || "satellite")

                Layout.fillWidth: true
                implicitHeight: rowLayout.implicitHeight + Tokens.s4
                radius: Tokens.radiusButton
                color: Theme.surfaceDim
                border.width: Theme.contrastThemeActive ? 1 : 0
                border.color: Theme.onSurface

                RowLayout {
                    id: rowLayout
                    anchors.fill: parent
                    anchors.margins: Tokens.s2
                    spacing: Tokens.s3

                    StatusMark {
                        stateToken: rowItem.isLive ? "live"
                                  : String(rowItem.modelData.linkState) === "connecting" ? "connecting"
                                  : String(rowItem.modelData.linkState) === "stale" ? "error"
                                  : "ready"
                    }

                    ColumnLayout {
                        spacing: Tokens.s0
                        Layout.fillWidth: true

                        Text {
                            text: String(rowItem.modelData.label || "")
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Text {
                            text: rowItem.isLive
                                  ? qsTr("%1 of %2 slots")
                                      .arg(Number(rowItem.modelData.ownSlots || 0) + Number(rowItem.modelData.otherSlots || 0))
                                      .arg(Number(rowItem.modelData.maxControllers || 16))
                                  : qsTr("Offline")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }

                    DishButton {
                        text: rowItem.isLive ? qsTr("Disconnect") : qsTr("Connect")
                        variant: DishButton.Outline
                        size: DishButton.Small
                        onClicked: {
                            if (rowItem.isLive) {
                                popover.disconnectPcRequested(rowItem.pcId, rowItem.pcKind);
                            } else {
                                popover.connectPcRequested(rowItem.pcId, rowItem.pcKind);
                            }
                        }
                    }

                    DishButton {
                        text: qsTr("Open")
                        variant: DishButton.Outline
                        size: DishButton.Small
                        onClicked: {
                            popover.close();
                            popover.openPcRequested(rowItem.pcId);
                        }
                    }
                }
            }
        }

        Text {
            visible: popover.entries.length === 0
            text: qsTr("No PCs connected yet.")
            font.pixelSize: Tokens.textDetail
            color: Theme.muted
            Layout.fillWidth: true
        }
    }
}
