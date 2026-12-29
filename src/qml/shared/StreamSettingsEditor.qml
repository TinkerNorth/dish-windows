// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// StreamSettingsEditor — Reusable D-103/D-110 stream settings editor shared by
// Global Settings, Per-PC Detail, Per-Game Library Inspector, and the live
// Play "Video stream" drawer (`domain: "video"`, `darkCinema: true`).
// Enforces explicit Video (9 knobs) vs Audio (2 knobs) sectioning, canonical
// labels, 11-stop bitrate ladder, 40/45/48 Hz presets, and canonical HDR tokens.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: editor

    // "global" | "pc" | "game" | "live"
    property string tier: "global"
    // "all" | "video" | "audio"
    property string domain: "all"
    property bool darkCinema: false
    property bool isMoonlight: false
    property bool compact: false
    property var settingsMap: ({})
    property string autoDisplaySummary: ""
    property bool bitrateGuideExpanded: false

    signal saveRequested(var nextOverrides)
    signal resetRequested()

    readonly property bool showVideo: editor.domain === "all" || editor.domain === "video"
    readonly property bool showAudio: editor.domain === "all" || editor.domain === "audio"

    readonly property color inkPrimary: editor.darkCinema ? Theme.playPillText : Theme.onSurface
    readonly property color inkMuted: editor.darkCinema ? Theme.playPillMuted : Theme.muted
    readonly property color inkStrong: editor.darkCinema ? Theme.playPillText : Theme.mutedStrong
    readonly property color inkAccent: editor.darkCinema ? Theme.playPillPrimary : Theme.primary
    readonly property color dividerColor: editor.darkCinema ? Theme.playPillBorder : Theme.outlineSubtle
    readonly property color guideSurface: editor.darkCinema ? Theme.playPillHover : Theme.surfaceDim

    readonly property int effectiveBitrateKbps: Number((editor.settingsMap && editor.settingsMap.maxBitrateKbps) || 0)
    readonly property int effectiveWidth: Number((editor.settingsMap && editor.settingsMap.effectiveWidth) || 1920)
    readonly property int effectiveHeight: Number((editor.settingsMap && editor.settingsMap.effectiveHeight) || 1080)
    readonly property int effectiveFps: Number((editor.settingsMap && editor.settingsMap.effectiveFps) || 60)
    readonly property int autoBitrateStartMbps: Number((editor.settingsMap && editor.settingsMap.effectiveSatelliteAutoStartMbps) || 15)
    readonly property int autoBitrateCeilingMbps: Number((editor.settingsMap && editor.settingsMap.effectiveSatelliteAutoCeilingMbps) || 150)

    readonly property string bitrateExplanationText: {
        const kbps = editor.effectiveBitrateKbps;
        if (kbps <= 0) {
            if (editor.isMoonlight)
                return qsTr("Auto picks a fixed target bitrate for your resolution, refresh rate, HDR, and codec. Changes apply on reconnect.");
            return qsTr("Adapts smoothly between 2 and 150 Mbps on Satellite based on display mode and Wi-Fi quality. On Moonlight hosts, picks a fixed target for the chosen mode.");
        }
        if (kbps === 5000)
            return qsTr("Very tight links or 720p at 30 fps over distant Wi-Fi or mobile hotspots.");
        if (kbps === 10000)
            return qsTr("Light 720p at 60 fps or low-bandwidth 1080p at 30 fps.");
        if (kbps === 20000)
            return qsTr("Everyday 1080p at 60 fps on crowded 5 GHz Wi-Fi.");
        if (kbps === 35000)
            return qsTr("Sharp 1080p at 60 to 120 fps or balanced 1440p at 60 fps.");
        if (kbps === 50000)
            return qsTr("Crisp 1440p at 120 fps or everyday 4K at 60 fps SDR.");
        if (kbps === 80000)
            return qsTr("High-detail 4K at 60 fps HDR10 on strong 5 or 6 GHz Wi-Fi.");
        if (kbps === 100000)
            return qsTr("Fast-motion 4K at 60 to 120 fps HDR10 on Wi-Fi 6E/7 or Ethernet.");
        if (kbps === 150000)
            return qsTr("Matches Satellite Auto ceiling. Reference 4K at 120 fps on wired gigabit Ethernet.");
        if (kbps === 200000)
            return qsTr("Lifts cap above Auto for 4K high-refresh HDR10 on wired Ethernet.");
        if (kbps === 250000)
            return qsTr("Maximum wired LAN ceiling for 4K or 5K at 120 Hz and 4:4:4 desktop text.");
        return qsTr("Saved custom cap of %1 Mbps. Still adapts down during congestion on Satellite.")
            .arg(Math.round(kbps / 1000));
    }

    readonly property bool isLiveTier: editor.tier === "live"
    readonly property bool isInheritedTier: editor.tier === "pc" || editor.tier === "game"
    readonly property var overridesMap: {
        if (!editor.settingsMap)
            return ({});
        if (editor.isLiveTier)
            return editor.settingsMap.liveOverrides || ({});
        return editor.settingsMap.overrides || ({});
    }
    readonly property var inheritedMap: (editor.settingsMap && editor.settingsMap.inherited)
                                        ? editor.settingsMap.inherited : ({})
    readonly property bool hasOverrides: Boolean(
        editor.settingsMap && (editor.isLiveTier ? editor.settingsMap.hasLiveVideoOverrides
                                                 : editor.settingsMap.hasOverrides))

    readonly property bool supportsAv1: !editor.settingsMap || editor.settingsMap.supportsAv1 === undefined
                                        ? true : Boolean(editor.settingsMap.supportsAv1)
    readonly property bool supportsPyroWave: Boolean(editor.settingsMap && editor.settingsMap.supportsPyroWave)
    readonly property bool supportsChroma444: Boolean(editor.settingsMap && editor.settingsMap.supportsChroma444)

    readonly property var resolutionTokens: ["auto", "720p", "1080p", "1440p", "4k", "native"]
    readonly property var refreshRateValues: [0, 30, 40, 45, 48, 60, 90, 120, 144, 165, 240]
    readonly property var hdrTokens: ["auto", "hdr10", "sdr"]
    readonly property var canonicalBitrateValues: [0, 5000, 10000, 20000, 35000, 50000, 80000, 100000, 150000, 200000, 250000]
    readonly property var bitrateValues: {
        const list = editor.canonicalBitrateValues.slice();
        const cur = editor.isLiveTier
            ? Number((editor.settingsMap && editor.settingsMap.maxBitrateKbps) || 0)
            : (editor.hasOverride("maxBitrateKbps") ? Number(editor.overridesMap.maxBitrateKbps) : 0);
        if (cur > 0 && list.indexOf(cur) === -1)
            list.push(cur);
        return list;
    }
    // Canonical Frame pacing and Color tokens have no stray "auto" option.
    readonly property var pacingTokens: ["lowest_latency", "balanced", "smooth"]
    readonly property var codecTokens: {
        const list = ["auto"];
        if (editor.supportsAv1 || editor.overridesMap.codec === "av1")
            list.push("av1");
        list.push("hevc", "h264");
        if (!editor.isMoonlight && (editor.supportsPyroWave || editor.overridesMap.codec === "pyrowave"))
            list.push("pyrowave");
        return list;
    }
    readonly property var chromaTokens: (editor.supportsChroma444 || editor.overridesMap.chroma === "444")
        ? ["420", "444"]
        : ["420"]
    readonly property var audioChannelValues: [0, 2, 6, 8]
    readonly property var soundStrategyTokens: ["auto", "virtual_sink", "loopback_shared"]
    readonly property var displayStrategyTokens: ["auto", "virtual", "physical"]
    readonly property var sessionModeTokens: ["auto", "game", "desktop"]

    spacing: Tokens.s4

    function hasOverride(key) {
        return editor.overridesMap && editor.overridesMap[key] !== undefined;
    }

    function updateOverride(key, hasVal, val) {
        if (editor.isLiveTier) {
            const delta = {};
            delta[key] = val;
            editor.saveRequested(delta);
            return;
        }
        const next = {};
        const cur = editor.overridesMap || {};
        for (const k in cur) {
            if (cur[k] !== undefined)
                next[k] = cur[k];
        }
        if (!hasVal)
            delete next[key];
        else
            next[key] = val;
        editor.saveRequested(next);
    }

    function resolutionLabel(tok) {
        const t = String(tok || "auto").toLowerCase();
        if (t === "720p") return qsTr("720p");
        if (t === "1080p") return qsTr("1080p");
        if (t === "1440p") return qsTr("1440p");
        if (t === "4k") return qsTr("4K");
        if (t === "native") return qsTr("Native");
        return qsTr("Auto");
    }

    function refreshRateLabel(hz) {
        const n = Number(hz || 0);
        if (n <= 0) return qsTr("Auto");
        return qsTr("%1 Hz").arg(n);
    }

    function hdrLabel(tok) {
        const t = String(tok || "auto").toLowerCase();
        if (t === "hdr10" || t === "on") return qsTr("On (HDR10)");
        if (t === "sdr" || t === "off") return qsTr("Off (SDR)");
        return qsTr("Auto");
    }

    function bitrateLabel(kbps) {
        const n = Number(kbps || 0);
        if (n <= 0) return qsTr("Auto");
        const mbps = Math.round(n / 1000);
        if (editor.canonicalBitrateValues.indexOf(n) === -1)
            return qsTr("%1 Mbps (Saved)").arg(mbps);
        return qsTr("%1 Mbps").arg(mbps);
    }

    function pacingLabel(tok) {
        const t = String(tok || "balanced").toLowerCase();
        if (t === "lowest_latency") return qsTr("Lowest latency");
        if (t === "smooth") return qsTr("Smooth");
        return qsTr("Balanced");
    }

    function codecLabel(tok) {
        const t = String(tok || "auto").toLowerCase();
        if (t === "av1") return qsTr("AV1");
        if (t === "hevc") return qsTr("HEVC");
        if (t === "h264") return qsTr("H.264");
        if (t === "pyrowave") return qsTr("PyroWave");
        return qsTr("Auto");
    }

    function chromaLabel(tok) {
        const t = String(tok || "420").toLowerCase();
        if (t === "444") return qsTr("4:4:4");
        return qsTr("4:2:0");
    }

    function audioChannelsLabel(ch) {
        const n = Number(ch || 0);
        if (n === 2) return qsTr("Stereo");
        if (n === 6) return qsTr("5.1 surround");
        if (n === 8) return qsTr("7.1 surround");
        return qsTr("Auto");
    }

    function soundStrategyLabel(tok) {
        const t = String(tok || "auto").toLowerCase();
        if (t === "virtual_sink") return qsTr("Virtual audio device");
        if (t === "loopback_shared") return qsTr("Shared with PC speakers");
        return qsTr("Auto");
    }

    function displayStrategyLabel(tok) {
        const t = String(tok || "auto").toLowerCase();
        if (t === "virtual") return qsTr("Virtual display");
        if (t === "physical") return qsTr("Physical monitor");
        return qsTr("Auto");
    }

    function sessionModeLabel(tok) {
        const t = String(tok || "auto").toLowerCase();
        if (t === "game") return qsTr("Game");
        if (t === "desktop") return qsTr("Desktop");
        return qsTr("Auto");
    }

    function inheritedDefaultOption(labelText) {
        return qsTr("Default (%1)").arg(labelText);
    }

    function buildStringOptions(tokens, labelFn, inheritedVal) {
        const out = [];
        if (editor.isInheritedTier)
            out.push(editor.inheritedDefaultOption(labelFn(inheritedVal)));
        for (let i = 0; i < tokens.length; ++i)
            out.push(labelFn(tokens[i]));
        return out;
    }

    function currentStringValue(key, labelFn, inheritedVal, fallbackVal) {
        if (editor.isLiveTier) {
            const liveVal = editor.settingsMap && editor.settingsMap[key] !== undefined
                ? editor.settingsMap[key] : fallbackVal;
            return labelFn(liveVal);
        }
        if (editor.isInheritedTier) {
            if (!editor.hasOverride(key))
                return editor.inheritedDefaultOption(labelFn(inheritedVal));
            return labelFn(editor.overridesMap[key]);
        }
        const cur = editor.hasOverride(key) ? editor.overridesMap[key] : fallbackVal;
        return labelFn(cur);
    }

    function pickStringOption(key, optionText, tokens, labelFn, inheritedVal) {
        if (editor.isInheritedTier
                && optionText === editor.inheritedDefaultOption(labelFn(inheritedVal))) {
            editor.updateOverride(key, false, "");
            return;
        }
        for (let i = 0; i < tokens.length; ++i) {
            if (labelFn(tokens[i]) === optionText) {
                const tok = tokens[i];
                if (!editor.isInheritedTier && !editor.isLiveTier && tok === "auto")
                    editor.updateOverride(key, false, "");
                else
                    editor.updateOverride(key, true, tok);
                return;
            }
        }
    }

    function buildIntOptions(values, labelFn, inheritedVal) {
        const out = [];
        if (editor.isInheritedTier)
            out.push(editor.inheritedDefaultOption(labelFn(inheritedVal)));
        for (let i = 0; i < values.length; ++i)
            out.push(labelFn(values[i]));
        return out;
    }

    function currentIntValue(key, labelFn, inheritedVal, fallbackVal) {
        if (editor.isLiveTier) {
            const liveVal = editor.settingsMap && editor.settingsMap[key] !== undefined
                ? Number(editor.settingsMap[key]) : fallbackVal;
            return labelFn(liveVal);
        }
        if (editor.isInheritedTier) {
            if (!editor.hasOverride(key))
                return editor.inheritedDefaultOption(labelFn(inheritedVal));
            return labelFn(Number(editor.overridesMap[key]));
        }
        const cur = editor.hasOverride(key) ? Number(editor.overridesMap[key]) : fallbackVal;
        return labelFn(cur);
    }

    function pickIntOption(key, optionText, values, labelFn, inheritedVal) {
        if (editor.isInheritedTier
                && optionText === editor.inheritedDefaultOption(labelFn(inheritedVal))) {
            editor.updateOverride(key, false, 0);
            return;
        }
        for (let i = 0; i < values.length; ++i) {
            if (labelFn(values[i]) === optionText) {
                const v = values[i];
                if (!editor.isInheritedTier && !editor.isLiveTier && v === 0)
                    editor.updateOverride(key, false, 0);
                else
                    editor.updateOverride(key, true, v);
                return;
            }
        }
    }

    component SettingKnobRow: GridLayout {
        id: knobRow
        property string labelText: ""
        property string hintText: ""
        property bool isCustom: false
        property var comboOptions: []
        property string comboValue: ""
        signal optionPicked(string option)

        Layout.fillWidth: true
        columns: editor.compact ? 1 : 2
        columnSpacing: Tokens.s6
        rowSpacing: Tokens.s2

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s1

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: knobRow.labelText
                    color: editor.inkPrimary
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Label {
                    visible: knobRow.isCustom
                    text: qsTr("Custom")
                    color: editor.inkAccent
                    font.pixelSize: Tokens.textCaption
                    font.weight: Font.DemiBold
                }
            }

            Label {
                visible: knobRow.hintText.length > 0
                text: knobRow.hintText
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        Kit.ComboButton {
            Layout.fillWidth: editor.compact
            Layout.alignment: editor.compact ? Qt.AlignLeft : Qt.AlignVCenter
            darkCinema: editor.darkCinema
            options: knobRow.comboOptions
            value: knobRow.comboValue
            onPicked: function (option) { knobRow.optionPicked(option); }
        }
    }

    // Live target-monitor Auto summary + Reset action.
    RowLayout {
        Layout.fillWidth: true
        spacing: Tokens.s3

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s1

            Label {
                text: editor.autoDisplaySummary.length > 0
                      ? editor.autoDisplaySummary
                      : qsTr("Auto (match display)")
                color: editor.inkStrong
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Label {
                visible: editor.tier === "global"
                text: qsTr("Auto matches the Play window display, refresh rate, HDR, and audio channels automatically.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        Kit.OutlineButton {
            objectName: "streamSettingsResetButton"
            size: Kit.DishButton.Small
            text: qsTr("Reset to default")
            enabled: editor.hasOverrides
            visible: !editor.isLiveTier && editor.hasOverrides
            onClicked: editor.resetRequested()
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: editor.dividerColor
    }

    // ── Video section (9 canonical knobs) ────────────────────────────────────
    Label {
        visible: editor.domain === "all" && editor.showVideo
        text: qsTr("Video")
        color: editor.inkMuted
        font.pixelSize: Tokens.textCaption
        font.weight: Font.DemiBold
        Layout.fillWidth: true
    }

    // 1. Resolution
    SettingKnobRow {
        objectName: "streamKnobResolution"
        visible: editor.showVideo
        labelText: qsTr("Resolution")
        isCustom: editor.hasOverride("resolution")
        comboOptions: editor.buildStringOptions(
            editor.resolutionTokens, editor.resolutionLabel, editor.inheritedMap.resolution)
        comboValue: editor.currentStringValue(
            "resolution", editor.resolutionLabel, editor.inheritedMap.resolution, "auto")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "resolution", opt, editor.resolutionTokens, editor.resolutionLabel,
                editor.inheritedMap.resolution);
        }
    }

    // 2. Refresh rate
    SettingKnobRow {
        objectName: "streamKnobRefreshRate"
        visible: editor.showVideo
        labelText: qsTr("Refresh rate")
        isCustom: editor.hasOverride("refreshRateHz")
        comboOptions: editor.buildIntOptions(
            editor.refreshRateValues, editor.refreshRateLabel, editor.inheritedMap.refreshRateHz)
        comboValue: editor.currentIntValue(
            "refreshRateHz", editor.refreshRateLabel, editor.inheritedMap.refreshRateHz, 0)
        onOptionPicked: function (opt) {
            editor.pickIntOption(
                "refreshRateHz", opt, editor.refreshRateValues, editor.refreshRateLabel,
                editor.inheritedMap.refreshRateHz);
        }
    }

    // 3. HDR
    SettingKnobRow {
        objectName: "streamKnobHdr"
        visible: editor.showVideo
        labelText: qsTr("HDR")
        isCustom: editor.hasOverride("hdr")
        comboOptions: editor.buildStringOptions(
            editor.hdrTokens, editor.hdrLabel, editor.inheritedMap.hdr)
        comboValue: editor.currentStringValue(
            "hdr", editor.hdrLabel, editor.inheritedMap.hdr, "auto")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "hdr", opt, editor.hdrTokens, editor.hdrLabel, editor.inheritedMap.hdr);
        }
    }

    // 4. Bitrate
    SettingKnobRow {
        objectName: "streamKnobBitrate"
        visible: editor.showVideo
        labelText: qsTr("Bitrate")
        hintText: editor.bitrateExplanationText
        isCustom: editor.hasOverride("maxBitrateKbps")
        comboOptions: editor.buildIntOptions(
            editor.bitrateValues, editor.bitrateLabel, editor.inheritedMap.maxBitrateKbps)
        comboValue: editor.currentIntValue(
            "maxBitrateKbps", editor.bitrateLabel, editor.inheritedMap.maxBitrateKbps, 0)
        onOptionPicked: function (opt) {
            editor.pickIntOption(
                "maxBitrateKbps", opt, editor.bitrateValues, editor.bitrateLabel,
                editor.inheritedMap.maxBitrateKbps);
        }
    }

    Kit.OutlineButton {
        objectName: "streamBitrateGuideToggle"
        visible: editor.showVideo && !editor.darkCinema
        text: editor.bitrateGuideExpanded
              ? qsTr("Hide bitrate guide")
              : qsTr("What each bitrate means")
        onClicked: editor.bitrateGuideExpanded = !editor.bitrateGuideExpanded
    }

    AbstractButton {
        id: darkCinemaGuideToggle
        objectName: "streamBitrateGuideToggleDark"
        visible: editor.showVideo && editor.darkCinema
        text: editor.bitrateGuideExpanded
              ? qsTr("Hide bitrate guide")
              : qsTr("What each bitrate means")
        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch, darkGuideLbl.implicitHeight + Tokens.s3)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.Button
        Accessible.name: darkCinemaGuideToggle.text
        onClicked: editor.bitrateGuideExpanded = !editor.bitrateGuideExpanded

        background: Rectangle {
            radius: Tokens.radiusChip
            color: darkCinemaGuideToggle.hovered ? Theme.playPillHover : Theme.playPillKeySurface
            border.width: 1
            border.color: Theme.playPillBorder
        }
        contentItem: Text {
            id: darkGuideLbl
            text: darkCinemaGuideToggle.text
            font.pixelSize: Tokens.textDetail
            color: Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Rectangle {
        visible: editor.showVideo && editor.bitrateGuideExpanded
        Layout.fillWidth: true
        implicitHeight: bitrateGuideCol.implicitHeight + Tokens.s8
        radius: Tokens.radiusControl
        color: editor.guideSurface
        border.width: 1
        border.color: editor.dividerColor

        ColumnLayout {
            id: bitrateGuideCol
            anchors.fill: parent
            anchors.margins: Tokens.s4
            spacing: Tokens.s2

            Label {
                text: qsTr("Auto: Adapts smoothly between 2 and 150 Mbps on Satellite based on display mode and Wi-Fi quality. On Moonlight hosts, picks a fixed target for the chosen mode.")
                color: editor.inkPrimary
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("5 Mbps: Very tight links or 720p at 30 fps over distant Wi-Fi or mobile hotspots.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("10 Mbps: Light 720p at 60 fps or low-bandwidth 1080p at 30 fps.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("20 Mbps: Everyday 1080p at 60 fps on crowded 5 GHz Wi-Fi.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("35 Mbps: Sharp 1080p at 60 to 120 fps or balanced 1440p at 60 fps.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("50 Mbps: Crisp 1440p at 120 fps or everyday 4K at 60 fps SDR.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("80 Mbps: High-detail 4K at 60 fps HDR10 on strong 5 or 6 GHz Wi-Fi.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("100 Mbps: Fast-motion 4K at 60 to 120 fps HDR10 on Wi-Fi 6E/7 or Ethernet.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("150 Mbps: Matches Satellite Auto ceiling. Reference 4K at 120 fps on wired gigabit Ethernet.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("200 Mbps: Lifts cap above Auto for 4K high-refresh HDR10 on wired Ethernet.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("250 Mbps: Maximum wired LAN ceiling for 4K or 5K at 120 Hz and 4:4:4 desktop text.")
                color: editor.inkMuted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }

    // 5. Frame pacing
    SettingKnobRow {
        objectName: "streamKnobPacing"
        visible: editor.showVideo
        labelText: qsTr("Frame pacing")
        isCustom: editor.hasOverride("pacingMode")
        comboOptions: editor.buildStringOptions(
            editor.pacingTokens, editor.pacingLabel, editor.inheritedMap.effectivePacingMode || "balanced")
        comboValue: editor.currentStringValue(
            "pacingMode", editor.pacingLabel, editor.inheritedMap.effectivePacingMode || "balanced", "balanced")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "pacingMode", opt, editor.pacingTokens, editor.pacingLabel,
                editor.inheritedMap.effectivePacingMode || "balanced");
        }
    }

    // 6. Codec
    SettingKnobRow {
        objectName: "streamKnobCodec"
        visible: editor.showVideo
        labelText: qsTr("Codec")
        isCustom: editor.hasOverride("codec")
        comboOptions: editor.buildStringOptions(
            editor.codecTokens, editor.codecLabel, editor.inheritedMap.codec)
        comboValue: editor.currentStringValue(
            "codec", editor.codecLabel, editor.inheritedMap.codec, "auto")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "codec", opt, editor.codecTokens, editor.codecLabel, editor.inheritedMap.codec);
        }
    }

    // 7. Color
    SettingKnobRow {
        objectName: "streamKnobChroma"
        visible: editor.showVideo
        labelText: qsTr("Color")
        isCustom: editor.hasOverride("chroma")
        comboOptions: editor.buildStringOptions(
            editor.chromaTokens, editor.chromaLabel, editor.inheritedMap.effectiveChroma || "420")
        comboValue: editor.currentStringValue(
            "chroma", editor.chromaLabel, editor.inheritedMap.effectiveChroma || "420", "420")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "chroma", opt, editor.chromaTokens, editor.chromaLabel,
                editor.inheritedMap.effectiveChroma || "420");
        }
    }

    // 8. Display strategy
    SettingKnobRow {
        objectName: "streamKnobDisplayStrategy"
        visible: editor.showVideo
        labelText: qsTr("Display strategy")
        isCustom: editor.hasOverride("displayStrategy")
        comboOptions: editor.buildStringOptions(
            editor.displayStrategyTokens, editor.displayStrategyLabel,
            editor.inheritedMap.displayStrategy)
        comboValue: editor.currentStringValue(
            "displayStrategy", editor.displayStrategyLabel,
            editor.inheritedMap.displayStrategy, "auto")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "displayStrategy", opt, editor.displayStrategyTokens, editor.displayStrategyLabel,
                editor.inheritedMap.displayStrategy);
        }
    }

    // 9. Session mode (hidden on Moonlight hosts)
    SettingKnobRow {
        objectName: "streamKnobSessionMode"
        visible: editor.showVideo && !editor.isMoonlight
        labelText: qsTr("Session mode")
        isCustom: editor.hasOverride("sessionMode")
        comboOptions: editor.buildStringOptions(
            editor.sessionModeTokens, editor.sessionModeLabel, editor.inheritedMap.sessionMode)
        comboValue: editor.currentStringValue(
            "sessionMode", editor.sessionModeLabel, editor.inheritedMap.sessionMode, "auto")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "sessionMode", opt, editor.sessionModeTokens, editor.sessionModeLabel,
                editor.inheritedMap.sessionMode);
        }
    }

    // ── Audio section (explicitly separated from Video, D-110) ───────────────
    Rectangle {
        visible: editor.domain === "all" && editor.showVideo && editor.showAudio
        Layout.fillWidth: true
        implicitHeight: 1
        color: editor.dividerColor
    }

    Label {
        visible: editor.domain === "all" && editor.showAudio
        text: qsTr("Audio")
        color: editor.inkMuted
        font.pixelSize: Tokens.textCaption
        font.weight: Font.DemiBold
        Layout.fillWidth: true
    }

    SettingKnobRow {
        objectName: "streamKnobAudioChannels"
        visible: editor.showAudio
        labelText: qsTr("Sound format")
        isCustom: editor.hasOverride("audioChannels")
        comboOptions: editor.buildIntOptions(
            editor.audioChannelValues, editor.audioChannelsLabel,
            editor.inheritedMap.audioChannels)
        comboValue: editor.currentIntValue(
            "audioChannels", editor.audioChannelsLabel, editor.inheritedMap.audioChannels, 0)
        onOptionPicked: function (opt) {
            editor.pickIntOption(
                "audioChannels", opt, editor.audioChannelValues, editor.audioChannelsLabel,
                editor.inheritedMap.audioChannels);
        }
    }

    SettingKnobRow {
        objectName: "streamKnobSoundStrategy"
        visible: editor.showAudio && !editor.isMoonlight
        labelText: qsTr("PC sound capture")
        hintText: qsTr("Virtual audio device keeps PC speakers quiet; Shared plays on both.")
        isCustom: editor.hasOverride("soundStrategy")
        comboOptions: editor.buildStringOptions(
            editor.soundStrategyTokens, editor.soundStrategyLabel,
            editor.inheritedMap.soundStrategy)
        comboValue: editor.currentStringValue(
            "soundStrategy", editor.soundStrategyLabel, editor.inheritedMap.soundStrategy, "auto")
        onOptionPicked: function (opt) {
            editor.pickStringOption(
                "soundStrategy", opt, editor.soundStrategyTokens, editor.soundStrategyLabel,
                editor.inheritedMap.soundStrategy);
        }
    }
}
