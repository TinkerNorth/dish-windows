// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PcDetailPage — Mandatory Dish 1.0 desktop PC detail page (D-66, D-70, D-71, D-75).
// Unified for both Satellite and Moonlight hosts: link status, identity/protocol,
// adaptive SlotMeter with privacy-safe "elsewhere" occupancy, bound local
// controllers, PC features (Mouse control disabledByHost vs notSupported,
// controller audio, UIPI refusal), Moonlight app picker, and Forget confirmation.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: page.pcLabel

    property string pcId: ""
    property int revision: 0
    property int latencyRevision: 0

    readonly property var detail: page.revision >= 0 ? App.pcDetail(page.pcId) : ({})
    readonly property string liveLatencyText: {
        void page.latencyRevision;
        if (page.isMoonlight)
            return "";
        return App.connectionModel.latencyTextFor(page.pcId);
    }
    readonly property bool isMoonlight: String(page.detail.kind || "") === "moonlight"
    readonly property string moonlightSessionState: String(page.detail.moonlightSessionState || "")
    readonly property string linkState: String(page.detail.linkState || "")
    readonly property bool isPairing: page.linkState === "pairing"
        || page.moonlightSessionState === "pairingPin"
    readonly property bool isUnpairedMoonlight: page.isMoonlight && !Boolean(page.detail.paired)
    readonly property bool moonlightNeedsPairing: page.isMoonlight
        && !page.isPairing
        && (page.isUnpairedMoonlight
            || page.moonlightSessionState === "trustLost"
            || page.moonlightSessionState === "notPaired")
    readonly property string pcLabel: String(page.detail.label || qsTr("PC"))
    readonly property bool isLive: Boolean(page.detail.liveLink)
    readonly property bool isConnecting: !page.isLive
        && (page.linkState === "connecting"
            || page.linkState === "launching"
            || page.isPairing
            || (page.isMoonlight
                && (page.moonlightSessionState === "joining"
                    || page.moonlightSessionState === "appsLoading")))
    readonly property var boundControllers: page.detail.boundControllers || []

    readonly property string headerTitle: page.pcLabel
    readonly property string headerSub: {
        const ip = String(page.detail.ip || "");
        const kindWord = page.isMoonlight ? qsTr("Moonlight") : qsTr("Satellite");
        const lat = page.liveLatencyText.length > 0
            ? page.liveLatencyText
            : String(page.detail.latencyText || "");
        if (lat.length > 0)
            return qsTr("%1 · %2 · %3").arg(kindWord).arg(ip).arg(lat);
        return ip.length > 0 ? qsTr("%1 · %2").arg(kindWord).arg(ip) : kindWord;
    }
    readonly property string headerDot: page.isLive ? "success"
                                      : String(page.detail.linkState) === "stale" ? "error"
                                      : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    property var moonlightAppsList: []

    ListModel { id: boundControllersModel }

    function syncBoundControllers() {
        const next = page.boundControllers || [];
        const alive = {};
        for (let i = 0; i < next.length; ++i)
            alive[String(next[i].slotId || "")] = true;

        for (let r = boundControllersModel.count - 1; r >= 0; --r) {
            if (!alive[boundControllersModel.get(r).slotId])
                boundControllersModel.remove(r);
        }
        for (let i = 0; i < next.length; ++i) {
            const raw = next[i];
            const row = {
                slotId: String(raw.slotId || ""),
                name: String(raw.name || ""),
                emulateName: String(raw.emulateName || "")
            };
            if (i >= boundControllersModel.count
                    || boundControllersModel.get(i).slotId !== row.slotId) {
                let existing = -1;
                for (let j = i + 1; j < boundControllersModel.count; ++j) {
                    if (boundControllersModel.get(j).slotId === row.slotId) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    boundControllersModel.move(existing, i, 1);
                } else {
                    boundControllersModel.insert(i, row);
                    continue;
                }
            }
            const cur = boundControllersModel.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    boundControllersModel.setProperty(i, k, row[k]);
            }
        }
    }

    onBoundControllersChanged: page.syncBoundControllers()

    Component.onCompleted: {
        page.syncBoundControllers();
        if (page.isMoonlight && page.pcId.length > 0) {
            App.probeMoonlightHost(page.pcId);
            if (Boolean(page.detail.paired))
                App.refreshMoonlightApps(page.pcId);
        }
    }

    Connections {
        target: App
        function onStateChanged() { page.revision += 1; }
        function onMoonlightHostsChanged() {
            const wasPaired = Boolean(page.detail.paired);
            page.revision += 1;
            if (page.isMoonlight && !wasPaired && Boolean(page.detail.paired)
                    && page.moonlightAppsList.length === 0)
                App.refreshMoonlightApps(page.pcId);
        }
        function onMoonlightAppsChanged(id) {
            if (id === page.pcId)
                page.moonlightAppsList = App.moonlightApps();
        }
    }

    Connections {
        target: App.connectionModel
        function onNonLatencyChanged() { page.revision += 1; }
        function onLatencyChanged() { page.latencyRevision += 1; }
    }

    function mouseControlLabel() {
        const status = String(page.detail.mouseControlStatus || "unknown");
        if (status === "granted")
            return qsTr("On — allowed by this PC");
        if (status === "disabledByHost")
            return qsTr("Off on this PC — enable “Allow mouse control” in Satellite.");
        if (status === "notSupported")
            return qsTr("Mouse control is not supported on this PC.");
        if (status === "backendUnavailable")
            return qsTr("Mouse control backend is unavailable on this PC.");
        if (status === "denied")
            return qsTr("Mouse control was denied by this PC.");
        return qsTr("Available once connected.");
    }

    function forgetBodyText() {
        if (page.boundControllers.length === 0) {
            return qsTr("Remove %1 from Dish? You will need to pair again to reconnect.")
                .arg(page.pcLabel);
        }
        const names = [];
        for (let i = 0; i < page.boundControllers.length; ++i)
            names.push(String(page.boundControllers[i].name || ""));
        return qsTr("Remove %1 from Dish? This will unbind: %2.")
            .arg(page.pcLabel).arg(names.join(", "));
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : Tokens.contentMaxReading)
        spacing: Tokens.sectionGap

        // ── Status & Actions ────────────────────────────────────────────────
        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s4

                GridLayout {
                    Layout.fillWidth: true
                    columns: bodyColumn.width < Math.round(560 * Tokens.textScale) ? 1 : 2
                    columnSpacing: Tokens.s3
                    rowSpacing: Tokens.s3

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.StatusMark {
                            stateToken: page.isLive ? "live"
                                      : page.detail.serverBusy === true ? "warning"
                                      : page.isPairing ? "connecting"
                                      : page.moonlightNeedsPairing ? "warning"
                                      : page.linkState === "stale" ? "error"
                                      : page.isConnecting ? "connecting"
                                      : "ready"
                        }

                        ColumnLayout {
                            spacing: Tokens.s1
                            Layout.fillWidth: true

                            Label {
                                text: page.isLive ? qsTr("Connected")
                                    : page.detail.serverBusy === true ? qsTr("PC is busy")
                                    : page.isPairing ? qsTr("Pairing…")
                                    : (page.moonlightNeedsPairing
                                       || page.linkState === "stale")
                                      ? qsTr("Needs pairing")
                                    : page.isConnecting ? qsTr("Connecting…")
                                    : qsTr("Offline")
                                font.pixelSize: Tokens.textHeading
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                            Label {
                                text: page.isMoonlight
                                      ? qsTr("Moonlight host · %1").arg(String(page.detail.ip || ""))
                                      : (Number(page.detail.settledProtocol || 0) > 0
                                         ? qsTr("Protocol v%1 · %2")
                                             .arg(Number(page.detail.settledProtocol))
                                             .arg(String(page.detail.backendName || qsTr("virtual driver")))
                                         : qsTr("Satellite PC · %1:%2")
                                             .arg(String(page.detail.ip || ""))
                                             .arg(Number(page.detail.udpPort || 9876)))
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textMonoDetail
                                color: Theme.mutedStrong
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }
                    }

                    Flow {
                        Layout.fillWidth: bodyColumn.width < Math.round(560 * Tokens.textScale)
                        Layout.alignment: Qt.AlignVCenter
                        spacing: Tokens.s3

                        Kit.DishButton {
                            visible: page.moonlightNeedsPairing
                            text: qsTr("Pair")
                            variant: Kit.DishButton.Primary
                            onClicked: moonlightPairDialog.openFor(page.pcId, page.pcLabel)
                        }

                        Kit.DishButton {
                            visible: !page.moonlightNeedsPairing
                            text: page.isLive ? qsTr("Disconnect")
                                : page.isConnecting ? qsTr("Cancel")
                                : qsTr("Connect")
                            variant: (page.isLive || page.isConnecting)
                                     ? Kit.DishButton.Outline
                                     : Kit.DishButton.Primary
                            onClicked: {
                                if (page.isMoonlight) {
                                    if (page.isPairing)
                                        App.cancelMoonlightPairing(page.pcId);
                                    else if (page.isLive || page.isConnecting)
                                        App.disconnectMoonlightHost(page.pcId);
                                    else
                                        App.connectMoonlightHost(page.pcId, "");
                                } else {
                                    if (page.isLive || page.isConnecting)
                                        App.disconnectConnection(page.pcId);
                                    else
                                        App.reconnectConnection(page.pcId);
                                }
                            }
                        }

                        Kit.DishButton {
                            visible: !page.isMoonlight
                            text: qsTr("Pair again")
                            variant: Kit.DishButton.Outline
                            onClicked: pairDialog.openFor(page.pcId, page.pcLabel)
                        }
                    }
                }

                Kit.Callout {
                    visible: page.detail.pointerRefused === true
                    tone: Kit.Callout.Warning
                    text: qsTr("Pointer input is blocked while an elevated or UAC window is in front on this PC.")
                    Layout.fillWidth: true
                }

                Kit.Callout {
                    visible: page.detail.serverBusy === true
                    tone: Kit.Callout.Warning
                    text: qsTr("This PC is temporarily busy (HTTP 503). Retry in a moment.")
                    Layout.fillWidth: true
                }

                Kit.Callout {
                    visible: !page.isMoonlight && page.isLive && page.detail.backendAvailable === false
                    tone: Kit.Callout.Error
                    text: qsTr("The virtual controller driver on this PC is unavailable. Check Satellite on the PC.")
                    Layout.fillWidth: true
                }
            }
        }

        // ── Controller slots (adaptive SlotMeter + bound local controllers + "elsewhere") ──
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                glyph: "pad"
                label: qsTr("Controller slots")
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s4

                    Kit.SlotMeter {
                        yours: Number(page.detail.ownSlots || 0)
                        elsewhere: Number(page.detail.otherSlots || 0)
                        capacity: Number(page.detail.maxControllers || (page.isMoonlight ? 4 : 16))
                        Layout.fillWidth: true
                    }

                    Label {
                        visible: Number(page.detail.otherSlots || 0) > 0
                        text: qsTr("%n slot occupied elsewhere", "", Number(page.detail.otherSlots || 0))
                        font.pixelSize: Tokens.textDetail
                        color: Theme.mutedStrong
                        Layout.fillWidth: true
                    }

                    Repeater {
                        model: boundControllersModel
                        delegate: Kit.RowButton {
                            id: boundRow
                            required property string slotId
                            required property string name
                            required property string emulateName
                            Layout.fillWidth: true
                            title: boundRow.name
                            subtitle: boundRow.emulateName.length > 0
                                      ? qsTr("Emulated as %1").arg(boundRow.emulateName)
                                      : qsTr("Bound to this PC")
                            onClicked: {
                                if (page.shellApi) {
                                    page.shellApi.openControllerDetail(boundRow.slotId, boundRow.name);
                                }
                            }
                        }
                    }

                    Label {
                        visible: boundControllersModel.count === 0
                        text: qsTr("No local controllers bound to this PC.")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ── Receiver features (Satellite) ───────────────────────────────────
        ColumnLayout {
            visible: !page.isMoonlight
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                label: qsTr("PC features")
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s4

                    ColumnLayout {
                        spacing: Tokens.s1
                        Layout.fillWidth: true
                        Label {
                            text: qsTr("Mouse control")
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                        }
                        Label {
                            text: page.mouseControlLabel()
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Kit.CapabilityChip {
                            text: page.detail.hostMic ? qsTr("Controller mic") : qsTr("No controller mic")
                            tone: page.detail.hostMic ? Kit.CapabilityChip.Present : Kit.CapabilityChip.Absent
                        }
                        Kit.CapabilityChip {
                            text: page.detail.hostSpeaker ? qsTr("Controller speaker") : qsTr("No controller speaker")
                            tone: page.detail.hostSpeaker ? Kit.CapabilityChip.Present : Kit.CapabilityChip.Absent
                        }
                        Kit.CapabilityChip {
                            text: page.detail.hostHapticAudio ? qsTr("Haptic audio") : qsTr("No haptic audio")
                            tone: page.detail.hostHapticAudio ? Kit.CapabilityChip.Present : Kit.CapabilityChip.Absent
                        }
                    }
                }
            }
        }

        // ── Moonlight app picker (Moonlight hosts only) ─────────────────────
        ColumnLayout {
            visible: page.isMoonlight && !page.isUnpairedMoonlight
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.width < Math.round(520 * Tokens.textScale) ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s3

                Kit.SectionHeader {
                    label: qsTr("Moonlight apps")
                    Layout.fillWidth: bodyColumn.width >= Math.round(520 * Tokens.textScale)
                }

                Flow {
                    Layout.fillWidth: bodyColumn.width < Math.round(520 * Tokens.textScale)
                    Layout.alignment: Qt.AlignVCenter
                    spacing: Tokens.s3

                    Kit.DishButton {
                        text: qsTr("Refresh apps")
                        variant: Kit.DishButton.Outline
                        size: Kit.DishButton.Small
                        onClicked: App.refreshMoonlightApps(page.pcId)
                    }
                    Kit.DishButton {
                        visible: String(page.detail.moonlightRunningApp || "").length > 0
                        text: qsTr("Quit app")
                        variant: Kit.DishButton.Destructive
                        size: Kit.DishButton.Small
                        onClicked: App.quitMoonlightApp(page.pcId)
                    }
                }
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    Label {
                        visible: String(page.detail.moonlightAppName || "").length > 0
                        text: qsTr("Selected app: %1").arg(String(page.detail.moonlightAppName || ""))
                        font.pixelSize: Tokens.textBody
                        color: Theme.onSurface
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Repeater {
                        model: page.moonlightAppsList
                        delegate: Kit.RowButton {
                            required property var modelData
                            Layout.fillWidth: true
                            title: String(modelData.title || "")
                            subtitle: String(modelData.title || "") === String(page.detail.moonlightAppName || "")
                                      ? qsTr("Selected") : qsTr("Use for new sessions")
                            onClicked: App.setMoonlightApp(page.pcId, String(modelData.id || ""),
                                                           String(modelData.title || ""))
                        }
                    }

                    Label {
                        visible: page.moonlightAppsList.length === 0
                        text: qsTr("Refresh to load apps from this Moonlight host.")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ── Danger zone: Forget PC (D-71 named confirmation) ────────────────
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Kit.DishButton {
                text: qsTr("Forget %1").arg(page.pcLabel)
                variant: Kit.DishButton.Destructive
                onClicked: forgetConfirm.open()
            }
        }
    }

    PairingDialog { id: pairDialog }
    MoonlightPairDialog { id: moonlightPairDialog }

    Kit.ConfirmDialog {
        id: forgetConfirm
        eyebrow: qsTr("Forget PC")
        heading: qsTr("Forget %1?").arg(page.pcLabel)
        bodyText: page.forgetBodyText()
        acceptText: qsTr("Forget")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forgetConfirm.close();
            if (page.isMoonlight)
                App.forgetMoonlightHost(page.pcId);
            else
                App.forgetConnection(page.pcId);
            if (page.shellStack && page.shellStack.depth > 1)
                page.shellStack.pop();
        }
    }
}
