// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer — D-110 live mid-stream "Video stream" drawer.
// Thin wrapper over Shared.StreamSettingsEditor (`domain: "video"`,
// `tier: "live"`, `darkCinema: true`) containing ZERO audio knobs, with
// domain-isolated "Reset video to default", "Save video for this game", and
// "Save video for this PC" actions.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face
import "shared" as Shared

FocusScope {
    id: drawer

    property string pcId: ""
    property string appId: ""
    property bool drawerOpen: false

    property int revision: 0
    property string savedNoticeText: ""

    readonly property var liveMap: {
        void drawer.revision;
        if (!drawer.drawerOpen || drawer.pcId.length === 0)
            return ({});
        return App.streamSettings.liveStreamSettings(drawer.pcId, drawer.appId);
    }
    readonly property bool isMoonlight: Boolean(drawer.liveMap && drawer.liveMap.isMoonlight)
    readonly property bool hasLiveVideoOverrides: Boolean(drawer.liveMap && drawer.liveMap.hasLiveVideoOverrides)

    signal closeRequested()

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            drawer.savedNoticeText = "";
            drawer.revision += 1;
            drawerDoneBtn.forceActiveFocus(Qt.PopupFocusReason);
        }
    }
    onPcIdChanged: {
        if (drawer.drawerOpen)
            drawer.revision += 1;
    }
    onAppIdChanged: {
        if (drawer.drawerOpen)
            drawer.revision += 1;
    }

    Connections {
        target: App.streamSettings
        enabled: drawer.drawerOpen
        function onStreamSettingsChanged() { drawer.revision += 1; }
        function onDisplayProbeChanged() { drawer.revision += 1; }
    }

    Keys.onEscapePressed: function (event) {
        event.accepted = true;
        drawer.closeRequested();
    }

    visible: drawer.drawerOpen
    enabled: drawer.drawerOpen
    width: Math.min(Tokens.handheldDrawerWidth, parent ? parent.width - Tokens.s8 : Tokens.handheldDrawerWidth)

    Rectangle {
        anchors.fill: parent
        radius: Tokens.radiusDialog
        color: Theme.playPillSurface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.playPillBorder
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
    }

    component DrawerChipButton: AbstractButton {
        id: chip
        property bool accent: false
        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch, chipLabel.implicitHeight + Tokens.s3)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.Button
        Accessible.name: chip.text

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusChip
                color: !chip.enabled ? "transparent"
                     : chip.accent ? Theme.playPillActiveFill
                     : chip.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: !chip.enabled ? Theme.playPillBorder
                            : chip.accent ? Theme.playPillPrimary
                            : Theme.playPillBorder
            }
            Face.FocusFace {
                anchors.fill: parent
                active: chip.visualFocus
                cornerRadius: Tokens.radiusChip
                contrastThemeActive: Theme.contrastThemeActive
                ringColor: Theme.playPillText
                innerColor: Theme.playPillSurface
            }
        }
        contentItem: Text {
            id: chipLabel
            text: chip.text
            font.pixelSize: Tokens.textDetail
            font.weight: chip.accent ? Font.DemiBold : Font.Normal
            color: !chip.enabled ? Theme.playPillDisabled
                 : chip.accent ? Theme.playPillPrimary
                 : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    ScrollView {
        id: drawerScroll
        anchors.fill: parent
        anchors.margins: Tokens.s6
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: drawerScroll.availableWidth
            spacing: Tokens.s5

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Text {
                    text: qsTr("Video stream")
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.playPillText
                    Layout.fillWidth: true
                }

                DrawerChipButton {
                    objectName: "videoStreamResetDefault"
                    text: qsTr("Reset video to default")
                    enabled: drawer.hasLiveVideoOverrides
                    onClicked: {
                        if (drawer.pcId.length === 0)
                            return;
                        drawer.savedNoticeText = "";
                        App.streamSettings.resetLiveVideoSettings(drawer.pcId, drawer.appId);
                    }
                }

                DrawerChipButton {
                    id: drawerDoneBtn
                    objectName: "videoStreamDoneButton"
                    text: qsTr("Done")
                    onClicked: drawer.closeRequested()
                }
            }

            Shared.StreamSettingsEditor {
                id: videoEditor
                objectName: "videoStreamEditor"
                Layout.fillWidth: true
                tier: "live"
                domain: "video"
                darkCinema: true
                compact: true
                isMoonlight: drawer.isMoonlight
                settingsMap: drawer.liveMap
                autoDisplaySummary: String(drawer.liveMap.autoDisplaySummary || "")
                onSaveRequested: function (delta) {
                    if (drawer.pcId.length === 0)
                        return;
                    drawer.savedNoticeText = "";
                    App.streamSettings.applyLiveStreamSettings(drawer.pcId, drawer.appId, delta);
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.playPillBorder
            }

            Flow {
                Layout.fillWidth: true
                spacing: Tokens.s2

                DrawerChipButton {
                    objectName: "videoStreamSaveForGame"
                    visible: drawer.appId.length > 0 && drawer.appId !== "desktop"
                    enabled: drawer.hasLiveVideoOverrides
                    accent: enabled
                    text: qsTr("Save video for this game")
                    onClicked: {
                        App.streamSettings.promoteLiveVideoSettingsToGame(drawer.pcId, drawer.appId);
                        drawer.savedNoticeText = qsTr("Video settings saved for this game.");
                    }
                }

                DrawerChipButton {
                    objectName: "videoStreamSaveForPc"
                    enabled: drawer.hasLiveVideoOverrides
                    accent: enabled
                    text: qsTr("Save video for this PC")
                    onClicked: {
                        App.streamSettings.promoteLiveVideoSettingsToPc(drawer.pcId);
                        drawer.savedNoticeText = qsTr("Video settings saved for this PC.");
                    }
                }
            }

            Text {
                visible: drawer.savedNoticeText.length > 0
                text: drawer.savedNoticeText
                font.pixelSize: Tokens.textCaption
                color: Theme.playPillSuccess
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }
}
