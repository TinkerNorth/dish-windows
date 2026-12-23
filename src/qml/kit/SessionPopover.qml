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

    // Synced in place only while visible so closed popovers do zero row churn
    // and open popovers update rows without destroying delegates.
    ListModel { id: entriesModel }

    function syncEntries() {
        const list = popover.entries || [];
        const alive = {};
        for (let i = 0; i < list.length; ++i)
            alive[String(list[i].id || "")] = true;

        for (let r = entriesModel.count - 1; r >= 0; --r) {
            if (!alive[entriesModel.get(r).pcId])
                entriesModel.remove(r);
        }
        for (let i = 0; i < list.length; ++i) {
            const raw = list[i];
            const row = {
                pcId: String(raw.id || ""),
                pcKind: String(raw.kind || "satellite"),
                label: String(raw.label || ""),
                linkState: String(raw.linkState || ""),
                liveLink: Boolean(raw.liveLink),
                ownSlots: Number(raw.ownSlots || 0),
                otherSlots: Number(raw.otherSlots || 0),
                maxControllers: Number(raw.maxControllers || 16),
                moonlightSessionState: String(raw.moonlightSessionState || "")
            };
            if (i >= entriesModel.count || entriesModel.get(i).pcId !== row.pcId) {
                let existing = -1;
                for (let j = i + 1; j < entriesModel.count; ++j) {
                    if (entriesModel.get(j).pcId === row.pcId) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    entriesModel.move(existing, i, 1);
                } else {
                    entriesModel.insert(i, row);
                    continue;
                }
            }
            const cur = entriesModel.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    entriesModel.setProperty(i, k, row[k]);
            }
        }
    }

    onEntriesChanged: if (popover.visible) popover.syncEntries()
    onVisibleChanged: {
        if (popover.visible)
            popover.syncEntries();
        else if (entriesModel.count > 0)
            entriesModel.clear();
    }
    Component.onCompleted: if (popover.visible) popover.syncEntries()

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
        layer.enabled: popover.visible && !Theme.contrastThemeActive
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
                    model: entriesModel
                    delegate: Rectangle {
                        id: rowItem
                        required property string pcId
                        required property string pcKind
                        required property string label
                        required property string linkState
                        required property bool liveLink
                        required property int ownSlots
                        required property int otherSlots
                        required property int maxControllers
                        required property string moonlightSessionState

                        readonly property bool isLive: rowItem.liveLink
                        readonly property bool isConnecting: !rowItem.isLive
                            && (rowItem.linkState === "connecting"
                                || rowItem.linkState === "launching"
                                || rowItem.linkState === "pairing"
                                || (rowItem.pcKind === "moonlight"
                                    && (rowItem.moonlightSessionState === "joining"
                                        || rowItem.moonlightSessionState === "appsLoading"
                                        || rowItem.moonlightSessionState === "pairingPin")))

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
                                              : rowItem.linkState === "stale" ? "error"
                                              : "ready"
                                }

                                ColumnLayout {
                                    spacing: Tokens.s0
                                    Layout.fillWidth: true

                                    Text {
                                        text: rowItem.label
                                        font.pixelSize: Tokens.textBody
                                        font.weight: Font.DemiBold
                                        color: Theme.onSurface
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                    Text {
                                        text: rowItem.isLive
                                              ? qsTr("%1 of %2 slots")
                                                  .arg(rowItem.ownSlots + rowItem.otherSlots)
                                                  .arg(rowItem.maxControllers)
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
                                    Accessible.description: rowItem.label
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
                                    Accessible.description: rowItem.label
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
                    visible: entriesModel.count === 0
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
