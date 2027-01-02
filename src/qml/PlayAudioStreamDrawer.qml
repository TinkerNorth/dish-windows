// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayAudioStreamDrawer — Live mid-stream Audio stream drawer unified across
// BOTH Satellite and Moonlight (D-110, AUD-8..12). Uses strictly dark-cinema
// playPill* tokens, displays live WASAPI output device + channel layout +
// capturedChannels mismatch banner + "Bring sound here" reclaim CTA, exposes
// the 4 canonical Satellite routes + collapsed Advanced PC capture, and keeps
// Audio Save/Reset completely isolated from Video settings.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.PlaySideDrawer {
    id: drawer

    property string pcId: ""
    property string appId: ""
    property var stateMap: ({})

    property int draftAudioChannels: 0
    property string draftSoundStrategy: "auto"
    property bool hasLiveAudioOverrides: false
    property bool advancedCaptureExpanded: false
    property string savedNoticeText: ""

    readonly property bool isSatellite: drawer.stateMap.isSatellite === undefined
                                        ? true : Boolean(drawer.stateMap.isSatellite)
    readonly property bool isMoonlight: !drawer.isSatellite
    readonly property bool hostSoundSupported: drawer.stateMap.hostSoundSupported === undefined
                                               ? true : Boolean(drawer.stateMap.hostSoundSupported)
    readonly property bool audioReceiving: Boolean(drawer.stateMap.audioReceiving)
    readonly property bool userLocalSoundMuted: Boolean(drawer.stateMap.userLocalSoundMuted)
    readonly property bool soundPlaying: Boolean(drawer.stateMap.soundPlaying)
    readonly property int soundChannels: Number(drawer.stateMap.soundChannels || 0)
    readonly property int soundCapturedChannels: Number(drawer.stateMap.soundCapturedChannels || 0)
    readonly property int soundBitrateKbps: Number(drawer.stateMap.soundBitrateKbps || 128)
    readonly property string soundStrategyActive: String(drawer.stateMap.soundStrategyActive || "")
    readonly property bool soundStrategyLockedByHost: Boolean(drawer.stateMap.soundStrategyLockedByHost)
    readonly property bool soundRecovering: Boolean(drawer.stateMap.soundRecovering)
    readonly property string outputDeviceName: String(drawer.stateMap.soundOutputDeviceName || "")
    readonly property int outputDeviceChannels: Number(drawer.stateMap.soundOutputDeviceChannels || 2)
    readonly property real hostSoundPeriodMs: Number(drawer.stateMap.hostSoundPeriodMs || 0)
    readonly property int soundWaitingFrames: Number(drawer.stateMap.soundWaitingFrames || 0)
    readonly property int soundWantedFrames: Number(drawer.stateMap.soundWantedFrames || 0)
    readonly property int soundEnginePeriodFrames: Number(drawer.stateMap.soundEnginePeriodFrames || 0)
    readonly property bool soundUsedAudioClient3: Boolean(drawer.stateMap.soundUsedAudioClient3)
    readonly property int soundUnderruns: Number(drawer.stateMap.soundUnderruns || 0)
    readonly property string audioPlace: String(drawer.stateMap.audioPlace || "")
    readonly property string audioCastName: String(drawer.stateMap.audioCastName || "")
    readonly property string audioRoute: String(drawer.stateMap.audioRoute || "picture")
    readonly property string v8AudioRoute: String(drawer.stateMap.v8AudioRoute || "")
    readonly property string v8AudioSource: String(drawer.stateMap.v8AudioSource || "system_default")
    readonly property bool showLocalHealth: drawer.audioReceiving && !drawer.userLocalSoundMuted
    readonly property bool showBringSoundHere: drawer.isSatellite && drawer.hostSoundSupported
                                               && (drawer.audioPlace === "other" || drawer.audioPlace === "cast")
    readonly property bool showCaptureMismatch: drawer.isSatellite && drawer.soundCapturedChannels > 0
                                                && drawer.soundChannels > drawer.soundCapturedChannels

    function channelLayoutLabel(ch) {
        if (ch >= 8) return "7.1";
        if (ch >= 6) return "5.1";
        if (ch === 1) return "1.0";
        return "2.0";
    }

    readonly property string activeRouteToken: {
        if (drawer.v8AudioRoute.length > 0)
            return drawer.v8AudioRoute;
        if (drawer.audioRoute === "none")
            return "off";
        if (drawer.soundStrategyActive === "loopback_shared")
            return "both";
        return "with_stream";
    }

    readonly property string outputDeviceText: {
        const layout = drawer.channelLayoutLabel(drawer.outputDeviceChannels);
        if (drawer.outputDeviceName.length > 0)
            return qsTr("%1 (%2)").arg(drawer.outputDeviceName).arg(layout);
        return qsTr("Default output (%1)").arg(layout);
    }

    readonly property string autoFormatSummary: {
        const layout = drawer.channelLayoutLabel(drawer.outputDeviceChannels);
        if (drawer.outputDeviceName.length > 0)
            return qsTr("Auto · %1 on %2").arg(layout).arg(drawer.outputDeviceName);
        return qsTr("Auto · %1 on this device").arg(layout);
    }

    readonly property string statusText: {
        if (!drawer.hostSoundSupported)
            return qsTr("Not supported on this PC");
        if (drawer.soundRecovering)
            return qsTr("Reconnecting audio…");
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
        if (!drawer.hostSoundSupported || drawer.soundRecovering)
            return Theme.playPillWarning;
        if (drawer.audioReceiving && drawer.userLocalSoundMuted)
            return Theme.playPillMuted;
        if (drawer.audioReceiving && drawer.soundPlaying)
            return Theme.playPillSuccess;
        if (drawer.audioReceiving)
            return Theme.playPillPrimary;
        return Theme.playPillMuted;
    }

    readonly property string formatText: {
        if (!drawer.audioReceiving && drawer.soundChannels <= 0)
            return qsTr("Inactive");
        const ch = drawer.soundChannels > 0 ? drawer.soundChannels : 2;
        return qsTr("Opus · 48 kHz · 5 ms · %1 · %2 kbps")
            .arg(drawer.channelLayoutLabel(ch))
            .arg(drawer.soundBitrateKbps);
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

    initialFocusItem: audioDrawerDoneBtn

    function reloadFromStore() {
        if (drawer.pcId.length === 0)
            return;
        const m = App.streamSettings.liveStreamSettings(drawer.pcId, drawer.appId);
        drawer.draftAudioChannels = Number(m.audioChannels || 0);
        drawer.draftSoundStrategy = String(m.soundStrategy || "auto");
        drawer.hasLiveAudioOverrides = Boolean(m.hasLiveAudioOverrides);
    }

    function commitKnob(key, value) {
        if (drawer.pcId.length === 0)
            return;
        drawer.savedNoticeText = "";
        const delta = {};
        delta[key] = value;
        App.streamSettings.applyLiveStreamSettings(drawer.pcId, drawer.appId, delta);
    }

    function resetAudioToDefault() {
        if (drawer.pcId.length === 0)
            return;
        drawer.savedNoticeText = "";
        App.streamSettings.resetLiveAudioSettings(drawer.pcId, drawer.appId);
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
        target: App.streamSettings
        function onStreamSettingsChanged() {
            if (drawer.drawerOpen)
                drawer.reloadFromStore();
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

                Kit.DarkCinemaButton {
                    objectName: "audioStreamResetAuto"
                    text: qsTr("Reset audio to default")
                    enabled: drawer.hasLiveAudioOverrides
                    onClicked: drawer.resetAudioToDefault()
                }

                Kit.DarkCinemaButton {
                    id: audioDrawerDoneBtn
                    text: qsTr("Done")
                    onClicked: drawer.closeRequested("done")
                }
            }

            // Live audio health & output endpoint card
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
                        labelText: qsTr("Output device")
                        valueText: drawer.outputDeviceText
                    }

                    FactRow {
                        labelText: qsTr("Format")
                        valueText: drawer.formatText
                    }

                    FactRow {
                        visible: drawer.isSatellite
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

            // OS-neutral capturedChannels mismatch banner (AUD-10)
            Rectangle {
                objectName: "audioStreamCaptureMismatchBanner"
                visible: drawer.showCaptureMismatch
                Layout.fillWidth: true
                implicitHeight: mismatchCol.implicitHeight + Tokens.s6
                radius: Tokens.radiusChip
                color: Theme.playPillHover
                border.width: 1
                border.color: Theme.playPillWarning

                ColumnLayout {
                    id: mismatchCol
                    anchors.fill: parent
                    anchors.margins: Tokens.s3
                    spacing: Tokens.s2

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("PC is capturing %1 from its current speakers. Switch to Virtual sound for %2.")
                                  .arg(drawer.channelLayoutLabel(drawer.soundCapturedChannels))
                                  .arg(drawer.channelLayoutLabel(drawer.soundChannels))
                        font.pixelSize: Tokens.textCaption
                        color: Theme.playPillText
                        wrapMode: Text.WordWrap
                    }

                    Kit.DarkCinemaButton {
                        visible: !drawer.soundStrategyLockedByHost
                        text: qsTr("Use Virtual sound")
                        active: true
                        onClicked: {
                            drawer.draftSoundStrategy = "virtual_sink";
                            drawer.commitKnob("soundStrategy", "virtual_sink");
                        }
                    }
                }
            }

            // Reclaim audio when another device holds it
            Kit.DarkCinemaButton {
                objectName: "audioStreamBringHereButton"
                visible: drawer.showBringSoundHere
                text: qsTr("Bring sound here")
                active: true
                onClicked: {
                    if (drawer.pcId.length > 0)
                        App.play.setScreenSoundWithScreen(drawer.pcId);
                }
            }

            // Moonlight routing disclosure note
            Text {
                visible: !drawer.isSatellite
                Layout.fillWidth: true
                text: qsTr("PC sound routing is set on your Moonlight PC.")
                font.pixelSize: Tokens.textCaption
                color: Theme.playPillMuted
                wrapMode: Text.WordWrap
            }

            // 1. Stream sound route (4 canonical routes on Satellite)
            ColumnLayout {
                visible: drawer.isSatellite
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
                    Kit.DarkCinemaButton {
                        objectName: "audioStreamRouteWithScreen"
                        radioRole: true
                        text: qsTr("This device only")
                        enabled: drawer.hostSoundSupported
                        active: drawer.activeRouteToken === "with_stream"
                                || drawer.activeRouteToken === "device_only"
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.play.setScreenAudioRouteV8(drawer.pcId, "with_stream");
                        }
                    }
                    Kit.DarkCinemaButton {
                        objectName: "audioStreamRouteBoth"
                        radioRole: true
                        text: qsTr("Here + PC speakers")
                        enabled: drawer.hostSoundSupported
                        active: drawer.activeRouteToken === "both"
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.play.setScreenAudioRouteV8(drawer.pcId, "both");
                        }
                    }
                    Kit.DarkCinemaButton {
                        objectName: "audioStreamRoutePcOnly"
                        radioRole: true
                        text: qsTr("PC speakers only")
                        enabled: drawer.hostSoundSupported
                        active: drawer.activeRouteToken === "pc_only"
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.play.setScreenAudioRouteV8(drawer.pcId, "pc_only");
                        }
                    }
                    Kit.DarkCinemaButton {
                        objectName: "audioStreamRouteOff"
                        radioRole: true
                        text: qsTr("Off")
                        enabled: drawer.hostSoundSupported
                        active: drawer.activeRouteToken === "off"
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.play.setScreenAudioRouteV8(drawer.pcId, "off");
                        }
                    }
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
                    Kit.DarkCinemaButton {
                        objectName: "audioStreamLocalActive"
                        radioRole: true
                        text: qsTr("Active")
                        enabled: drawer.audioReceiving || !drawer.isSatellite
                        active: !drawer.userLocalSoundMuted
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.play.setScreenSoundLocalMuted(drawer.pcId, false);
                        }
                    }
                    Kit.DarkCinemaButton {
                        objectName: "audioStreamLocalMuted"
                        radioRole: true
                        text: qsTr("Muted locally")
                        enabled: drawer.audioReceiving || !drawer.isSatellite
                        active: drawer.userLocalSoundMuted
                        onClicked: {
                            if (drawer.pcId.length > 0)
                                App.play.setScreenSoundLocalMuted(drawer.pcId, true);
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

            // 3. Sound format (live seamless switch on Satellite!)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Text {
                    text: qsTr("Sound format")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.playPillMuted
                }
                Text {
                    text: drawer.autoFormatSummary
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textMonoDetail
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2
                    Kit.DarkCinemaButton {
                        radioRole: true
                        text: qsTr("Auto")
                        enabled: drawer.hostSoundSupported
                        active: drawer.draftAudioChannels === 0
                        onClicked: { drawer.draftAudioChannels = 0; drawer.commitKnob("audioChannels", 0); }
                    }
                    Kit.DarkCinemaButton {
                        radioRole: true
                        text: qsTr("Stereo")
                        enabled: drawer.hostSoundSupported
                        active: drawer.draftAudioChannels === 2
                        onClicked: { drawer.draftAudioChannels = 2; drawer.commitKnob("audioChannels", 2); }
                    }
                    Kit.DarkCinemaButton {
                        radioRole: true
                        text: qsTr("5.1 surround")
                        enabled: drawer.hostSoundSupported
                        active: drawer.draftAudioChannels === 6
                        onClicked: { drawer.draftAudioChannels = 6; drawer.commitKnob("audioChannels", 6); }
                    }
                    Kit.DarkCinemaButton {
                        radioRole: true
                        text: qsTr("7.1 surround")
                        enabled: drawer.hostSoundSupported
                        active: drawer.draftAudioChannels === 8
                        onClicked: { drawer.draftAudioChannels = 8; drawer.commitKnob("audioChannels", 8); }
                    }
                }
                Text {
                    text: drawer.isSatellite
                        ? qsTr("Stereo uses 128 kbps, 5.1 uses 256 kbps, and 7.1 uses 320 kbps Opus. Switches live without interrupting video.")
                        : qsTr("Stereo uses 128 kbps, 5.1 uses 256 kbps, and 7.1 uses 320 kbps Opus. Changes apply on reconnect.")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // 4. Collapsed Advanced PC capture (Satellite only)
            ColumnLayout {
                visible: drawer.isSatellite
                Layout.fillWidth: true
                spacing: Tokens.s2

                Kit.DarkCinemaButton {
                    objectName: "audioStreamAdvancedToggle"
                    text: drawer.advancedCaptureExpanded
                          ? qsTr("Hide advanced PC capture")
                          : qsTr("Advanced PC capture")
                    onClicked: drawer.advancedCaptureExpanded = !drawer.advancedCaptureExpanded
                }

                ColumnLayout {
                    visible: drawer.advancedCaptureExpanded
                    Layout.fillWidth: true
                    spacing: Tokens.s3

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
                        Kit.DarkCinemaButton {
                            radioRole: true
                            text: qsTr("Auto")
                            enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                            active: drawer.draftSoundStrategy === "auto"
                            onClicked: { drawer.draftSoundStrategy = "auto"; drawer.commitKnob("soundStrategy", "auto"); }
                        }
                        Kit.DarkCinemaButton {
                            radioRole: true
                            text: qsTr("Virtual")
                            enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                            active: drawer.draftSoundStrategy === "virtual_sink"
                            onClicked: { drawer.draftSoundStrategy = "virtual_sink"; drawer.commitKnob("soundStrategy", "virtual_sink"); }
                        }
                        Kit.DarkCinemaButton {
                            radioRole: true
                            text: qsTr("Shared")
                            enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                            active: drawer.draftSoundStrategy === "loopback_shared"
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

                    Text {
                        text: qsTr("Audio source")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.playPillMuted
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        Kit.DarkCinemaButton {
                            objectName: "audioStreamSourceSystem"
                            radioRole: true
                            text: qsTr("System default")
                            enabled: drawer.hostSoundSupported
                            active: drawer.v8AudioSource !== "app_process"
                                    && drawer.v8AudioSource !== "exclude_voice"
                            onClicked: {
                                if (drawer.pcId.length > 0)
                                    App.play.setScreenAudioRouteV8(drawer.pcId, "", "system_default");
                            }
                        }
                        Kit.DarkCinemaButton {
                            objectName: "audioStreamSourceApp"
                            radioRole: true
                            text: qsTr("App only")
                            enabled: drawer.hostSoundSupported
                            active: drawer.v8AudioSource === "app_process"
                            onClicked: {
                                if (drawer.pcId.length > 0)
                                    App.play.setScreenAudioRouteV8(drawer.pcId, "", "app_process");
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.playPillBorder
            }

            // Domain-isolated Audio scope promotion (never touches Video!)
            Flow {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Kit.DarkCinemaButton {
                    objectName: "audioStreamSaveForGame"
                    visible: drawer.appId.length > 0 && drawer.appId !== "desktop"
                    enabled: drawer.hasLiveAudioOverrides
                    active: enabled
                    text: qsTr("Save audio for this game")
                    onClicked: {
                        App.streamSettings.promoteLiveAudioSettingsToGame(drawer.pcId, drawer.appId);
                        drawer.savedNoticeText = qsTr("Audio settings saved for this game.");
                    }
                }

                Kit.DarkCinemaButton {
                    objectName: "audioStreamSaveForPc"
                    enabled: drawer.hasLiveAudioOverrides
                    active: enabled
                    text: qsTr("Save audio for this PC")
                    onClicked: {
                        App.streamSettings.promoteLiveAudioSettingsToPc(drawer.pcId);
                        drawer.savedNoticeText = qsTr("Audio settings saved for this PC.");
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
