// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayAudioStreamDrawer — Live mid-stream Satellite Audio stream drawer
// matching PlayQuickSettingsDrawer geometry and contrast tokens while
// surfacing live audio state (Opus format/bitrate, PC capture strategy,
// output buffer, WASAPI engine period, underruns) plus immediate controls for
// stream sound route, local mute, sound format, and PC sound capture strategy.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: drawer

    property string pcId: ""
    property string appId: ""
    property bool drawerOpen: false
    property var stateMap: ({})

    property int draftAudioChannels: 0
    property string draftSoundStrategy: "auto"
    property string savedNoticeText: ""

    readonly property bool hostSoundSupported: drawer.stateMap.hostSoundSupported === undefined
                                               ? true : Boolean(drawer.stateMap.hostSoundSupported)
    readonly property bool audioReceiving: Boolean(drawer.stateMap.audioReceiving)
    readonly property bool userLocalSoundMuted: Boolean(drawer.stateMap.userLocalSoundMuted)
    readonly property bool soundPlaying: Boolean(drawer.stateMap.soundPlaying)
    readonly property int soundChannels: Number(drawer.stateMap.soundChannels || 0)
    readonly property int soundBitrateKbps: Number(drawer.stateMap.soundBitrateKbps || 128)
    readonly property string soundStrategyActive: String(drawer.stateMap.soundStrategyActive || "")
    readonly property bool soundStrategyLockedByHost: Boolean(drawer.stateMap.soundStrategyLockedByHost)
    readonly property real hostSoundPeriodMs: Number(drawer.stateMap.hostSoundPeriodMs || 0)
    readonly property int soundWaitingFrames: Number(drawer.stateMap.soundWaitingFrames || 0)
    readonly property int soundWantedFrames: Number(drawer.stateMap.soundWantedFrames || 0)
    readonly property int soundEnginePeriodFrames: Number(drawer.stateMap.soundEnginePeriodFrames || 0)
    readonly property bool soundUsedAudioClient3: Boolean(drawer.stateMap.soundUsedAudioClient3)
    readonly property int soundUnderruns: Number(drawer.stateMap.soundUnderruns || 0)
    readonly property string audioPlace: String(drawer.stateMap.audioPlace || "")
    readonly property string audioCastName: String(drawer.stateMap.audioCastName || "")
    readonly property string audioRoute: String(drawer.stateMap.audioRoute || "picture")
    readonly property bool showLocalHealth: drawer.audioReceiving && !drawer.userLocalSoundMuted

    readonly property string statusText: {
        if (!drawer.hostSoundSupported)
            return qsTr("Not supported on this PC");
        if (drawer.audioReceiving && drawer.userLocalSoundMuted)
            return qsTr("Muted on this device");
        if (drawer.audioReceiving && drawer.soundPlaying)
            return qsTr("Playing here");
        if (drawer.audioReceiving)
            return qsTr("Connected, waiting for audio");
        if (drawer.audioPlace === "cast" && drawer.audioCastName.length > 0)
            return qsTr("Playing on %1").arg(drawer.audioCastName);
        if (drawer.audioPlace === "other")
            return qsTr("Playing on another device");
        return qsTr("Sound off");
    }

    readonly property color statusColor: {
        if (!drawer.hostSoundSupported)
            return Theme.playPillWarning;
        if (drawer.audioReceiving && drawer.userLocalSoundMuted)
            return Theme.playPillMuted;
        if (drawer.audioReceiving && drawer.soundPlaying)
            return Theme.success;
        if (drawer.audioReceiving)
            return Theme.playPillPrimary;
        return Theme.playPillMuted;
    }

    readonly property string formatText: {
        if (!drawer.audioReceiving && drawer.soundChannels <= 0)
            return qsTr("Inactive");
        const ch = drawer.soundChannels > 0 ? drawer.soundChannels : 2;
        const layout = ch >= 8 ? "7.1" : (ch >= 6 ? "5.1" : (ch === 1 ? "1.0" : "2.0"));
        return qsTr("Opus · 48 kHz · 5 ms · %1 · %2 kbps").arg(layout).arg(drawer.soundBitrateKbps);
    }

    readonly property string captureText: {
        let base = qsTr("Inactive");
        if (drawer.soundStrategyActive === "virtual_sink")
            base = qsTr("Virtual device (PC speakers quiet)");
        else if (drawer.soundStrategyActive === "loopback_shared")
            base = qsTr("Shared with PC speakers");
        if (drawer.hostSoundPeriodMs > 0 && drawer.soundStrategyActive.length > 0) {
            const rounded = Math.round(drawer.hostSoundPeriodMs * 10) / 10;
            return qsTr("%1 · %2 ms").arg(base).arg(rounded);
        }
        return base;
    }

    readonly property string bufferText: {
        if (!drawer.showLocalHealth || drawer.soundWantedFrames <= 0)
            return "";
        const waitingMs = Math.max(0, Math.round(drawer.soundWaitingFrames / 48));
        const targetMs = Math.max(0, Math.round(drawer.soundWantedFrames / 48));
        return qsTr("%1 ms (target %2 ms)").arg(waitingMs).arg(targetMs);
    }

    readonly property string periodText: {
        if (!drawer.showLocalHealth || drawer.soundEnginePeriodFrames <= 0)
            return "";
        const ms = (drawer.soundEnginePeriodFrames / 48.0).toFixed(1);
        const mode = drawer.soundUsedAudioClient3
            ? qsTr("WASAPI low latency")
            : qsTr("WASAPI shared");
        return qsTr("%1 ms (%2)").arg(ms).arg(mode);
    }

    readonly property string captureHelpText: {
        if (drawer.draftSoundStrategy === "virtual_sink")
            return qsTr("Routes PC sound through a virtual audio device so your PC speakers stay quiet while streaming.");
        if (drawer.draftSoundStrategy === "loopback_shared")
            return qsTr("Captures your PC speakers so sound plays on both the PC and this device.");
        return qsTr("Uses Satellite settings on this PC. Prefers a virtual audio device so PC speakers stay quiet.");
    }

    signal closeRequested()

    function reloadFromStore() {
        if (drawer.pcId.length === 0)
            return;
        const m = App.liveStreamSettings(drawer.pcId, drawer.appId);
        drawer.draftAudioChannels = Number(m.audioChannels || 0);
        drawer.draftSoundStrategy = String(m.soundStrategy || "auto");
    }

    function commitKnob(key, value) {
        if (drawer.pcId.length === 0)
            return;
        drawer.savedNoticeText = "";
        const delta = {};
        delta[key] = value;
        App.applyLiveStreamSettings(drawer.pcId, drawer.appId, delta);
    }

    function resetAudioToAuto() {
        if (drawer.pcId.length === 0)
            return;
        drawer.savedNoticeText = "";
        drawer.draftAudioChannels = 0;
        drawer.draftSoundStrategy = "auto";
        App.applyLiveStreamSettings(drawer.pcId, drawer.appId, {
            audioChannels: 0,
            soundStrategy: "auto"
        });
    }

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            drawer.savedNoticeText = "";
            drawer.reloadFromStore();
            audioDrawerDoneBtn.forceActiveFocus(Qt.PopupFocusReason);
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
                color: !chip.enabled ? "transparent"
                     : chip.selected ? Theme.playPillActiveFill
                     : chip.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: !chip.enabled ? Theme.playPillBorder
                            : chip.selected ? Theme.playPillPrimary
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
            font.weight: chip.selected ? Font.DemiBold : Font.Normal
            color: !chip.enabled ? Theme.disabledFg
                 : chip.selected ? Theme.playPillPrimary
                 : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component FactRow: RowLayout {
        id: factRow
        property string labelText: ""
        property string valueText: ""
        property color valueColor: Theme.playPillText
        Layout.fillWidth: true
        spacing: Tokens.s3

        Text {
            text: factRow.labelText
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillMuted
        }
        Text {
            text: factRow.valueText
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textMonoDetail
            color: factRow.valueColor
            horizontalAlignment: Text.AlignRight
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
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
                    text: qsTr("Audio stream")
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.playPillText
                    Layout.fillWidth: true
                }

                ChoiceChip {
                    objectName: "audioStreamResetAuto"
                    text: qsTr("Reset to Auto")
                    onClicked: drawer.resetAudioToAuto()
                }

                ChoiceChip {
                    id: audioDrawerDoneBtn
                    text: qsTr("Done")
                    onClicked: drawer.closeRequested()
                }
            }

            // Live audio state card
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: stateCol.implicitHeight + Tokens.s8
                radius: Tokens.radiusChip
                color: Theme.playPillHover
                border.width: 1
                border.color: Theme.playPillBorder

                ColumnLayout {
                    id: stateCol
                    anchors.fill: parent
                    anchors.margins: Tokens.s4
                    spacing: Tokens.s2

                    Text {
                        text: qsTr("Live audio")
                        font.pixelSize: Tokens.textCaption
                        font.weight: Font.DemiBold
                        color: Theme.playPillMuted
                    }

                    FactRow {
                        labelText: qsTr("Status")
                        valueText: drawer.statusText
                        valueColor: drawer.statusColor
                    }

                    FactRow {
                        labelText: qsTr("Format")
                        valueText: drawer.formatText
                    }

                    FactRow {
                        labelText: qsTr("PC capture")
                        valueText: drawer.captureText
                    }

                    FactRow {
                        visible: drawer.bufferText.length > 0
                        labelText: qsTr("Output buffer")
                        valueText: drawer.bufferText
                    }

                    FactRow {
                        visible: drawer.periodText.length > 0
                        labelText: qsTr("Hardware period")
                        valueText: drawer.periodText
                    }

                    FactRow {
                        visible: drawer.showLocalHealth && drawer.soundPlaying
                        labelText: qsTr("Underruns")
                        valueText: String(drawer.soundUnderruns)
                        valueColor: drawer.soundUnderruns > 0
                                    ? Theme.playPillWarning : Theme.playPillText
                    }
                }
            }

            // 1. Stream sound route
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Stream sound")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        objectName: "audioStreamRouteWithScreen"
                        text: qsTr("With the screen")
                        enabled: drawer.hostSoundSupported
                        selected: drawer.audioRoute !== "none"
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.setScreenSoundWithScreen(drawer.pcId);
                        }
                    }
                    ChoiceChip {
                        objectName: "audioStreamRouteOff"
                        text: qsTr("Off")
                        enabled: drawer.hostSoundSupported
                        selected: drawer.audioRoute === "none"
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.setScreenSoundOff(drawer.pcId);
                        }
                    }
                }
                Text {
                    text: qsTr("With the screen plays PC sound here while watching. Off stops sending sound from the PC.")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // 2. Local device mute
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("This device")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        objectName: "audioStreamLocalActive"
                        text: qsTr("Active")
                        enabled: drawer.audioReceiving
                        selected: !drawer.userLocalSoundMuted
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.setScreenSoundLocalMuted(drawer.pcId, false);
                        }
                    }
                    ChoiceChip {
                        objectName: "audioStreamLocalMuted"
                        text: qsTr("Muted locally")
                        enabled: drawer.audioReceiving
                        selected: drawer.userLocalSoundMuted
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.setScreenSoundLocalMuted(drawer.pcId, true);
                        }
                    }
                }
                Text {
                    text: qsTr("Silences sound on this device without changing PC speakers or stopping the audio stream.")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // 3. Sound format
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
                        enabled: drawer.hostSoundSupported
                        selected: drawer.draftAudioChannels === 0
                        onClicked: { drawer.draftAudioChannels = 0; drawer.commitKnob("audioChannels", 0); }
                    }
                    ChoiceChip {
                        text: qsTr("Stereo")
                        enabled: drawer.hostSoundSupported
                        selected: drawer.draftAudioChannels === 2
                        onClicked: { drawer.draftAudioChannels = 2; drawer.commitKnob("audioChannels", 2); }
                    }
                    ChoiceChip {
                        text: qsTr("5.1 surround")
                        enabled: drawer.hostSoundSupported
                        selected: drawer.draftAudioChannels === 6
                        onClicked: { drawer.draftAudioChannels = 6; drawer.commitKnob("audioChannels", 6); }
                    }
                    ChoiceChip {
                        text: qsTr("7.1 surround")
                        enabled: drawer.hostSoundSupported
                        selected: drawer.draftAudioChannels === 8
                        onClicked: { drawer.draftAudioChannels = 8; drawer.commitKnob("audioChannels", 8); }
                    }
                }
                Text {
                    text: qsTr("Stereo uses 128 kbps, 5.1 uses 256 kbps, and 7.1 uses 320 kbps Opus. Changing channel layout briefly reconnects.")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // 4. PC sound capture strategy
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("PC sound capture")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Text {
                    visible: drawer.soundStrategyLockedByHost
                    text: qsTr("Set by Satellite on this PC.")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillWarning
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    ChoiceChip {
                        text: qsTr("Auto")
                        enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                        selected: drawer.draftSoundStrategy === "auto"
                        onClicked: { drawer.draftSoundStrategy = "auto"; drawer.commitKnob("soundStrategy", "auto"); }
                    }
                    ChoiceChip {
                        text: qsTr("Virtual")
                        enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                        selected: drawer.draftSoundStrategy === "virtual_sink"
                        onClicked: { drawer.draftSoundStrategy = "virtual_sink"; drawer.commitKnob("soundStrategy", "virtual_sink"); }
                    }
                    ChoiceChip {
                        text: qsTr("Shared")
                        enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                        selected: drawer.draftSoundStrategy === "loopback_shared"
                        onClicked: { drawer.draftSoundStrategy = "loopback_shared"; drawer.commitKnob("soundStrategy", "loopback_shared"); }
                    }
                }
                Text {
                    text: drawer.captureHelpText
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.playPillBorder
            }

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
                        visible: drawer.appId.length > 0
                        text: qsTr("Save audio for this game")
                        onClicked: {
                            App.promoteLiveAudioSettingsToGame(drawer.pcId, drawer.appId);
                            drawer.savedNoticeText = qsTr("Saved audio settings for this game.");
                        }
                    }

                    ChoiceChip {
                        visible: drawer.pcId.length > 0
                        text: qsTr("Save audio for this PC")
                        onClicked: {
                            App.promoteLiveAudioSettingsToPc(drawer.pcId);
                            drawer.savedNoticeText = qsTr("Saved audio settings for this PC.");
                        }
                    }
                }
            }
        }
    }
}
