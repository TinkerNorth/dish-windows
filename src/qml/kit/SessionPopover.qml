// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SessionPopover — multi-PC session status flyout anchored to the header pill
// (S0..S9, D-69). Pure kit component: consumes immutable entries & emits intents.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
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

    readonly property real maxPopoverWidth: Overlay.overlay && Overlay.overlay.width > 0
        ? Math.min(Tokens.sheetMaxWidth, Math.max(240, Overlay.overlay.width - Tokens.s8))
        : Tokens.sheetMaxWidth
    readonly property real maxPopoverHeight: Overlay.overlay && Overlay.overlay.height > 0
        ? Math.max(180, Overlay.overlay.height - Tokens.s16)
        : 480

    width: Math.min(Math.round(320 * Math.min(Tokens.textScale, 1.5)), popover.maxPopoverWidth)
    height: Math.min(popoverLayout.implicitHeight + popover.topPadding + popover.bottomPadding,
                     popover.maxPopoverHeight)
    margins: Tokens.s4
    padding: Tokens.cardInset
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outlineStrong
        layer.enabled: !Theme.contrastThemeActive
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.contrastThemeActive ? 0.0 : Math.min(1.0, Theme.shadowOverlayBlur / 64.0)
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }
    }

    contentItem: ColumnLayout {
        id: popoverLayout
        spacing: Tokens.s4

        Text {
            text: popover.summaryTitle
            font.pixelSize: Tokens.textHeading
            font.weight: Font.DemiBold
            color: Theme.onSurface
            wrapMode: Text.WordWrap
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

        ScrollView {
            id: entriesScroll
            clip: true
            contentWidth: availableWidth
            focusPolicy: Qt.NoFocus
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical.policy: ScrollBar.AsNeeded
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: entriesColumn.implicitHeight

            ColumnLayout {
                id: entriesColumn
                width: entriesScroll.availableWidth
                spacing: Tokens.s3

                Repeater {
                    model: popover.entries
                    delegate: Rectangle {
                        id: rowItem
                        required property var modelData
                        readonly property bool isLive: Boolean(modelData.liveLink)
                        readonly property bool isConnecting: !rowItem.isLive
                            && (String(modelData.linkState) === "connecting"
                                || String(modelData.linkState) === "launching"
                                || String(modelData.linkState) === "pairing"
                                || (String(modelData.kind) === "moonlight"
                                    && (String(modelData.moonlightSessionState || "") === "joining"
                                        || String(modelData.moonlightSessionState || "") === "appsLoading"
                                        || String(modelData.moonlightSessionState || "") === "pairingPin")))
                        readonly property string pcId: String(modelData.id || "")
                        readonly property string pcKind: String(modelData.kind || "satellite")

                        Layout.fillWidth: true
                        implicitHeight: rowLayout.implicitHeight + Tokens.s4
                        radius: Tokens.radiusButton
                        color: Theme.surfaceDim
                        border.width: Theme.contrastThemeActive ? 1 : 0
                        border.color: Theme.onSurface

                        ColumnLayout {
                            id: rowLayout
                            anchors.fill: parent
                            anchors.margins: Tokens.s2
                            spacing: Tokens.s2

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s3

                                StatusMark {
                                    stateToken: rowItem.isLive ? "live"
                                              : rowItem.isConnecting ? "connecting"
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
                                              : rowItem.isConnecting
                                              ? qsTr("Connecting…")
                                              : qsTr("Offline")
                                        font.pixelSize: Tokens.textDetail
                                        color: Theme.mutedStrong
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                }
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2

                                DishButton {
                                    text: rowItem.isLive ? qsTr("Disconnect")
                                        : rowItem.isConnecting ? qsTr("Cancel")
                                        : qsTr("Connect")
                                    variant: DishButton.Outline
                                    size: DishButton.Small
                                    onClicked: {
                                        if (rowItem.isLive || rowItem.isConnecting) {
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
                }

                Text {
                    visible: popover.entries.length === 0
                    text: qsTr("No PCs connected yet.")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }
}
