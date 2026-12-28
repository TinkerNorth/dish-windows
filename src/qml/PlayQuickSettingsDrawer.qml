// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer — D-103 live mid-stream 10-knob quick settings
// drawer (Resolution, Frame rate up to 240 Hz, HDR, Bitrate limit, Frame
// pacing, Codec, Color detail, Sound format, Display strategy, Input mode).
// Edits apply live to the current session immediately, with explicit
// "Save for this game" and "Save for this PC" scope promotion actions.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Rectangle {
    id: drawer

    property string pcId: ""
    property string appId: ""
    property bool drawerOpen: false

    property string draftResolution: "auto"
    property int draftRefreshRateHz: 0
    property string draftHdr: "auto"
    property int draftMaxBitrateKbps: 0
    property string draftPacingMode: "auto"
    property string draftCodec: "auto"
    property string draftChroma: "auto"
    property int draftAudioChannels: 0
    property string draftDisplayStrategy: "auto"
    property string draftSessionMode: "auto"
    property bool isMoonlight: false
    property bool supportsAv1: true
    property bool supportsPyroWave: false
    property bool supportsChroma444: false
    property int effectiveWidth: 1920
    property int effectiveHeight: 1080
    property int effectiveFps: 60
    property int autoBitrateStartMbps: 15
    property int autoBitrateCeilingMbps: 150
    property bool bitrateGuideExpanded: false
    property string savedNoticeText: ""

    readonly property string bitrateExplanationText: {
        const kbps = drawer.draftMaxBitrateKbps;
        if (kbps <= 0) {
            if (drawer.isMoonlight)
                return qsTr("Auto picks a fixed target bitrate for your resolution, frame rate, HDR, and codec. Changes apply on reconnect.");
            return qsTr("Auto adapts between 2 and %1 Mbps (starting near %2 Mbps for %3x%4 at %5 Hz). It lowers during congestion and caps at 150 Mbps.")
                .arg(drawer.autoBitrateCeilingMbps)
                .arg(drawer.autoBitrateStartMbps)
                .arg(drawer.effectiveWidth)
                .arg(drawer.effectiveHeight)
                .arg(drawer.effectiveFps);
        }
        if (kbps <= 20000)
            return qsTr("20 Mbps upper cap. Fits 720p to 1080p at 60 Hz on busy Wi-Fi. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 50000)
            return qsTr("50 Mbps upper cap. Fits 1080p at 120 Hz or 1440p at 60 Hz on strong Wi-Fi. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 100000)
            return qsTr("100 Mbps upper cap. Fits 1440p at 120 to 144 Hz or 4K at 60 Hz over fast Wi-Fi or Ethernet. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 150000)
            return qsTr("150 Mbps upper cap. Matches Auto's maximum ceiling for 4K at 120 Hz or HDR over Gigabit Ethernet. Still adapts down to 2 Mbps during congestion.");
        return qsTr("200 Mbps upper cap. Raises the ceiling above Auto's 150 Mbps limit for 4K at 120 to 240 Hz, HDR, or 4:4:4 over wired LAN. Still adapts down to 2 Mbps during congestion.");
    }

    signal closeRequested()

    function reloadFromStore() {
        if (drawer.pcId.length === 0)
            return;
        const m = App.liveStreamSettings(drawer.pcId, drawer.appId);
        drawer.draftResolution = String(m.resolution || "auto");
        drawer.draftRefreshRateHz = Number(m.refreshRateHz || 0);
        drawer.draftHdr = String(m.hdr || "auto");
        drawer.draftMaxBitrateKbps = Number(m.maxBitrateKbps || 0);
        drawer.draftPacingMode = String(m.pacingMode || "auto");
        drawer.draftCodec = String(m.codec || "auto");
        drawer.draftChroma = String(m.chroma || "auto");
        drawer.draftAudioChannels = Number(m.audioChannels || 0);
        drawer.draftDisplayStrategy = String(m.displayStrategy || "auto");
        drawer.draftSessionMode = String(m.sessionMode || "auto");
        drawer.isMoonlight = Boolean(m.isMoonlight);
        drawer.supportsAv1 = m.supportsAv1 === undefined ? true : Boolean(m.supportsAv1);
        drawer.supportsPyroWave = Boolean(m.supportsPyroWave);
        drawer.supportsChroma444 = Boolean(m.supportsChroma444);
        drawer.effectiveWidth = Number(m.effectiveWidth || 1920);
        drawer.effectiveHeight = Number(m.effectiveHeight || 1080);
        drawer.effectiveFps = Number(m.effectiveFps || 60);
        drawer.autoBitrateStartMbps = Number(m.effectiveSatelliteAutoStartMbps || 15);
        drawer.autoBitrateCeilingMbps = Number(m.effectiveSatelliteAutoCeilingMbps || 150);
    }

    // Sends ONLY the single edited knob so sparse inheritance is preserved on
    // all untouched knobs across live edits and "Save for this game / PC".
    function commitKnob(key, value) {
        if (drawer.pcId.length === 0)
            return;
        drawer.savedNoticeText = "";
        const delta = {};
        delta[key] = value;
        App.applyLiveStreamSettings(drawer.pcId, drawer.appId, delta);
    }

    function resetAllToAuto() {
        if (drawer.pcId.length === 0)
            return;
        drawer.savedNoticeText = "";
        drawer.draftResolution = "auto";
        drawer.draftRefreshRateHz = 0;
        drawer.draftHdr = "auto";
        drawer.draftMaxBitrateKbps = 0;
        drawer.draftPacingMode = "auto";
        drawer.draftCodec = "auto";
        drawer.draftChroma = "auto";
        drawer.draftAudioChannels = 0;
        drawer.draftDisplayStrategy = "auto";
        drawer.draftSessionMode = "auto";
        App.applyLiveStreamSettings(drawer.pcId, drawer.appId, {
            resolution: "auto",
            refreshRateHz: 0,
            hdr: "auto",
            maxBitrateKbps: 0,
            pacingMode: "auto",
            codec: "auto",
            chroma: "auto",
            audioChannels: 0,
            displayStrategy: "auto",
            sessionMode: "auto"
        });
    }

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            drawer.savedNoticeText = "";
            drawer.reloadFromStore();
        }
    }
    onPcIdChanged: {
        if (drawer.drawerOpen)
            drawer.reloadFromStore();
    }
    onAppIdChanged: {
        if (drawer.drawerOpen)
            drawer.reloadFromStore();
    }

    Connections {
        target: App
        function onStreamSettingsChanged() {
            if (drawer.drawerOpen)
                drawer.reloadFromStore();
        }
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

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Text {
                        text: qsTr("Stream settings")
                        font.pixelSize: Tokens.textHeading
                        font.weight: Font.DemiBold
                        color: Theme.playPillText
                    }

                    Text {
                        text: App.autoDisplaySummary.length > 0
                              ? App.autoDisplaySummary
                              : qsTr("This session")
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textCaption
                        color: Theme.playPillMuted
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }

                ChoiceChip {
                    objectName: "quickSettingsResetAuto"
                    text: qsTr("Reset to Auto")
                    onClicked: drawer.resetAllToAuto()
                }

                ChoiceChip {
                    text: qsTr("Done")
                    onClicked: drawer.closeRequested()
                }
            }

            // 1. Resolution
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Resolution")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftResolution === "auto"
                        onClicked: { drawer.draftResolution = "auto"; drawer.commitKnob("resolution", "auto"); }
                    }
                    ChoiceChip {
                        text: qsTr("720p")
                        selected: drawer.draftResolution === "720p"
                        onClicked: { drawer.draftResolution = "720p"; drawer.commitKnob("resolution", "720p"); }
                    }
                    ChoiceChip {
                        text: qsTr("1080p")
                        selected: drawer.draftResolution === "1080p"
                        onClicked: { drawer.draftResolution = "1080p"; drawer.commitKnob("resolution", "1080p"); }
                    }
                    ChoiceChip {
                        text: qsTr("1440p")
                        selected: drawer.draftResolution === "1440p"
                        onClicked: { drawer.draftResolution = "1440p"; drawer.commitKnob("resolution", "1440p"); }
                    }
                    ChoiceChip {
                        text: qsTr("4K")
                        selected: drawer.draftResolution === "4k"
                        onClicked: { drawer.draftResolution = "4k"; drawer.commitKnob("resolution", "4k"); }
                    }
                    ChoiceChip {
                        text: qsTr("Native display")
                        selected: drawer.draftResolution === "native"
                        onClicked: { drawer.draftResolution = "native"; drawer.commitKnob("resolution", "native"); }
                    }
                }
            }

            // 2. Frame rate (30 to 240 Hz)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Frame rate")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftRefreshRateHz === 0
                        onClicked: { drawer.draftRefreshRateHz = 0; drawer.commitKnob("refreshRateHz", 0); }
                    }
                    ChoiceChip {
                        text: qsTr("30 Hz")
                        selected: drawer.draftRefreshRateHz === 30
                        onClicked: { drawer.draftRefreshRateHz = 30; drawer.commitKnob("refreshRateHz", 30); }
                    }
                    ChoiceChip {
                        text: qsTr("60 Hz")
                        selected: drawer.draftRefreshRateHz === 60
                        onClicked: { drawer.draftRefreshRateHz = 60; drawer.commitKnob("refreshRateHz", 60); }
                    }
                    ChoiceChip {
                        text: qsTr("90 Hz")
                        selected: drawer.draftRefreshRateHz === 90
                        onClicked: { drawer.draftRefreshRateHz = 90; drawer.commitKnob("refreshRateHz", 90); }
                    }
                    ChoiceChip {
                        text: qsTr("120 Hz")
                        selected: drawer.draftRefreshRateHz === 120
                        onClicked: { drawer.draftRefreshRateHz = 120; drawer.commitKnob("refreshRateHz", 120); }
                    }
                    ChoiceChip {
                        objectName: "quickSettingsFps144"
                        text: qsTr("144 Hz")
                        selected: drawer.draftRefreshRateHz === 144
                        onClicked: { drawer.draftRefreshRateHz = 144; drawer.commitKnob("refreshRateHz", 144); }
                    }
                    ChoiceChip {
                        text: qsTr("165 Hz")
                        selected: drawer.draftRefreshRateHz === 165
                        onClicked: { drawer.draftRefreshRateHz = 165; drawer.commitKnob("refreshRateHz", 165); }
                    }
                    ChoiceChip {
                        objectName: "quickSettingsFps240"
                        text: qsTr("240 Hz")
                        selected: drawer.draftRefreshRateHz === 240
                        onClicked: { drawer.draftRefreshRateHz = 240; drawer.commitKnob("refreshRateHz", 240); }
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
                        onClicked: { drawer.draftHdr = "auto"; drawer.commitKnob("hdr", "auto"); }
                    }
                    ChoiceChip {
                        text: qsTr("On")
                        selected: drawer.draftHdr === "on"
                        onClicked: { drawer.draftHdr = "on"; drawer.commitKnob("hdr", "on"); }
                    }
                    ChoiceChip {
                        text: qsTr("Off")
                        selected: drawer.draftHdr === "off"
                        onClicked: { drawer.draftHdr = "off"; drawer.commitKnob("hdr", "off"); }
                    }
                }
            }

            // 4. Bitrate limit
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
                        onClicked: { drawer.draftMaxBitrateKbps = 0; drawer.commitKnob("maxBitrateKbps", 0); }
                    }
                    ChoiceChip {
                        text: qsTr("20 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 20000
                        onClicked: { drawer.draftMaxBitrateKbps = 20000; drawer.commitKnob("maxBitrateKbps", 20000); }
                    }
                    ChoiceChip {
                        text: qsTr("50 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 50000
                        onClicked: { drawer.draftMaxBitrateKbps = 50000; drawer.commitKnob("maxBitrateKbps", 50000); }
                    }
                    ChoiceChip {
                        text: qsTr("100 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 100000
                        onClicked: { drawer.draftMaxBitrateKbps = 100000; drawer.commitKnob("maxBitrateKbps", 100000); }
                    }
                    ChoiceChip {
                        text: qsTr("150 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 150000
                        onClicked: { drawer.draftMaxBitrateKbps = 150000; drawer.commitKnob("maxBitrateKbps", 150000); }
                    }
                    ChoiceChip {
                        text: qsTr("200 Mbps")
                        selected: drawer.draftMaxBitrateKbps === 200000
                        onClicked: { drawer.draftMaxBitrateKbps = 200000; drawer.commitKnob("maxBitrateKbps", 200000); }
                    }
                }
                Text {
                    text: drawer.bitrateExplanationText
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                ChoiceChip {
                    objectName: "quickSettingsBitrateGuideToggle"
                    text: drawer.bitrateGuideExpanded
                          ? qsTr("Hide bitrate guide")
                          : qsTr("What each bitrate means")
                    selected: drawer.bitrateGuideExpanded
                    onClicked: drawer.bitrateGuideExpanded = !drawer.bitrateGuideExpanded
                }
                Rectangle {
                    visible: drawer.bitrateGuideExpanded
                    Layout.fillWidth: true
                    implicitHeight: guideCol.implicitHeight + Tokens.s6
                    radius: Tokens.radiusChip
                    color: Theme.playPillHover
                    border.width: 1
                    border.color: Theme.playPillBorder

                    ColumnLayout {
                        id: guideCol
                        anchors.fill: parent
                        anchors.margins: Tokens.s3
                        spacing: Tokens.s1

                        Text {
                            text: qsTr("Auto: Adapts live from 2 to 150 Mbps based on resolution, frame rate, codec, and network headroom (Moonlight picks a fixed target).")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillText
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Text {
                            text: qsTr("20 Mbps: Busy Wi-Fi cap for 720p to 1080p at 60 Hz.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Text {
                            text: qsTr("50 Mbps: Strong Wi-Fi cap for 1080p at 120 Hz or 1440p at 60 Hz.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Text {
                            text: qsTr("100 Mbps: Fast Wi-Fi or Ethernet cap for 1440p at 120 to 144 Hz or 4K at 60 Hz.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Text {
                            text: qsTr("150 Mbps: Matches Auto's upper ceiling for 4K at 120 Hz or HDR on Gigabit Ethernet.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Text {
                            text: qsTr("200 Mbps: Raises the cap above Auto's 150 Mbps ceiling for 4K at 120 to 240 Hz, HDR, or 4:4:4 over wired LAN.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }
                }
            }

            // 5. Frame pacing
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
                        onClicked: { drawer.draftPacingMode = "auto"; drawer.commitKnob("pacingMode", "auto"); }
                    }
                    ChoiceChip {
                        text: qsTr("Lowest latency")
                        selected: drawer.draftPacingMode === "lowest_latency"
                        onClicked: { drawer.draftPacingMode = "lowest_latency"; drawer.commitKnob("pacingMode", "lowest_latency"); }
                    }
                    ChoiceChip {
                        text: qsTr("Balanced")
                        selected: drawer.draftPacingMode === "balanced"
                        onClicked: { drawer.draftPacingMode = "balanced"; drawer.commitKnob("pacingMode", "balanced"); }
                    }
                    ChoiceChip {
                        text: qsTr("Smooth")
                        selected: drawer.draftPacingMode === "smooth"
                        onClicked: { drawer.draftPacingMode = "smooth"; drawer.commitKnob("pacingMode", "smooth"); }
                    }
                }
            }

            // 6. Video codec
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
                        onClicked: { drawer.draftCodec = "auto"; drawer.commitKnob("codec", "auto"); }
                    }
                    ChoiceChip {
                        visible: drawer.supportsAv1 || drawer.draftCodec === "av1"
                        text: qsTr("AV1")
                        selected: drawer.draftCodec === "av1"
                        onClicked: { drawer.draftCodec = "av1"; drawer.commitKnob("codec", "av1"); }
                    }
                    ChoiceChip {
                        text: qsTr("HEVC")
                        selected: drawer.draftCodec === "hevc"
                        onClicked: { drawer.draftCodec = "hevc"; drawer.commitKnob("codec", "hevc"); }
                    }
                    ChoiceChip {
                        text: qsTr("H.264")
                        selected: drawer.draftCodec === "h264"
                        onClicked: { drawer.draftCodec = "h264"; drawer.commitKnob("codec", "h264"); }
                    }
                    ChoiceChip {
                        visible: !drawer.isMoonlight && (drawer.supportsPyroWave || drawer.draftCodec === "pyrowave")
                        text: qsTr("PyroWave")
                        selected: drawer.draftCodec === "pyrowave"
                        onClicked: { drawer.draftCodec = "pyrowave"; drawer.commitKnob("codec", "pyrowave"); }
                    }
                }
            }

            // 7. Color detail (chroma subsampling)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Color detail")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftChroma === "auto"
                        onClicked: { drawer.draftChroma = "auto"; drawer.commitKnob("chroma", "auto"); }
                    }
                    ChoiceChip {
                        text: qsTr("4:2:0")
                        selected: drawer.draftChroma === "420"
                        onClicked: { drawer.draftChroma = "420"; drawer.commitKnob("chroma", "420"); }
                    }
                    ChoiceChip {
                        visible: drawer.supportsChroma444 || drawer.draftChroma === "444"
                        text: qsTr("4:4:4")
                        selected: drawer.draftChroma === "444"
                        onClicked: { drawer.draftChroma = "444"; drawer.commitKnob("chroma", "444"); }
                    }
                }
            }

            // 8. Sound format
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
                        onClicked: { drawer.draftAudioChannels = 0; drawer.commitKnob("audioChannels", 0); }
                    }
                    ChoiceChip {
                        text: qsTr("Stereo")
                        selected: drawer.draftAudioChannels === 2
                        onClicked: { drawer.draftAudioChannels = 2; drawer.commitKnob("audioChannels", 2); }
                    }
                    ChoiceChip {
                        text: qsTr("5.1 surround")
                        selected: drawer.draftAudioChannels === 6
                        onClicked: { drawer.draftAudioChannels = 6; drawer.commitKnob("audioChannels", 6); }
                    }
                    ChoiceChip {
                        text: qsTr("7.1 surround")
                        selected: drawer.draftAudioChannels === 8
                        onClicked: { drawer.draftAudioChannels = 8; drawer.commitKnob("audioChannels", 8); }
                    }
                }
            }

            // 9. Display strategy
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Display strategy")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftDisplayStrategy === "auto"
                        onClicked: { drawer.draftDisplayStrategy = "auto"; drawer.commitKnob("displayStrategy", "auto"); }
                    }
                    ChoiceChip {
                        objectName: "quickSettingsDisplayVirtual"
                        text: qsTr("Virtual display")
                        selected: drawer.draftDisplayStrategy === "virtual"
                        onClicked: { drawer.draftDisplayStrategy = "virtual"; drawer.commitKnob("displayStrategy", "virtual"); }
                    }
                    ChoiceChip {
                        text: qsTr("Physical display")
                        selected: drawer.draftDisplayStrategy === "physical"
                        onClicked: { drawer.draftDisplayStrategy = "physical"; drawer.commitKnob("displayStrategy", "physical"); }
                    }
                }
            }

            // 10. Input mode
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Input mode")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        selected: drawer.draftSessionMode === "auto"
                        onClicked: { drawer.draftSessionMode = "auto"; drawer.commitKnob("sessionMode", "auto"); }
                    }
                    ChoiceChip {
                        text: qsTr("Game")
                        selected: drawer.draftSessionMode === "game"
                        onClicked: { drawer.draftSessionMode = "game"; drawer.commitKnob("sessionMode", "game"); }
                    }
                    ChoiceChip {
                        text: qsTr("Desktop")
                        selected: drawer.draftSessionMode === "desktop"
                        onClicked: { drawer.draftSessionMode = "desktop"; drawer.commitKnob("sessionMode", "desktop"); }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.playPillBorder
            }

            // Scope footer: live session by default, explicit promotion to Game or PC.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Text {
                    text: drawer.savedNoticeText.length > 0
                          ? drawer.savedNoticeText
                          : qsTr("Changes apply to this session immediately.")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    ChoiceChip {
                        objectName: "quickSettingsSaveGame"
                        visible: drawer.appId.length > 0
                        text: qsTr("Save for this game")
                        onClicked: {
                            App.promoteLiveSettingsToGame(drawer.pcId, drawer.appId);
                            drawer.savedNoticeText = qsTr("Saved for this game.");
                        }
                    }

                    ChoiceChip {
                        objectName: "quickSettingsSavePc"
                        visible: drawer.pcId.length > 0
                        text: qsTr("Save for this PC")
                        onClicked: {
                            App.promoteLiveSettingsToPc(drawer.pcId);
                            drawer.savedNoticeText = qsTr("Saved for this PC.");
                        }
                    }
                }
            }
        }
    }
}
