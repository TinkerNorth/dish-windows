// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer — D-101 progressive-disclosure 6-control per-PC
// stream quick settings drawer (Resolution/FPS, Bitrate, HDR, Frame pacing,
// Codec, Sound format). Every control defaults to Auto and resets cleanly.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Rectangle {
    id: drawer

    property string pcId: ""
    property bool drawerOpen: false

    property int draftMaxWidth: 0
    property int draftMaxHeight: 0
    property int draftMaxFps: 0
    property int draftMaxBitrateKbps: 0
    property string draftHdr: "auto"
    property string draftPacingMode: "auto"
    property string draftCodec: "auto"
    property int draftAudioChannels: 0

    signal closeRequested()

    function reloadFromStore() {
        if (drawer.pcId.length === 0)
            return;
        const m = App.streamQuickSettings(drawer.pcId);
        drawer.draftMaxWidth = Number(m.maxWidth || 0);
        drawer.draftMaxHeight = Number(m.maxHeight || 0);
        drawer.draftMaxFps = Number(m.maxFps || 0);
        drawer.draftMaxBitrateKbps = Number(m.maxBitrateKbps || 0);
        drawer.draftHdr = String(m.hdr || "auto");
        drawer.draftPacingMode = String(m.pacingMode || "auto");
        drawer.draftCodec = String(m.codec || "auto");
        drawer.draftAudioChannels = Number(m.audioChannels || 0);
    }

    function commit() {
        if (drawer.pcId.length === 0)
            return;
        App.saveStreamQuickSettings(drawer.pcId, {
            maxWidth: drawer.draftMaxWidth,
            maxHeight: drawer.draftMaxHeight,
            maxFps: drawer.draftMaxFps,
            maxBitrateKbps: drawer.draftMaxBitrateKbps,
            hdr: drawer.draftHdr,
            pacingMode: drawer.draftPacingMode,
            codec: drawer.draftCodec,
            audioChannels: drawer.draftAudioChannels
        });
    }

    onDrawerOpenChanged: {
        if (drawer.drawerOpen)
            drawer.reloadFromStore();
    }
    onPcIdChanged: {
        if (drawer.drawerOpen)
            drawer.reloadFromStore();
    }

    visible: drawer.drawerOpen
    enabled: drawer.drawerOpen
    width: Math.min(Tokens.handheldDrawerWidth, parent ? parent.width - Tokens.s8 : Tokens.handheldDrawerWidth)
    radius: Tokens.radiusDialog
    color: Theme.playPillSurface
    border.width: Theme.contrastThemeActive ? 2 : 1
    border.color: Theme.playPillBorder

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
    }

    component ChoiceChip: AbstractButton {
        id: chip
        property bool selected: false
        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch, chipLabel.implicitHeight + Tokens.s3)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.RadioButton
        Accessible.checked: chip.selected
        Accessible.name: chip.text

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusChip
                color: chip.selected ? Theme.playPillActiveFill
                     : chip.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: chip.selected ? Theme.playPillPrimary : Theme.playPillBorder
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
            font.weight: chip.selected ? Font.DemiBold : Font.Normal
            color: chip.selected ? Theme.playPillPrimary : Theme.playPillText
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
                    text: qsTr("Stream settings")
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.playPillText
                    Layout.fillWidth: true
                }

                ChoiceChip {
                    text: qsTr("Reset to Auto")
                    onClicked: {
                        if (drawer.pcId.length > 0) {
                            App.resetStreamQuickSettings(drawer.pcId);
                            drawer.reloadFromStore();
                        }
                    }
                }

                ChoiceChip {
                    text: qsTr("Done")
                    onClicked: drawer.closeRequested()
                }
            }

            // 1. Resolution / FPS
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Resolution and frame rate")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftMaxWidth === 0 && drawer.draftMaxFps === 0
                        onClicked: {
                            drawer.draftMaxWidth = 0;
                            drawer.draftMaxHeight = 0;
                            drawer.draftMaxFps = 0;
                            drawer.commit();
                        }
                    }
                    ChoiceChip {
                        text: qsTr("1080p 60")
                        selected: drawer.draftMaxHeight === 1080 && drawer.draftMaxFps === 60
                        onClicked: {
                            drawer.draftMaxWidth = 1920;
                            drawer.draftMaxHeight = 1080;
                            drawer.draftMaxFps = 60;
                            drawer.commit();
                        }
                    }
                    ChoiceChip {
                        text: qsTr("1080p 120")
                        selected: drawer.draftMaxHeight === 1080 && drawer.draftMaxFps === 120
                        onClicked: {
                            drawer.draftMaxWidth = 1920;
                            drawer.draftMaxHeight = 1080;
                            drawer.draftMaxFps = 120;
                            drawer.commit();
                        }
                    }
                    ChoiceChip {
                        text: qsTr("1440p 120")
                        selected: drawer.draftMaxHeight === 1440 && drawer.draftMaxFps === 120
                        onClicked: {
                            drawer.draftMaxWidth = 2560;
                            drawer.draftMaxHeight = 1440;
                            drawer.draftMaxFps = 120;
                            drawer.commit();
                        }
                    }
                    ChoiceChip {
                        text: qsTr("4K 60")
                        selected: drawer.draftMaxHeight === 2160 && drawer.draftMaxFps === 60
                        onClicked: {
                            drawer.draftMaxWidth = 3840;
                            drawer.draftMaxHeight = 2160;
                            drawer.draftMaxFps = 60;
                            drawer.commit();
                        }
                    }
                }
            }

            // 2. Bitrate
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Bitrate limit")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftMaxBitrateKbps === 0
                        onClicked: { drawer.draftMaxBitrateKbps = 0; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("20 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 20000
                        onClicked: { drawer.draftMaxBitrateKbps = 20000; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("50 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 50000
                        onClicked: { drawer.draftMaxBitrateKbps = 50000; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("100 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 100000
                        onClicked: { drawer.draftMaxBitrateKbps = 100000; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("150 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 150000
                        onClicked: { drawer.draftMaxBitrateKbps = 150000; drawer.commit(); }
                    }
                }
            }

            // 3. HDR
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("HDR")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftHdr === "auto"
                        onClicked: { drawer.draftHdr = "auto"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("On")
                        selected: drawer.draftHdr === "on"
                        onClicked: { drawer.draftHdr = "on"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("Off")
                        selected: drawer.draftHdr === "off"
                        onClicked: { drawer.draftHdr = "off"; drawer.commit(); }
                    }
                }
            }

            // 4. Frame pacing
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Frame pacing")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftPacingMode === "auto"
                        onClicked: { drawer.draftPacingMode = "auto"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("Lowest latency")
                        selected: drawer.draftPacingMode === "lowest_latency"
                        onClicked: { drawer.draftPacingMode = "lowest_latency"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("Balanced")
                        selected: drawer.draftPacingMode === "balanced"
                        onClicked: { drawer.draftPacingMode = "balanced"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("Smoothest")
                        selected: drawer.draftPacingMode === "smooth"
                        onClicked: { drawer.draftPacingMode = "smooth"; drawer.commit(); }
                    }
                }
            }

            // 5. Codec
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Video codec")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftCodec === "auto"
                        onClicked: { drawer.draftCodec = "auto"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("AV1")
                        selected: drawer.draftCodec === "av1"
                        onClicked: { drawer.draftCodec = "av1"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("HEVC")
                        selected: drawer.draftCodec === "hevc"
                        onClicked: { drawer.draftCodec = "hevc"; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("H.264")
                        selected: drawer.draftCodec === "h264"
                        onClicked: { drawer.draftCodec = "h264"; drawer.commit(); }
                    }
                }
            }

            // 6. Sound format
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Sound format")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftAudioChannels === 0
                        onClicked: { drawer.draftAudioChannels = 0; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("Stereo")
                        selected: drawer.draftAudioChannels === 2
                        onClicked: { drawer.draftAudioChannels = 2; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("5.1 surround")
                        selected: drawer.draftAudioChannels === 6
                        onClicked: { drawer.draftAudioChannels = 6; drawer.commit(); }
                    }
                    ChoiceChip {
                        text: qsTr("7.1 surround")
                        selected: drawer.draftAudioChannels === 8
                        onClicked: { drawer.draftAudioChannels = 8; drawer.commit(); }
                    }
                }
            }
        }
    }
}
