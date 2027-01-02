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
    readonly property bool needsLiveTelemetry: true

    property string pcId: ""
    property bool scrollToScreen: false
    property int revision: 0
    property int screenRevision: 0
    property int latencyRevision: 0
    property int telemetryRevision: 0
    property int streamSettingsRevision: 0
    property string editAddressError: ""
    property bool showOnPickerOpen: false
    property string pendingCloseAppId: ""
    property string pendingCloseAppName: ""
    property bool pendingCloseAppSelected: false
    property string pendingForceCloseAppId: ""
    property string pendingForceCloseAppName: ""

    readonly property var detail: page.revision >= 0 ? App.connections.pcDetail(page.pcId) : ({})
    readonly property var screenDetail: {
        void page.revision;
        void page.screenRevision;
        return !page.isMoonlight ? App.play.pcScreenDetail(page.pcId) : ({ visible: false });
    }
    readonly property var multiStreamInfo: {
        void page.revision;
        void page.screenRevision;
        return (!page.isMoonlight && page.pcId.length > 0)
            ? App.play.multiStreamInfoFor(page.pcId) : ({});
    }
    readonly property string primaryCtaToken: String(page.multiStreamInfo.primaryCta || "play")
    readonly property string secondaryCtaToken: String(page.multiStreamInfo.secondaryCta || "")
    readonly property var pcStreamSettings: {
        void page.revision;
        void page.streamSettingsRevision;
        return page.pcId.length > 0 ? App.streamSettings.perPcStreamSettings(page.pcId) : ({});
    }
    readonly property var telemetry: {
        void page.revision;
        void page.latencyRevision;
        void page.telemetryRevision;
        return page.isLive ? App.connections.pcTelemetry(page.pcId) : ({});
    }
    readonly property string liveLatencyText: {
        void page.latencyRevision;
        if (page.isMoonlight)
            return "";
        return App.connections.connectionModel.latencyTextFor(page.pcId);
    }
    readonly property bool isMoonlight: String(page.detail.kind || "") === "moonlight"
    readonly property string moonlightSessionState: String(page.detail.moonlightSessionState || "")
    readonly property string linkState: String(page.detail.linkState || "")
    readonly property bool satelliteReversePairingActive: !page.isMoonlight
        && page.pcId.length > 0
        && App.connections.reversePairingPhase === "awaiting"
        && App.connections.reversePairingServerId === page.pcId
    readonly property string reversePairingCountdownText: {
        const total = Math.max(0, Number(App.connections.reversePairingRemainingSec || 0));
        const mins = Math.floor(total / 60);
        const secs = total % 60;
        return mins + ":" + (secs < 10 ? "0" : "") + secs;
    }
    readonly property string trust: String(page.detail.trust || (Boolean(page.detail.paired) ? "paired" : (page.linkState === "stale" ? "refused" : "notPaired")))
    readonly property bool isRefusedSatellite: !page.isMoonlight && page.trust === "refused"
    readonly property bool isUnpairedSatellite: !page.isMoonlight && page.trust === "notPaired"
    readonly property bool isPairing: page.linkState === "pairing" || Boolean(page.detail.pairing)
        || (page.isUnpairedSatellite && page.linkState === "connecting")
        || page.moonlightSessionState === "pairingPin" || page.satelliteReversePairingActive
    readonly property bool isUnpairedMoonlight: page.isMoonlight && !Boolean(page.detail.paired)
    readonly property bool moonlightRefused: page.isMoonlight && !page.isPairing
        && (page.moonlightSessionState === "trustLost" || page.moonlightSessionState === "hostReplaced")
    readonly property bool moonlightNeedsPairing: page.isMoonlight && !page.isPairing && !page.moonlightRefused
        && (page.isUnpairedMoonlight || page.moonlightSessionState === "notPaired")
    readonly property string pcLabel: String(page.detail.label || qsTr("PC"))
    readonly property bool isLive: Boolean(page.detail.liveLink)
    readonly property string wakePhase: String(page.detail.wakePhase || "idle")
    readonly property bool isWaking: !page.isLive && (page.wakePhase === "waking" || page.wakePhase === "stillWaiting")
    readonly property bool isConnecting: !page.isLive && (page.linkState === "connecting"
        || page.linkState === "launching" || page.isPairing
        || (page.isMoonlight && (page.moonlightSessionState === "joining" || page.moonlightSessionState === "appsLoading")))
    readonly property var boundControllers: page.detail.boundControllers || []

    readonly property string headerTitle: page.pcLabel
    readonly property string headerSub: {
        const ip = String(page.detail.ip || "");
        const kindWord = String(page.detail.vendorDisplayName || (page.isMoonlight ? qsTr("Sunshine") : qsTr("Satellite")));
        const lat = page.liveLatencyText.length > 0
            ? page.liveLatencyText
            : String(page.detail.latencyText || "");
        if (lat.length > 0)
            return qsTr("%1 · %2 · %3").arg(kindWord).arg(ip).arg(lat);
        return ip.length > 0 ? qsTr("%1 · %2").arg(kindWord).arg(ip) : kindWord;
    }
    readonly property string headerDot: (page.isLive && !page.isMoonlight && page.detail.backendAvailable === false) ? "warning"
        : page.isLive ? "success" : (page.isRefusedSatellite || page.moonlightRefused) ? "error" : "muted"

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
        App.streamSettings.refreshDisplayProbe();
        if (page.isMoonlight && page.pcId.length > 0) {
            page.moonlightAppsList = App.library.moonlightAppsFor(page.pcId);
            App.connections.probeMoonlightHost(page.pcId);
            if (Boolean(page.detail.paired))
                App.connections.refreshMoonlightApps(page.pcId);
        }
        if (page.scrollToScreen)
            Qt.callLater(function () { page.scrollToItem(screenSection); });
    }

    onShowOnPickerOpenChanged: {
        if (!page.isMoonlight && page.pcId.length > 0)
            App.play.setScreenTargetPickerOpen(page.pcId, page.showOnPickerOpen);
    }

    StackView.onDeactivating: {
        page.showOnPickerOpen = false;
        App.play.cancelPendingScreenPlay(page.pcId);
        if (App.connections.editAddressBusy) App.connections.cancelEditConnectionAddress();
    }
    Component.onDestruction: {
        if (page.showOnPickerOpen) App.play.setScreenTargetPickerOpen(page.pcId, false);
        App.play.cancelPendingScreenPlay(page.pcId);
        if (App.connections.editAddressBusy) App.connections.cancelEditConnectionAddress();
    }

    Connections { target: App.play; function onScreenStateChanged() { page.screenRevision += 1; } }
    Connections { target: App.diagnostics; function onTelemetryChanged() { page.telemetryRevision += 1; } }
    Connections {
        target: App.connections
        function onStateChanged() { page.revision += 1; }
        function onMoonlightHostsChanged() {
            const wasPaired = Boolean(page.detail.paired);
            page.revision += 1;
            if (page.isMoonlight && !wasPaired && Boolean(page.detail.paired) && page.moonlightAppsList.length === 0)
                App.connections.refreshMoonlightApps(page.pcId);
        }
        function onMoonlightAppsChanged(id) {
            if (id === page.pcId) page.moonlightAppsList = App.library.moonlightAppsFor(page.pcId);
        }
        function onEditAddressFinished(ok, oldId, newId, errorToken) {
            if (oldId === page.pcId && editAddressDialog.visible)
                page.finishEditAddress(ok, newId, errorToken);
        }
    }
    Connections { target: App.streamSettings; function onStreamSettingsChanged() { page.streamSettingsRevision += 1; } }

    Connections {
        target: App.connections.connectionModel
        function onNonLatencyChanged() { page.revision += 1; }
        function onLatencyChanged() { page.latencyRevision += 1; }
    }

    function mouseControlLabel() {
        const status = String(page.detail.mouseControlStatus || "unknown");
        if (status === "granted")
            return qsTr("On · allowed by this PC");
        if (status === "disabledByHost")
            return qsTr("Off on this PC. Enable “Allow mouse control” in Satellite.");
        if (status === "notSupported")
            return qsTr("Mouse control is not supported on this PC.");
        if (status === "backendUnavailable")
            return qsTr("Mouse control backend is unavailable on this PC.");
        if (status === "denied")
            return qsTr("Mouse control was denied by this PC.");
        return qsTr("Available once connected.");
    }

    function forgetBodyText() {
        let base = "";
        if (page.boundControllers.length === 0) {
            base = qsTr("Remove %1 from Dish? You will need to pair again to reconnect.")
                .arg(page.pcLabel);
        } else {
            const names = [];
            for (let i = 0; i < page.boundControllers.length; ++i)
                names.push(String(page.boundControllers[i].name || ""));
            base = qsTr("Remove %1 from Dish? This will unbind: %2.")
                .arg(page.pcLabel).arg(names.join(", "));
        }
        if (!page.isMoonlight && String(page.screenDetail.videoOn || "") === "cast"
                && String(page.screenDetail.castSentBy || "") === "self"
                && String(page.screenDetail.castTargetName || "").length > 0) {
            base += "\n\n" + qsTr("Also stops the screen on %1.")
                .arg(String(page.screenDetail.castTargetName));
        }
        return base;
    }

    function screenSectionTitle() {
        const st = String(page.screenDetail.sectionState || "notAvailable");
        if (st === "allowed") return qsTr("Allowed");
        if (st === "screenOffOnPc") return qsTr("Screen off on the PC");
        if (st === "screenNotSupported") return qsTr("Screen not supported");
        if (st === "screenNotAvailable") return qsTr("Screen not available");
        if (st === "needsSatelliteForScreen") return qsTr("Needs Satellite %1 or later").arg("2.6");
        if (Boolean(page.screenDetail.showPendingStart)) return qsTr("Starting…");
        return qsTr("Not available");
    }

    function screenSectionHint() {
        const st = String(page.screenDetail.sectionState || "notAvailable");
        if (st === "screenOffOnPc")
            return qsTr("Turn on \"Allow screen and sound\" in Satellite on the PC.");
        if (st === "screenNotSupported" || st === "screenNotAvailable")
            return qsTr("Open Settings in Satellite on the PC to see why.");
        return "";
    }

    function launchOrJoinApp(appId) {
        if (!page.pcId)
            return;
        const decision = App.play.requestPlayOrJoin(page.pcId, appId || "");
        if (decision && decision.action === "openJoinDialog") {
            pcDetailMultiStreamJoinDialog.openFor(page.pcId, page.pcLabel, appId || "");
        } else if (decision && decision.action === "openCompanionRemote") {
            page.showOnPickerOpen = true;
            App.play.setScreenTargetPickerOpen(page.pcId, true);
        }
    }

    function ctaLabelFor(token) {
        if (token === "returnToStream") return qsTr("Return to stream");
        if (token === "leaveStream") return qsTr("Leave stream");
        if (token === "joinStream") return qsTr("Join stream");
        if (token === "startNewScreen") return qsTr("Start new screen");
        return qsTr("Play");
    }

    function handleGamepadBack() {
        if (pcDetailMultiStreamJoinDialog.visible) {
            pcDetailMultiStreamJoinDialog.close();
            return true;
        }
        if (page.showOnPickerOpen) {
            page.showOnPickerOpen = false;
            return true;
        }
        if (closeAppConfirm.visible) {
            closeAppConfirm.close();
            return true;
        }
        if (forceCloseAppConfirm.visible) {
            forceCloseAppConfirm.close();
            return true;
        }
        if (forgetConfirm.visible) {
            forgetConfirm.close();
            return true;
        }
        return false;
    }

    function screenStatusText() {
        const st = String(page.screenDetail.cardStatus || "ready");
        if (st === "starting") return qsTr("Starting…");
        if (st === "showingHere") return qsTr("Showing here");
        if (st === "onCastTarget") {
            const tv = String(page.screenDetail.castTargetName || "");
            return tv.length > 0 ? qsTr("On %1").arg(tv) : qsTr("On another device");
        }
        if (st === "onAnotherDevice") return qsTr("On another device");
        if (st === "stoppedResponding") return qsTr("Stopped responding");
        if (st === "couldNotStart") return qsTr("Couldn't start");
        if (st === "couldNotShowScreen") return qsTr("Couldn't show the screen");
        if (st === "streamConnectionLost") return qsTr("Connection lost");
        if (st === "stopped") return qsTr("Stopped");
        if (st === "adminStopped") return qsTr("Stopped on %1.").arg(page.pcLabel);
        if (st === "appClosed") return qsTr("App closed");
        return qsTr("Ready");
    }

    function screenStatusMarkToken() {
        const mk = String(page.screenDetail.cardMark || "ring");
        if (mk === "spinner") return "connecting";
        if (mk === "triangle") return "warning";
        if (mk === "cross") return "error";
        if (mk === "dot") return "live";
        return "ready";
    }

    function showOnCurrentLabel() {
        const vOn = String(page.screenDetail.videoOn || "none");
        if (vOn === "self") return qsTr("This PC");
        if (vOn === "cast") {
            const tv = String(page.screenDetail.castTargetName || "");
            return tv.length > 0 ? tv : qsTr("On another device");
        }
        if (vOn === "other") return qsTr("On another device");
        return qsTr("Off");
    }

    function displayScreenAppName(app) {
        const raw = String(app.name || "");
        if (raw.length > 0) return raw;
        if (String(app.kind || "") === "desktop" || String(app.id || "") === "desktop")
            return qsTr("Desktop");
        return String(app.id || "");
    }

    function hostPipelineSummary() {
        const parts = [];
        const disp = String(page.screenDetail.hostPipelineDisplay || "");
        if (disp === "virtualDisplay") parts.push(qsTr("Virtual display"));
        else if (disp === "physicalMonitor") parts.push(qsTr("Physical monitor"));
        const hdr = String(page.screenDetail.hostPipelineHdr || "");
        if (hdr === "hdr10") parts.push(qsTr("HDR10"));
        else if (hdr === "sdr") parts.push(qsTr("SDR"));
        const snd = String(page.screenDetail.hostPipelineSound || "");
        if (snd === "virtualSound") parts.push(qsTr("Virtual sound"));
        else if (snd === "sharedSpeakers") parts.push(qsTr("Shared speakers"));
        return parts.join(" · ");
    }

    function openBindControllerForPc() {
        if (!page.shellApi)
            return;
        if (App.controllers.slotCount === 0) {
            page.shellApi.openSetupWizard("");
            return;
        }
        const cards = App.controllers.controllerCards();
        let targetSlot = "";
        for (let i = 0; i < cards.length; ++i) {
            if (Boolean(cards[i].bindable) && !Boolean(cards[i].waitingForController)
                    && !Boolean(cards[i].bound)) {
                targetSlot = String(cards[i].slotId || "");
                break;
            }
        }
        if (targetSlot.length === 0)
            targetSlot = String(App.controllers.defaultPadSlotId || "");
        if (targetSlot.length > 0)
            page.shellApi.openBindingEditor(targetSlot, page.pcId);
        else
            page.shellApi.openSetupWizard("");
    }

    function copyableAddress() {
        const host = String(page.detail.hostname || "").length > 0
                     ? String(page.detail.hostname)
                     : String(page.detail.ip || "");
        if (host.length === 0)
            return "";
        const defaultHttp = page.isMoonlight ? 47989 : 9443;
        const httpPort = Number(page.detail.httpPort || defaultHttp);
        return (httpPort > 0 && httpPort !== defaultHttp)
               ? qsTr("%1:%2").arg(host).arg(httpPort)
               : host;
    }

    function openEditAddressDialog() {
        page.editAddressError = "";
        editAddressField.text = page.copyableAddress();
        editUdpPortField.text = String(Number(page.detail.udpPort || 9876));
        editAddressDialog.open();
    }

    function editAddressErrorText(token) {
        if (token === "invalidAddress") return qsTr("Enter a valid IPv4 address or hostname, such as 192.168.1.50.");
        if (token === "invalidPort") return qsTr("Enter a valid UDP port between 1 and 65535.");
        if (token === "nonLocalAddress") return qsTr("Refusing to use a non-local address. Use a private LAN or VPN IPv4 address.");
        if (token === "ipv6NotSupported") return qsTr("Satellite can only be reached over IPv4.");
        if (token === "hostNotFound") return qsTr("Could not find that hostname on your network.");
        if (token === "pinConflict") return qsTr("Another PC is already trusted at that address. Forget the other PC first to preserve TLS pin safety.");
        if (token === "rowCollision") return qsTr("Another remembered PC already uses that address and port.");
        return qsTr("Could not update this PC’s address.");
    }

    function finishEditAddress(ok, nextId, errorToken) {
        if (!ok) { page.editAddressError = page.editAddressErrorText(String(errorToken || "")); return; }
        const idStr = String(nextId || "");
        if (idStr.length > 0 && idStr !== page.pcId) page.pcId = idStr;
        page.editAddressError = "";
        editAddressDialog.close();
        page.revision += 1;
        if (page.shellApi) page.shellApi.toast(qsTr("Updated address for %1.").arg(page.pcLabel), "success");
    }

    function submitEditAddress() {
        if (App.connections.editAddressBusy) return;
        const rawAddr = editAddressField.text.trim();
        let udpPort = 0;
        if (!page.isMoonlight) {
            const rawUdp = editUdpPortField.text.trim();
            if (rawUdp.length > 0) {
                if (!/^\d+$/.test(rawUdp)) { page.editAddressError = page.editAddressErrorText("invalidPort"); return; }
                udpPort = Number(rawUdp);
            }
        }
        const res = App.connections.editConnectionAddress(page.pcId, rawAddr, udpPort);
        if (res && Boolean(res.pending)) { page.editAddressError = ""; return; }
        page.finishEditAddress(Boolean(res && res.ok), res ? res.newId : "", res ? res.errorToken : "");
    }

    function rttSummaryText() {
        const samples = Number(page.telemetry.rttSamples || 0);
        if (samples > 0) {
            const p50 = Number(page.telemetry.rttP50Ms || 0).toFixed(1);
            const p99 = Number(page.telemetry.rttP99Ms || 0).toFixed(1);
            return qsTr("%1 ms median · %2 ms p99").arg(p50).arg(p99);
        }
        if (page.liveLatencyText.length > 0)
            return page.liveLatencyText;
        return qsTr("Measuring…");
    }

    function epochSummaryText() {
        const tok = String(page.telemetry.epoch || "unknown");
        if (tok === "inStep")
            return qsTr("In step");
        if (tok === "diverged")
            return qsTr("Out of step");
        return qsTr("Waiting for ack");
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
                            stateToken: (page.isLive && !page.isMoonlight
                                         && page.detail.backendAvailable === false) ? "warning"
                                      : page.isLive ? "live"
                                      : page.isWaking ? "connecting"
                                      : page.detail.serverBusy === true ? "warning"
                                      : page.isPairing ? "connecting"
                                      : (page.isRefusedSatellite || page.moonlightRefused) ? "error"
                                      : (page.moonlightNeedsPairing
                                         || (page.isUnpairedSatellite && Boolean(page.detail.discovered))) ? "warning"
                                      : page.isConnecting ? "connecting"
                                      : (page.isUnpairedSatellite && !Boolean(page.detail.discovered)) ? "muted"
                                      : "ready"
                        }

                        ColumnLayout {
                            spacing: Tokens.s1
                            Layout.fillWidth: true

                            Label {
                                text: page.isLive ? qsTr("Connected")
                                    : page.isWaking ? (page.wakePhase === "stillWaiting" ? qsTr("Still waiting for the PC") : qsTr("Waking…"))
                                    : page.detail.serverBusy === true ? qsTr("PC is busy")
                                    : page.isPairing ? qsTr("Pairing…")
                                    : (page.moonlightRefused || page.isRefusedSatellite) ? qsTr("Needs pairing")
                                    : (page.moonlightNeedsPairing || page.isUnpairedSatellite)
                                      ? (Boolean(page.detail.discovered) ? qsTr("Found · Not paired yet") : qsTr("Offline"))
                                    : page.isConnecting ? qsTr("Connecting…")
                                    : page.linkState === "ready" ? qsTr("Ready")
                                    : qsTr("Offline")
                                font.pixelSize: Tokens.textHeading
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                            Label {
                                text: page.isMoonlight
                                      ? qsTr("%1 · %2")
                                          .arg(String(page.detail.vendorDisplayName || qsTr("Sunshine")))
                                          .arg(String(page.detail.ip || ""))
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
                            visible: !page.isLive && (page.isWaking || Boolean(page.detail.canWake))
                            text: page.isWaking ? qsTr("Cancel") : qsTr("Wake PC")
                            variant: Kit.DishButton.Outline
                            onClicked: page.isWaking ? App.connections.cancelWakePc(page.pcId) : App.connections.wakePc(page.pcId)
                        }
                        Kit.DishButton {
                            visible: page.isLive && Boolean(page.detail.hostSleepAllowed)
                            text: qsTr("Put PC to sleep")
                            variant: Kit.DishButton.Outline
                            onClicked: App.connections.putPcToSleep(page.pcId)
                        }
                        Kit.DishButton {
                            visible: String(page.detail.webUiUrl || "").length > 0
                            text: qsTr("Open web UI")
                            variant: Kit.DishButton.Outline
                            onClicked: { if (String(page.detail.webUiUrl || "").length > 0) App.openExternalUrl(String(page.detail.webUiUrl || "")); }
                        }

                        Kit.DishButton {
                            visible: page.moonlightNeedsPairing || page.isUnpairedSatellite
                            text: page.satelliteReversePairingActive ? qsTr("Show pairing") : qsTr("Pair")
                            variant: Kit.DishButton.Primary
                            onClicked: {
                                if (!page.shellApi)
                                    return;
                                if (page.isMoonlight)
                                    page.shellApi.openMoonlightPairing(page.pcId, page.pcLabel);
                                else
                                    page.shellApi.openSatellitePairing(page.pcId, page.pcLabel);
                            }
                        }

                        Kit.DishButton {
                            visible: !page.moonlightNeedsPairing && !page.moonlightRefused
                                     && !page.isUnpairedSatellite && !page.isRefusedSatellite
                            text: page.isLive ? qsTr("Disconnect")
                                : page.isConnecting ? qsTr("Cancel")
                                : qsTr("Connect")
                            variant: (page.isLive || page.isConnecting)
                                     ? Kit.DishButton.Outline
                                     : Kit.DishButton.Primary
                            onClicked: {
                                if (page.isMoonlight) {
                                    if (page.isPairing)
                                        App.connections.cancelMoonlightPairing(page.pcId);
                                    else if (page.isLive || page.isConnecting)
                                        App.connections.disconnectMoonlightHost(page.pcId);
                                    else
                                        App.connections.connectMoonlightHost(page.pcId, "");
                                } else {
                                    if (page.isLive || page.isConnecting)
                                        App.connections.disconnectConnection(page.pcId);
                                    else
                                        App.connections.reconnectConnection(page.pcId);
                                }
                            }
                        }

                        Kit.DishButton {
                            visible: (!page.isMoonlight && !page.isUnpairedSatellite) || page.moonlightRefused
                            text: qsTr("Pair again")
                            variant: (page.isRefusedSatellite || page.moonlightRefused)
                                     ? Kit.DishButton.Primary : Kit.DishButton.Outline
                            onClicked: {
                                if (!page.shellApi) return;
                                if (page.isMoonlight)
                                    page.shellApi.openMoonlightPairing(page.pcId, page.pcLabel);
                                else
                                    page.shellApi.openSatellitePairing(page.pcId, page.pcLabel);
                            }
                        }

                        Kit.DishButton {
                            visible: Boolean(page.detail.remembered)
                            text: qsTr("Edit address")
                            variant: Kit.DishButton.Outline
                            onClicked: page.openEditAddressDialog()
                        }

                        Kit.DishButton {
                            visible: page.copyableAddress().length > 0
                            text: qsTr("Copy address")
                            variant: Kit.DishButton.Outline
                            onClicked: {
                                const addr = page.copyableAddress();
                                if (addr.length === 0)
                                    return;
                                App.diagnostics.copyToClipboard(addr);
                                if (page.shellApi)
                                    page.shellApi.toast(qsTr("Copied %1.").arg(addr), "success");
                            }
                        }
                    }
                }

                Label {
                    visible: !page.isMoonlight && page.isLive
                             && String(page.screenDetail.videoOn || "") === "cast"
                             && String(page.screenDetail.castTargetName || "").length > 0
                    text: qsTr("The screen stays on %1.").arg(String(page.screenDetail.castTargetName || ""))
                    font.pixelSize: Tokens.textDetail
                    color: Theme.mutedStrong
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                // Active Path B pairing banner (D-96 pairing continuity): keeps the
                // 4-digit code and live m:ss countdown visible on PcDetailPage.
                Kit.Callout {
                    id: activePairingBanner
                    objectName: "pcDetailActivePairingBanner"
                    visible: page.satelliteReversePairingActive
                    tone: Kit.Callout.Info
                    text: qsTr("Pairing in progress · Code %1 · %2")
                        .arg(App.connections.reversePairingPin)
                        .arg(page.reversePairingCountdownText)
                    Layout.fillWidth: true

                    Kit.DishButton {
                        text: qsTr("Show pairing")
                        variant: Kit.DishButton.Outline
                        size: Kit.DishButton.Small
                        onClicked: {
                            if (page.shellApi)
                                page.shellApi.openSatellitePairing(page.pcId, page.pcLabel);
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

        // ── Screen and sound (D-91, Satellite PCs) ──────────────────────────
        ColumnLayout {
            id: screenSection
            visible: !page.isMoonlight && Boolean(page.screenDetail.visible)
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                label: qsTr("Screen and sound")
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s5

                    // 1. Screen row
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s1

                        Label {
                            text: qsTr("Screen")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                            Layout.fillWidth: true
                        }

                        Label {
                            text: page.screenSectionTitle()
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                        Label {
                            visible: page.screenSectionHint().length > 0
                            text: page.screenSectionHint()
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                        RowLayout {
                            visible: Boolean(page.screenDetail.showStatusUnderAllowed)
                            spacing: Tokens.s2
                            Layout.fillWidth: true

                            Kit.StatusMark {
                                stateToken: page.screenStatusMarkToken()
                            }

                            Label {
                                text: page.screenStatusText()
                                font.pixelSize: Tokens.textDetail
                                font.weight: Font.DemiBold
                                color: Theme.contrastThemeActive ? Theme.onSurface
                                     : String(page.screenDetail.cardTone || "") === "warning" ? Theme.warning
                                     : String(page.screenDetail.cardTone || "") === "error" ? Theme.error
                                     : Theme.onSurface
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }

                            Kit.DishButton {
                                objectName: "pcDetailSessionPrimaryCta"
                                visible: page.primaryCtaToken === "returnToStream"
                                         || page.primaryCtaToken === "joinStream"
                                         || page.primaryCtaToken === "startNewScreen"
                                text: page.ctaLabelFor(page.primaryCtaToken)
                                variant: Kit.DishButton.Primary
                                size: Kit.DishButton.Small
                                onClicked: page.launchOrJoinApp("")
                            }

                            Kit.DishButton {
                                objectName: "pcDetailSessionSecondaryCta"
                                visible: page.secondaryCtaToken === "leaveStream"
                                         || page.secondaryCtaToken === "startNewScreen"
                                text: page.ctaLabelFor(page.secondaryCtaToken)
                                variant: Kit.DishButton.Outline
                                size: Kit.DishButton.Small
                                onClicked: {
                                    if (page.secondaryCtaToken === "leaveStream")
                                        App.play.leaveOwnStream(page.pcId);
                                    else
                                        pcDetailMultiStreamJoinDialog.openFor(page.pcId, page.pcLabel, "");
                                }
                            }
                        }
                    }

                    // 2. Apps list (live when Allowed, or remembered apps when Not connected / Connecting)
                    ColumnLayout {
                        visible: (Boolean(page.screenDetail.showFullControls)
                                  || Boolean(page.screenDetail.showRememberedApps))
                                 && (page.screenDetail.apps || []).length > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Label {
                                text: qsTr("Apps")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.muted
                                Layout.fillWidth: true
                            }

                            Kit.DishButton {
                                objectName: "pcDetailAllAppsButton"
                                text: qsTr("All apps")
                                variant: Kit.DishButton.Outline
                                size: Kit.DishButton.Small
                                onClicked: {
                                    if (page.shellApi)
                                        page.shellApi.openAppLibrary(page.pcId, page.pcLabel);
                                }
                            }
                        }

                        Repeater {
                            model: page.screenDetail.apps || []

                            delegate: Rectangle {
                                id: appRow
                                required property var modelData
                                readonly property bool isSelected: Boolean(appRow.modelData.selected)
                                readonly property bool isRunning: Boolean(appRow.modelData.running)
                                readonly property bool isClosing: Boolean(appRow.modelData.closing)
                                readonly property bool isStillRunning: Boolean(appRow.modelData.stillRunning)
                                readonly property bool canClose: Boolean(appRow.modelData.canClose)
                                readonly property bool canForceClose: Boolean(appRow.modelData.canForceClose)
                                readonly property string appName: page.displayScreenAppName(appRow.modelData)

                                Layout.fillWidth: true
                                implicitHeight: Math.max(Tokens.hitRow, appRowLayout.implicitHeight + Tokens.s4)
                                radius: Tokens.radiusTile
                                color: appRow.isSelected ? Theme.primaryFill : Theme.surfaceDim
                                border.width: Theme.contrastThemeActive ? 1 : 0
                                border.color: appRow.isSelected ? Theme.onPrimaryFill : Theme.outline

                                // Selected leading bar (3 x 16).
                                Rectangle {
                                    visible: appRow.isSelected
                                    width: Tokens.s1 + 1
                                    height: Tokens.s8
                                    radius: Tokens.radiusBar
                                    color: Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.primary
                                    anchors.left: parent.left
                                    anchors.leftMargin: Tokens.s2
                                    anchors.verticalCenter: parent.verticalCenter
                                    Accessible.ignored: true
                                }

                                RowLayout {
                                    id: appRowLayout
                                    anchors.fill: parent
                                    anchors.leftMargin: Tokens.s5
                                    anchors.rightMargin: Tokens.s4
                                    spacing: Tokens.s3

                                    Kit.BrandGlyph {
                                        glyph: String(appRow.modelData.glyph || "app-generic")
                                        useCustomTint: appRow.isSelected || Theme.contrastThemeActive
                                        tintColor: appRow.isSelected ? Theme.onPrimaryFill : Theme.glyph
                                        Layout.preferredWidth: Tokens.glyphMd
                                        Layout.preferredHeight: Tokens.glyphMd
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: Tokens.s1

                                        Label {
                                            text: appRow.appName
                                            font.pixelSize: Tokens.textBody
                                            font.weight: appRow.isSelected ? Font.DemiBold : Font.Normal
                                            color: appRow.isSelected ? Theme.onPrimaryFill : Theme.onSurface
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }

                                        Label {
                                            visible: appRow.isRunning || appRow.isClosing
                                            text: appRow.isStillRunning
                                                  ? qsTr("%1 is still running.").arg(appRow.appName)
                                                  : (appRow.isClosing ? qsTr("Closing…") : qsTr("Running"))
                                            font.pixelSize: Tokens.textCaption
                                            color: appRow.isSelected ? Theme.onPrimaryFill
                                                 : appRow.isStillRunning ? Theme.warning
                                                 : Theme.success
                                            Layout.fillWidth: true
                                        }
                                    }

                                    Kit.DishButton {
                                        visible: appRow.canForceClose && Boolean(page.screenDetail.showFullControls)
                                        text: qsTr("Force close")
                                        variant: Kit.DishButton.Destructive
                                        size: Kit.DishButton.Small
                                        onClicked: {
                                            page.pendingForceCloseAppId = String(appRow.modelData.id || "");
                                            page.pendingForceCloseAppName = appRow.appName;
                                            forceCloseAppConfirm.open();
                                        }
                                    }

                                    Kit.DishButton {
                                        visible: appRow.canClose && !appRow.canForceClose
                                                 && Boolean(page.screenDetail.showFullControls)
                                        text: qsTr("Close")
                                        variant: Kit.DishButton.Outline
                                        size: Kit.DishButton.Small
                                        onClicked: {
                                            page.pendingCloseAppId = String(appRow.modelData.id || "");
                                            page.pendingCloseAppName = appRow.appName;
                                            page.pendingCloseAppSelected = appRow.isSelected;
                                            closeAppConfirm.open();
                                        }
                                    }

                                    Kit.DishButton {
                                        text: appRow.isSelected && page.primaryCtaToken === "returnToStream"
                                              ? qsTr("Return to stream")
                                              : (page.primaryCtaToken === "joinStream"
                                                 ? qsTr("Join stream")
                                                 : (page.primaryCtaToken === "startNewScreen"
                                                    ? qsTr("Start new screen")
                                                    : qsTr("Play")))
                                        variant: appRow.isSelected ? Kit.DishButton.Outline : Kit.DishButton.Primary
                                        size: Kit.DishButton.Small
                                        onClicked: page.launchOrJoinApp(String(appRow.modelData.id || ""))
                                    }
                                }
                            }
                        }
                    }

                    // 3. Show on picker (polls Cast targets every 2 s ONLY while open)
                    ColumnLayout {
                        visible: Boolean(page.screenDetail.showFullControls)
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Show on")
                                    font.pixelSize: Tokens.textDetail
                                    color: Theme.muted
                                }

                                Label {
                                    text: page.showOnCurrentLabel()
                                    font.pixelSize: Tokens.textBody
                                    font.weight: Font.DemiBold
                                    color: Theme.onSurface
                                }
                            }

                            Kit.DishButton {
                                text: page.showOnPickerOpen ? qsTr("Close") : qsTr("Show on")
                                variant: Kit.DishButton.Outline
                                size: Kit.DishButton.Small
                                onClicked: page.showOnPickerOpen = !page.showOnPickerOpen
                            }
                        }

                        ColumnLayout {
                            visible: page.showOnPickerOpen
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Kit.SelectRow {
                                Layout.fillWidth: true
                                title: qsTr("Off")
                                selected: String(page.screenDetail.videoOn || "none") === "none"
                                onPicked: {
                                    App.play.stopScreenPicture(page.pcId);
                                    page.showOnPickerOpen = false;
                                }
                            }

                            Kit.SelectRow {
                                Layout.fillWidth: true
                                title: qsTr("This PC")
                                glyph: "app-desktop"
                                selected: String(page.screenDetail.videoOn || "none") === "self"
                                onPicked: {
                                    page.launchOrJoinApp("");
                                    page.showOnPickerOpen = false;
                                }
                            }

                            Kit.SelectRow {
                                visible: String(page.screenDetail.videoOn || "none") === "other"
                                Layout.fillWidth: true
                                title: qsTr("On another device")
                                selected: true
                                enabled: false
                            }

                            Repeater {
                                model: page.screenDetail.castTargets || []

                                delegate: Kit.SelectRow {
                                    id: castRow
                                    required property var modelData
                                    Layout.fillWidth: true
                                    title: String(castRow.modelData.name || "")
                                    subtitle: String(castRow.modelData.model || "")
                                    glyph: "tv"
                                    selected: String(page.screenDetail.videoOn || "none") === "cast"
                                              && String(page.screenDetail.castTargetId || "") === String(castRow.modelData.id || "")
                                    onPicked: {
                                        App.play.showScreenOnCast(page.pcId, String(castRow.modelData.id || ""));
                                        page.showOnPickerOpen = false;
                                    }
                                }
                            }

                            Kit.LoadingSpinner {
                                visible: Boolean(page.screenDetail.castSearching)
                                text: qsTr("Looking for TVs…")
                                Layout.fillWidth: true
                            }

                            Label {
                                visible: !Boolean(page.screenDetail.castSearching)
                                         && (page.screenDetail.castTargets || []).length === 0
                                text: qsTr("No TVs found")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.muted
                                Layout.fillWidth: true
                            }
                        }
                    }

                    // 4. Sound picker
                    ColumnLayout {
                        visible: Boolean(page.screenDetail.showFullControls)
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Label {
                            text: qsTr("Sound")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                            Layout.fillWidth: true
                        }

                        ColumnLayout {
                            visible: !Boolean(page.screenDetail.hostSoundSupported)
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                text: qsTr("Sound not supported")
                                font.pixelSize: Tokens.textBody
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                                Layout.fillWidth: true
                            }

                            Label {
                                text: qsTr("Open Settings in Satellite on the PC to see why.")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.mutedStrong
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }

                        ColumnLayout {
                            visible: Boolean(page.screenDetail.hostSoundSupported)
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Kit.SelectRow {
                                Layout.fillWidth: true
                                title: qsTr("With the screen")
                                glyph: "sound"
                                selected: String(page.screenDetail.audioRoute || "picture") === "picture"
                                onPicked: App.play.setScreenSoundWithScreen(page.pcId)
                            }

                            Kit.SelectRow {
                                visible: String(page.screenDetail.videoOn || "none") !== "self"
                                Layout.fillWidth: true
                                title: qsTr("This PC")
                                glyph: "sound-here"
                                selected: String(page.screenDetail.audioRoute || "") === "device"
                                          && String(page.screenDetail.audioOn || "") === "self"
                                onPicked: App.play.setScreenSoundHere(page.pcId, true)
                            }

                            Kit.SelectRow {
                                visible: String(page.screenDetail.audioOn || "none") === "other"
                                         && String(page.screenDetail.audioRoute || "") === "device"
                                Layout.fillWidth: true
                                title: qsTr("On another device")
                                selected: true
                                enabled: false
                            }

                            Kit.SelectRow {
                                visible: String(page.screenDetail.videoOn || "none") !== "none"
                                         || String(page.screenDetail.audioOn || "none") !== "none"
                                Layout.fillWidth: true
                                title: qsTr("Off")
                                glyph: "sound-off"
                                selected: String(page.screenDetail.audioRoute || "") === "none"
                                onPicked: App.play.setScreenSoundOff(page.pcId)
                            }
                        }
                    }

                    // 5. Host pipeline (D-95, read-only; omitted on older Satellites)
                    ColumnLayout {
                        visible: Boolean(page.screenDetail.showFullControls)
                                 && Boolean(page.screenDetail.hostPipelineVisible)
                                 && page.hostPipelineSummary().length > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s1

                        Label {
                            text: qsTr("Host pipeline")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                            Layout.fillWidth: true
                        }

                        Label {
                            text: page.hostPipelineSummary()
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                        Label {
                            visible: Boolean(page.screenDetail.hostPipelineSoftwareEncoder)
                            text: qsTr("Using software encoding on the PC.")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    // 6. Picture live tabular figures (shown while displaying here)
                    ColumnLayout {
                        visible: Boolean(page.screenDetail.showFullControls)
                                 && Boolean(page.screenDetail.showingHere)
                                 && String(page.screenDetail.pictureFigures || "").length > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s1

                        Label {
                            text: qsTr("Picture")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                            Layout.fillWidth: true
                        }

                        Label {
                            text: String(page.screenDetail.pictureFigures || "")
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            Layout.fillWidth: true
                        }
                    }
                }
            }
        }

        // ── Controller slots (adaptive SlotMeter + bound local controllers + "elsewhere") ──
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader {
                    glyph: "pad"
                    label: qsTr("Controller slots")
                }

                Item { Layout.fillWidth: true }

                Kit.DishButton {
                    text: qsTr("+ Bind a controller")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: page.openBindControllerForPc()
                }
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
                                    page.shellApi.openBindingEditor(boundRow.slotId, page.pcId);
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
                        text: qsTr("All apps")
                        variant: Kit.DishButton.Outline
                        size: Kit.DishButton.Small
                        onClicked: {
                            if (page.shellApi)
                                page.shellApi.openAppLibrary(page.pcId, page.pcLabel);
                        }
                    }
                    Kit.DishButton {
                        text: qsTr("Refresh apps")
                        variant: Kit.DishButton.Outline
                        size: Kit.DishButton.Small
                        onClicked: App.connections.refreshMoonlightApps(page.pcId)
                    }
                    Kit.DishButton {
                        visible: String(page.detail.moonlightRunningApp || "").length > 0
                        text: qsTr("Quit app")
                        variant: Kit.DishButton.Destructive
                        size: Kit.DishButton.Small
                        onClicked: App.connections.quitMoonlightApp(page.pcId)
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
                        delegate: RowLayout {
                            id: appOptRow
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.RowButton {
                                Layout.fillWidth: true
                                title: String(appOptRow.modelData.title || "")
                                subtitle: String(appOptRow.modelData.title || "") === String(page.detail.moonlightAppName || "")
                                          ? qsTr("Selected") : qsTr("Use for new sessions")
                                onClicked: App.connections.setMoonlightApp(page.pcId, String(appOptRow.modelData.id || ""),
                                                               String(appOptRow.modelData.title || ""))
                            }

                            Kit.DishButton {
                                text: qsTr("Play")
                                variant: Kit.DishButton.Primary
                                size: Kit.DishButton.Small
                                onClicked: App.play.playScreenApp(page.pcId, String(appOptRow.modelData.id || ""))
                            }
                        }
                    }

                    Label {
                        visible: page.moonlightAppsList.length === 0
                        text: qsTr("Refresh to load apps from this PC.")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.muted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ── Stream quality (D-103 per-PC sparse overrides) ──────────────────
        ColumnLayout {
            visible: Boolean(page.detail.paired) || Boolean(page.detail.remembered)
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                label: qsTr("Stream quality")
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: StreamSettingsEditor {
                    id: perPcStreamEditor
                    objectName: "perPcStreamSettingsEditor"
                    tier: "pc"
                    isMoonlight: page.isMoonlight
                    compact: bodyColumn.width < Math.round(520 * Tokens.textScale)
                    settingsMap: page.pcStreamSettings
                    autoDisplaySummary: App.streamSettings.autoDisplaySummary
                    onSaveRequested: function (nextOverrides) {
                        App.streamSettings.savePerPcStreamSettings(page.pcId, nextOverrides);
                    }
                    onResetRequested: App.streamSettings.resetPerPcStreamSettings(page.pcId)
                }
            }
        }

        // ── Live connection telemetry (visible when live) ───────────────────
        ColumnLayout {
            visible: page.isLive
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                label: qsTr("Live telemetry")
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: GridLayout {
                    columns: bodyColumn.width < Math.round(520 * Tokens.textScale) ? 1 : 2
                    columnSpacing: Tokens.s6
                    rowSpacing: Tokens.s4

                    ColumnLayout {
                        visible: !page.isMoonlight
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Round-trip latency")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                        }
                        Label {
                            text: page.rttSummaryText()
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    ColumnLayout {
                        visible: !page.isMoonlight
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Protocol & driver")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                        }
                        Label {
                            text: qsTr("v%1 · %2")
                                  .arg(Number(page.telemetry.settledProtocol || page.detail.settledProtocol || 0))
                                  .arg(String(page.telemetry.backendName || page.detail.backendName || qsTr("virtual driver")))
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    ColumnLayout {
                        visible: !page.isMoonlight
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Heartbeat & sync")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                        }
                        Label {
                            text: qsTr("%1 · %2 missed acks")
                                  .arg(page.epochSummaryText())
                                  .arg(Number(page.telemetry.missedAcks || 0))
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    ColumnLayout {
                        visible: !page.isMoonlight
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Packets")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                        }
                        Label {
                            text: qsTr("%1 sent · %2 received")
                                  .arg(Number(page.telemetry.wireSent || 0))
                                  .arg(Number(page.telemetry.wireRecv || 0))
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    ColumnLayout {
                        visible: page.isMoonlight
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Session")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                        }
                        Label {
                            text: String(page.telemetry.appVersion || "").length > 0
                                  ? qsTr("Moonlight · Host %1").arg(String(page.telemetry.appVersion))
                                  : qsTr("Moonlight · Streaming")
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    ColumnLayout {
                        visible: page.isMoonlight
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Active pads")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.muted
                        }
                        Label {
                            text: qsTr("%1 of %2")
                                  .arg(Number(page.telemetry.boundSlots || page.detail.ownSlots || 0))
                                  .arg(Number(page.telemetry.maxControllers || 4))
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }
                }
            }
        }

        // ── Danger zone: Forget PC (D-71 named confirmation) ────────────────
        RowLayout {
            visible: Boolean(page.detail.remembered) || Boolean(page.detail.paired)
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Kit.DishButton {
                text: qsTr("Forget %1").arg(page.pcLabel)
                variant: Kit.DishButton.Destructive
                onClicked: forgetConfirm.open()
            }
        }
    }

    Kit.ContentDialog {
        id: editAddressDialog
        eyebrow: qsTr("Edit address")
        heading: qsTr("Update address for %1").arg(page.pcLabel)
        acceptText: App.connections.editAddressBusy ? qsTr("Looking up…") : qsTr("Save")
        rejectText: qsTr("Cancel")
        acceptEnabled: !App.connections.editAddressBusy && editAddressField.text.trim().length > 0
        onAccepted: page.submitEditAddress()
        onRejected: { App.connections.cancelEditConnectionAddress(); editAddressDialog.close(); }

        body: [
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2
                Label {
                    text: qsTr("Address or hostname")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.mutedStrong
                    Layout.fillWidth: true
                }
                Kit.KitTextField {
                    id: editAddressField
                    Layout.fillWidth: true
                    enabled: !App.connections.editAddressBusy
                    placeholderText: page.isMoonlight ? "192.168.1.20" : "192.168.1.50"
                    onTextChanged: page.editAddressError = ""
                    onAccepted: page.submitEditAddress()
                }
            },
            ColumnLayout {
                visible: !page.isMoonlight
                Layout.fillWidth: true
                spacing: Tokens.s2
                Label {
                    text: qsTr("UDP streaming port")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.mutedStrong
                    Layout.fillWidth: true
                }
                Kit.KitTextField {
                    id: editUdpPortField
                    Layout.fillWidth: true
                    placeholderText: "9876"
                    onTextChanged: page.editAddressError = ""
                    onAccepted: page.submitEditAddress()
                }
            },
            Label {
                visible: App.connections.editAddressBusy || page.editAddressError.length > 0
                text: App.connections.editAddressBusy ? qsTr("Looking up address…") : page.editAddressError
                font.pixelSize: Tokens.textDetail
                color: App.connections.editAddressBusy ? Theme.mutedStrong : Theme.error
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        ]
    }

    MultiStreamJoinDialog {
        id: pcDetailMultiStreamJoinDialog
        objectName: "pcDetailMultiStreamJoinDialog"
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        readonly property int viewerCount: Math.max(
            1, Number(page.multiStreamInfo.activeViewerCount
                      || page.multiStreamInfo.activeStreams || 1))
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(page.pendingCloseAppName)
        bodyText: closeAppConfirm.viewerCount > 1
            ? qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.",
                   "", closeAppConfirm.viewerCount).arg(page.pendingCloseAppName)
            : (page.pendingCloseAppSelected
               ? qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
                 + "\n\n"
                 + qsTr("The picture stops on every device when it has closed.")
               : qsTr("Closes %1 for %n viewer. Unsaved progress may be lost.",
                      "", 1).arg(page.pendingCloseAppName))
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (page.pcId.length > 0 && page.pendingCloseAppId.length > 0)
                App.play.closeScreenApp(page.pcId, page.pendingCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseAppConfirm
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(page.pendingForceCloseAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(page.pendingForceCloseAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseAppConfirm.close();
            if (page.pcId.length > 0 && page.pendingForceCloseAppId.length > 0)
                App.play.closeScreenApp(page.pcId, page.pendingForceCloseAppId, true);
        }
    }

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
                App.connections.forgetMoonlightHost(page.pcId);
            else
                App.connections.forgetConnection(page.pcId);
            if (page.shellStack && page.shellStack.depth > 1)
                page.shellStack.pop();
        }
    }
}
