// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MultiStreamRosterDrawer: Protocol v8 viewer & stream roster drawer for the
// Play window. Admins see all connected viewers with per-viewer input policy
// controls ("Interactive", "Gamepad only", "View only"), panic-mute toggle
// ("Pause guest input"), and "Remove viewer". Guests see only their own status
// and input policy for privacy isolation.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face
import "kit" as Kit

FocusScope {
    id: drawer

    property bool drawerOpen: false
    property string pcId: ""
    property int revision: 0

    signal closeRequested()

    readonly property var info: {
        void drawer.revision;
        if (!drawer.drawerOpen || drawer.pcId.length === 0)
            return ({});
        return App.multiStreamInfoFor(drawer.pcId);
    }
    readonly property bool isAdmin: String(drawer.info.myRole || "guest") === "admin"
    readonly property string myInputPolicyLabel: String(drawer.info.myInputPolicyLabel || qsTr("Interactive"))
    readonly property var rosterRows: drawer.info.roster || []
    readonly property var streamRows: drawer.info.streams || []
    readonly property int activeStreams: Number(drawer.info.activeStreams || drawer.streamRows.length || 1)
    readonly property int maxStreams: Math.max(1, Number(drawer.info.maxStreams || 1))
    readonly property bool anyGuestPaused: {
        for (let i = 0; i < drawer.rosterRows.length; ++i) {
            if (!Boolean(drawer.rosterRows[i].isSelf) && Boolean(drawer.rosterRows[i].inputPaused))
                return true;
        }
        return false;
    }

    readonly property var policyLabels: [qsTr("Interactive"), qsTr("Gamepad only"), qsTr("View only")]
    readonly property var policyTokens: ["interactive", "gamepad_only", "view_only"]

    visible: drawer.drawerOpen
    enabled: drawer.drawerOpen
    implicitWidth: Tokens.desktopInspectorWidth
    width: Tokens.desktopInspectorWidth

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            drawer.revision += 1;
            if (drawer.pcId.length > 0) {
                App.refreshRoster(drawer.pcId);
                App.refreshDisplays(drawer.pcId);
            }
            closeDrawerBtn.forceActiveFocus(Qt.TabFocusReason);
        }
    }

    Connections {
        target: App
        enabled: drawer.drawerOpen
        function onScreenStateChanged() { drawer.revision += 1; }
    }

    Keys.onEscapePressed: function (event) {
        drawer.closeRequested();
        event.accepted = true;
    }

    Rectangle {
        anchors.fill: parent
        radius: Tokens.radiusDialog
        color: Theme.playPillSurface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.playPillBorder

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.s5
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Viewers")
                    color: Theme.playPillText
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                }

                Label {
                    text: qsTr("%1 of %2").arg(drawer.activeStreams).arg(drawer.maxStreams)
                    color: Theme.playPillMuted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textMonoDetail
                }

                Kit.OutlineButton {
                    id: closeDrawerBtn
                    objectName: "rosterDrawerCloseButton"
                    size: Kit.DishButton.Small
                    text: qsTr("Close")
                    onClicked: drawer.closeRequested()
                }
            }

            // Admin panic-mute control.
            Rectangle {
                visible: drawer.isAdmin && drawer.rosterRows.length > 1
                Layout.fillWidth: true
                implicitHeight: panicCol.implicitHeight + Tokens.s4
                radius: Tokens.radiusTile
                color: drawer.anyGuestPaused ? Theme.playPillErrorFill : Theme.playPillKeySurface
                border.width: 1
                border.color: drawer.anyGuestPaused ? Theme.playPillError : Theme.playPillBorder

                ColumnLayout {
                    id: panicCol
                    anchors.fill: parent
                    anchors.margins: Tokens.s3
                    spacing: Tokens.s2

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Label {
                            Layout.fillWidth: true
                            text: drawer.anyGuestPaused
                                  ? qsTr("Guest input paused")
                                  : qsTr("Pause guest input")
                            color: drawer.anyGuestPaused ? Theme.playPillError : Theme.playPillText
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                        }

                        Kit.DishButton {
                            objectName: "rosterPanicMuteButton"
                            size: Kit.DishButton.Small
                            variant: drawer.anyGuestPaused ? Kit.DishButton.Primary : Kit.DishButton.Outline
                            text: drawer.anyGuestPaused ? qsTr("Resume guest input") : qsTr("Pause guest input")
                            onClicked: App.setRosterPanicMute(drawer.pcId, !drawer.anyGuestPaused)
                        }
                    }
                }
            }

            // Guest self-only view notice.
            Kit.Callout {
                visible: !drawer.isAdmin
                Layout.fillWidth: true
                tone: Kit.Callout.Info
                text: qsTr("Your access: %1").arg(drawer.myInputPolicyLabel)
            }

            ScrollView {
                id: rosterScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true

                ColumnLayout {
                    width: rosterScroll.availableWidth
                    spacing: Tokens.s3

                    Repeater {
                        model: drawer.rosterRows
                        delegate: Rectangle {
                            id: viewerCard
                            required property var modelData
                            readonly property string viewerStreamId: String(viewerCard.modelData.streamId || "")
                            readonly property string viewerName: String(viewerCard.modelData.deviceName || qsTr("Device"))
                            readonly property string viewerPolicy: String(viewerCard.modelData.inputPolicy || "interactive")
                            readonly property string viewerPolicyLabel: String(viewerCard.modelData.inputPolicyLabel || qsTr("Interactive"))
                            readonly property bool viewerIsSelf: Boolean(viewerCard.modelData.isSelf)
                            readonly property bool viewerPaused: Boolean(viewerCard.modelData.inputPaused)

                            Layout.fillWidth: true
                            implicitHeight: viewerCol.implicitHeight + Tokens.s6
                            radius: Tokens.radiusTile
                            color: Theme.playPillKeySurface
                            border.width: 1
                            border.color: viewerCard.viewerIsSelf ? Theme.playPillPrimary : Theme.playPillBorder

                            ColumnLayout {
                                id: viewerCol
                                anchors.fill: parent
                                anchors.margins: Tokens.s3
                                spacing: Tokens.s3

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Tokens.s2

                                    Label {
                                        Layout.fillWidth: true
                                        text: viewerCard.viewerIsSelf
                                              ? qsTr("%1 (This PC)").arg(viewerCard.viewerName)
                                              : viewerCard.viewerName
                                        color: Theme.playPillText
                                        font.pixelSize: Tokens.textBase
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }

                                    Kit.CapabilityChip {
                                        text: viewerCard.viewerPaused
                                              ? qsTr("Paused")
                                              : viewerCard.viewerPolicyLabel
                                        tone: viewerCard.viewerPaused
                                              ? Kit.CapabilityChip.Warn
                                              : (viewerCard.viewerPolicy === "view_only"
                                                 ? Kit.CapabilityChip.Neutral
                                                 : Kit.CapabilityChip.Ok)
                                    }
                                }

                                Kit.SegmentedControl {
                                    visible: drawer.isAdmin && !viewerCard.viewerIsSelf
                                             && viewerCard.viewerStreamId.length > 0
                                    Layout.fillWidth: true
                                    small: true
                                    options: drawer.policyLabels
                                    value: {
                                        const idx = drawer.policyTokens.indexOf(viewerCard.viewerPolicy);
                                        return drawer.policyLabels[idx >= 0 ? idx : 0];
                                    }
                                    onPicked: function (option) {
                                        const idx = drawer.policyLabels.indexOf(option);
                                        if (idx >= 0) {
                                            App.setViewerInputPolicy(drawer.pcId,
                                                                     viewerCard.viewerStreamId,
                                                                     drawer.policyTokens[idx]);
                                        }
                                    }
                                }

                                RowLayout {
                                    visible: drawer.isAdmin && !viewerCard.viewerIsSelf
                                             && viewerCard.viewerStreamId.length > 0
                                    Layout.fillWidth: true

                                    Item { Layout.fillWidth: true }

                                    Kit.DishButton {
                                        size: Kit.DishButton.Small
                                        variant: Kit.DishButton.Destructive
                                        text: qsTr("Remove viewer")
                                        onClicked: App.removeViewerFromStream(drawer.pcId,
                                                                              viewerCard.viewerStreamId)
                                    }
                                }
                            }
                        }
                    }

                    Label {
                        visible: drawer.rosterRows.length === 0
                        Layout.fillWidth: true
                        text: qsTr("Only this PC is viewing right now.")
                        color: Theme.playPillMuted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }
}
