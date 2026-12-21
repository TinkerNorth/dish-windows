// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Connections - Dish 1.0 unified host management surface (D-84.4).
// Page chrome owns the single Custom connection + Scan again bar; Paired and
// Found on network group unified Satellite and Moonlight PcCards; zero state
// renders directly on Theme.background without fake outer cards or duplicate bars.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: qsTr("Connections")

    readonly property int pairedCount: App.connectionModel.count + pairedMoonlightModel.count
    readonly property int foundCount: discoveredSatelliteModel.count + discoveredMoonlightModel.count
    readonly property int totalPcCount: page.pairedCount + page.foundCount

    readonly property string headerTitle: qsTr("Connections")
    readonly property string headerSub: page.pairedCount === 0
        ? (page.discoveryLive
           ? qsTr("Searching…")
           : qsTr("%n found", "", page.foundCount))
        : qsTr("%n online", "", App.onlineCount) + " · "
          + qsTr("%n paired", "", page.pairedCount)
    readonly property string headerDot: page.pairedCount === 0 ? "muted"
                                        : App.onlineCount > 0 ? "success" : "warning"

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"

    property var hostShellApi: null
    readonly property var shellStack: StackView.view
    readonly property var shellApi: hostShellApi ? hostShellApi : (shellStack ? shellStack.shellApi : null)
    readonly property bool needsPriorityDiscovery: true
    readonly property bool discoveryLive:
        App.discoveryActive || App.scanning || App.moonlightScanActive

    property string pendingForgetPcId: ""
    property string pendingForgetPcLabel: ""
    property bool pendingForgetIsMoonlight: false
    property string pendingForgetBody: ""

    function applyPendingCustomPrefill() {
        if (!page.shellApi || typeof page.shellApi.consumeCustomPrefill !== "function")
            return;
        const prefill = page.shellApi.consumeCustomPrefill();
        if (prefill)
            customConnectionDialog.openPrefilled(
                prefill.transport, prefill.address, prefill.name, Number(prefill.udpPort || 0));
    }

    function openForgetConfirm(pcId, pcLabel, isMoonlight) {
        page.pendingForgetPcId = pcId;
        page.pendingForgetPcLabel = pcLabel;
        page.pendingForgetIsMoonlight = isMoonlight;
        const d = App.pcDetail(pcId);
        const boundList = d && d.boundControllers ? d.boundControllers : [];
        if (boundList.length === 0) {
            page.pendingForgetBody = qsTr("Remove %1 from Dish? You will need to pair again to reconnect.")
                .arg(pcLabel);
        } else {
            const names = [];
            for (let i = 0; i < boundList.length; ++i)
                names.push(String(boundList[i].name || ""));
            page.pendingForgetBody = qsTr("Remove %1 from Dish? This will unbind: %2.")
                .arg(pcLabel).arg(names.join(", "));
        }
        forgetConfirm.open();
    }

    function pcContextMenu(pc, paired, canOpenDetail) {
        const isMoonlight = String(pc.kind || "satellite") === "moonlight";
        const st = String(pc.linkState || "");
        const mSt = String(pc.moonlightSessionState || "");
        const isPairing = st === "pairing" || mSt === "pairingPin";
        const isConnecting = !Boolean(pc.liveLink) && !isPairing
            && (st === "connecting" || st === "launching"
                || (isMoonlight && (mSt === "joining" || mSt === "appsLoading")));
        const needsPairing = st === "stale"
            || (isMoonlight && (mSt === "trustLost" || mSt === "notPaired"));
        const raw = App.pcContextMenuItems(
            paired, Boolean(pc.liveLink), isConnecting, isPairing,
            needsPairing, Boolean(pc.serverBusy), isMoonlight, canOpenDetail);
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTr("Open");
            else if (id === "connect") label = qsTr("Connect");
            else if (id === "disconnect") label = qsTr("Disconnect");
            else if (id === "cancel") label = qsTr("Cancel");
            else if (id === "retry") label = qsTr("Retry");
            else if (id === "pair") label = qsTr("Pair");
            else if (id === "pairAgain") label = qsTr("Pair again");
            else if (id === "forget") label = qsTr("Forget");
            if (label.length > 0) {
                out.push({ id: id, label: label, group: Number(raw[i].group || 0),
                           destructive: Boolean(raw[i].destructive) });
            }
        }
        return out;
    }

    function runPcContextAction(pc, actionId) {
        const pcId = String(pc.id || "");
        const pcLabel = String(pc.label || "");
        const isMoonlight = String(pc.kind || "satellite") === "moonlight";
        const isPairing = String(pc.linkState || "") === "pairing"
            || String(pc.moonlightSessionState || "") === "pairingPin";
        if (actionId === "open") {
            if (page.shellApi)
                page.shellApi.openPcDetail(pcId, pcLabel);
        } else if (actionId === "connect" || actionId === "retry") {
            if (isMoonlight)
                App.connectMoonlightHost(pcId, "");
            else
                App.reconnectConnection(pcId);
        } else if (actionId === "disconnect") {
            if (isMoonlight)
                App.disconnectMoonlightHost(pcId);
            else
                App.disconnectConnection(pcId);
        } else if (actionId === "cancel") {
            if (isMoonlight) {
                if (isPairing)
                    App.cancelMoonlightPairing(pcId);
                else
                    App.disconnectMoonlightHost(pcId);
            } else {
                App.disconnectConnection(pcId);
            }
        } else if (actionId === "pair" || actionId === "pairAgain") {
            if (isMoonlight)
                moonlightPairDialog.openFor(pcId, pcLabel);
            else
                pairDialog.openFor(pcId, pcLabel);
        } else if (actionId === "forget") {
            page.openForgetConfirm(pcId, pcLabel, isMoonlight);
        }
    }

    // In-place synced ListModels keep PC cards stable across telemetry and
    // foreground discovery sweeps (D-82 + D-84.4).
    ListModel { id: pairedMoonlightModel }
    ListModel { id: discoveredSatelliteModel }
    ListModel { id: discoveredMoonlightModel }

    function syncListModel(listModel, details, idKey) {
        const nextIds = {};
        for (let i = 0; i < details.length; ++i)
            nextIds[details[i][idKey]] = true;

        for (let r = listModel.count - 1; r >= 0; --r) {
            if (!nextIds[listModel.get(r)[idKey]])
                listModel.remove(r);
        }
        for (let i = 0; i < details.length; ++i) {
            const row = details[i];
            if (i >= listModel.count || listModel.get(i)[idKey] !== row[idKey]) {
                let existing = -1;
                for (let j = i + 1; j < listModel.count; ++j) {
                    if (listModel.get(j)[idKey] === row[idKey]) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    listModel.move(existing, i, 1);
                } else {
                    listModel.insert(i, row);
                    continue;
                }
            }
            const cur = listModel.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    listModel.setProperty(i, k, row[k]);
            }
        }
    }

    function syncMoonlightPcs() {
        const raw = App.moonlightHosts();
        const pairedDetails = [];
        const foundDetails = [];
        for (let i = 0; i < raw.length; ++i) {
            const pcId = String(raw[i].id || "");
            if (pcId.length === 0)
                continue;
            const d = App.pcDetail(pcId);
            const entry = {
                pcId: pcId,
                kind: "moonlight",
                paired: Boolean(raw[i].paired),
                label: String(d.label || raw[i].name || raw[i].ip || ""),
                ip: String(d.ip || raw[i].ip || ""),
                linkState: String(d.linkState || raw[i].phase || "idle"),
                liveLink: Boolean(d.liveLink),
                latencyText: String(d.latencyText || ""),
                compat: String(d.compat || "current"),
                mouseControlStatus: String(d.mouseControlStatus || "notSupported"),
                pointerRefused: Boolean(d.pointerRefused),
                serverBusy: Boolean(d.serverBusy),
                backendAvailable: d.backendAvailable !== false,
                lastCloseReason: Number(d.lastCloseReason !== undefined ? d.lastCloseReason : -1),
                ownSlots: Number(d.ownSlots || 0),
                otherSlots: Number(d.otherSlots || 0),
                maxControllers: Number(d.maxControllers || 4),
                moonlightSessionState: String(d.moonlightSessionState || "")
            };
            if (entry.paired)
                pairedDetails.push(entry);
            else
                foundDetails.push(entry);
        }
        page.syncListModel(pairedMoonlightModel, pairedDetails, "pcId");
        page.syncListModel(discoveredMoonlightModel, foundDetails, "pcId");
    }

    function syncDiscoveredSatellites() {
        const raw = App.discoveredServers;
        const details = [];
        for (let i = 0; i < raw.length; ++i) {
            const satId = String(raw[i].id || "");
            if (satId.length === 0)
                continue;
            const rawName = String(raw[i].name || "");
            const rawIp = String(raw[i].ip || "");
            details.push({
                satId: satId,
                label: rawName.length > 0 ? rawName : rawIp,
                ip: rawIp
            });
        }
        page.syncListModel(discoveredSatelliteModel, details, "satId");
    }

    onVisibleChanged: {
        if (page.visible)
            page.applyPendingCustomPrefill();
    }

    Component.onCompleted: {
        page.syncMoonlightPcs();
        page.syncDiscoveredSatellites();
        if (!App.scanning)
            App.startDiscovery();
        if (!App.moonlightScanActive)
            App.startMoonlightDiscovery();
        page.applyPendingCustomPrefill();
    }

    Connections {
        target: App
        function onStateChanged() {
            page.syncMoonlightPcs();
            const isActive = page.StackView.view
                             ? page.StackView.status === StackView.Active
                             : page.visible;
            if (isActive && App.pairingActive && !pairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                pairDialog.openFor(id, name);
            }
        }
        function onMoonlightHostsChanged() { page.syncMoonlightPcs(); }
        function onDiscoveredChanged() { page.syncDiscoveredSatellites(); }
    }

    function pcStatusToken(pc) {
        const kind = String(pc.kind || "satellite");
        const st = String(pc.linkState || "");
        const mSt = String(pc.moonlightSessionState || "");
        if (kind === "moonlight") {
            if (pc.liveLink || mSt === "live")
                return "streaming";
            if (st === "connecting" || st === "launching" || st === "pairing"
                || mSt === "joining" || mSt === "appsLoading" || mSt === "pairingPin")
                return "connecting";
            if (mSt === "trustLost" || mSt === "hostReplaced" || mSt === "pairingRefused"
                || mSt === "refused" || mSt === "setupFailed" || mSt === "endedByHost")
                return "error";
            if (mSt === "dropped" || mSt === "busyOther" || mSt === "hostFull")
                return "warning";
            return "ready";
        }
        if (pc.serverBusy)
            return "warning";
        if (st === "connected") {
            if (pc.backendAvailable === false)
                return "warning";
            return Number(pc.ownSlots || 0) > 0 ? "streaming" : "live";
        }
        if (st === "connecting")
            return "connecting";
        if (st === "unstable" || (pc.liveLink === true && pc.backendAvailable === false))
            return "warning";
        if (st === "stale")
            return "error";
        return "ready";
    }

    function pcStatusLabel(pc) {
        const kind = String(pc.kind || "satellite");
        const st = String(pc.linkState || "");
        const mSt = String(pc.moonlightSessionState || "");
        const closeReason = Number(pc.lastCloseReason !== undefined ? pc.lastCloseReason : -1);
        if (kind === "moonlight") {
            if (pc.liveLink || mSt === "live")
                return qsTr("Streaming");
            if (mSt === "endedByHost")
                return qsTr("Another device took over");
            if (mSt === "busyOther")
                return qsTr("PC is busy");
            if (mSt === "trustLost" || mSt === "notPaired")
                return qsTr("Needs pairing");
            if (st === "pairing" || mSt === "pairingPin")
                return qsTr("Pairing…");
            if (st === "connecting" || st === "launching"
                || mSt === "joining" || mSt === "appsLoading")
                return qsTr("Connecting…");
            if (mSt === "dropped")
                return qsTr("Connection lost");
            return qsTr("Ready");
        }
        if (pc.serverBusy)
            return qsTr("PC is busy");
        if (st === "connected") {
            if (pc.backendAvailable === false)
                return qsTr("Virtual controller driver unavailable");
            return Number(pc.ownSlots || 0) > 0 ? qsTr("Streaming") : qsTr("Connected");
        }
        if (st === "connecting")
            return qsTr("Connecting…");
        if (st === "unstable")
            return qsTr("Connection unstable");
        if (st === "stale")
            return closeReason === 3 ? qsTr("The PC forgot this device") : qsTr("Needs pairing");
        if (closeReason === 0)
            return qsTr("Satellite stopped");
        if (closeReason === 1)
            return qsTr("Disconnected on the PC");
        if (closeReason === 2)
            return qsTr("Replaced by a newer session");
        return qsTr("Offline");
    }

    function pcNoteText(pc) {
        if (pc.pointerRefused === true)
            return qsTr("Pointer input blocked by elevated window");
        const mouse = String(pc.mouseControlStatus || "unknown");
        if (pc.liveLink && mouse === "disabledByHost")
            return qsTr("Mouse control is off on this PC");
        if (pc.liveLink && mouse === "notSupported" && String(pc.kind) === "satellite")
            return qsTr("Mouse control not supported");
        if (String(pc.compat) === "satelliteUpdateAvailable")
            return qsTr("Satellite update available");
        if (String(pc.compat) === "satelliteUpdateRequired")
            return qsTr("Update Satellite to connect");
        if (String(pc.compat) === "dishUpdateRequired")
            return qsTr("Update Dish to connect");
        return "";
    }

    function pcPrimaryActionLabel(pc) {
        const st = String(pc.linkState || "");
        const mSt = String(pc.moonlightSessionState || "");
        if (pc.liveLink)
            return qsTr("Disconnect");
        if (st === "connecting" || st === "launching" || st === "pairing"
                || (String(pc.kind) === "moonlight"
                    && (mSt === "joining" || mSt === "appsLoading" || mSt === "pairingPin")))
            return qsTr("Cancel");
        if (st === "stale"
                || (String(pc.kind) === "moonlight" && (mSt === "trustLost" || mSt === "notPaired")))
            return qsTr("Pair again");
        if (pc.serverBusy)
            return qsTr("Retry");
        return qsTr("Connect");
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxGrid, parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        // ── Single page action bar (OUTSIDE cards across all states) ─────────
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Item { Layout.fillWidth: true }

            Flow {
                Layout.maximumWidth: bodyColumn.width
                spacing: Tokens.s3

                Kit.DishButton {
                    text: qsTr("Custom connection")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: customConnectionDialog.openFor("satellite")
                }
                Kit.DishButton {
                    text: qsTr("Scan again")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    enabled: !(App.scanning || App.moonlightScanActive)
                    onClicked: App.rescanAll()
                }
            }
        }

        // ── Unboxed zero-state discovery canvas (0 paired & 0 found) ─────────
        ColumnLayout {
            visible: page.pairedCount === 0 && page.foundCount === 0
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s10
            Layout.bottomMargin: Tokens.s10
            Layout.maximumWidth: Math.min(Tokens.contentMaxReading, bodyColumn.width)
            spacing: Tokens.s4

            Kit.BrandGlyph {
                glyph: page.discoveryLive ? "satellite-broadcasting" : "satellite-off"
                Layout.preferredWidth: Tokens.glyphXl
                Layout.preferredHeight: Tokens.glyphXl
                Layout.alignment: Qt.AlignHCenter
            }

            Kit.DishProgressBar {
                visible: page.discoveryLive
                indeterminate: true
                Layout.preferredWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                Layout.alignment: Qt.AlignHCenter
            }

            Label {
                text: page.discoveryLive
                      ? qsTr("Looking for PCs on your network…")
                      : qsTr("No PCs found yet")
                color: Theme.onSurface
                font.pixelSize: Tokens.textTitle
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Label {
                text: page.discoveryLive
                      ? qsTr("Scanning your network for Satellite PCs and Moonlight hosts.")
                      : qsTr("Install Satellite on a PC on the same network, or use Custom connection above.")
                color: Theme.mutedStrong
                font.pixelSize: Tokens.textBody
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Kit.DishButton {
                text: qsTr("Get Satellite")
                variant: Kit.DishButton.Outline
                Layout.alignment: Qt.AlignHCenter
                onClicked: App.openExternalUrl(page.satelliteUrl)
            }
        }

        // ── Paired PCs (unified Satellite + Moonlight) ───────────────────────
        ColumnLayout {
            visible: page.pairedCount > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Kit.Eyebrow {
                    mutedTone: true
                    text: qsTr("Paired")
                }
                Item { Layout.fillWidth: true }
                Kit.LiveStat {
                    text: qsTr("%n paired", "", page.pairedCount)
                }
            }

            Kit.CardGrid {
                id: pairedFlow
                Layout.fillWidth: true
                spacing: Tokens.cardGap

                Repeater {
                    model: App.connectionModel

                    delegate: Item {
                        id: satCell
                        width: satCard.width
                        height: satCard.height

                        required property string connectionId
                        required property string label
                        required property string ip
                        required property string linkState
                        required property bool liveLink
                        required property string latencyText
                        required property string compat
                        required property int maxControllers
                        required property int ownSlots
                        required property int otherSlots
                        required property string mouseControlStatus
                        required property bool pointerRefused
                        required property bool serverBusy
                        required property bool backendAvailable
                        required property int lastCloseReason

                        readonly property bool isConnecting: !satCell.liveLink
                                                           && satCell.linkState === "connecting"

                        readonly property var pcModelData: ({
                            id: satCell.connectionId,
                            kind: "satellite",
                            label: satCell.label,
                            ip: satCell.ip,
                            linkState: satCell.linkState,
                            liveLink: satCell.liveLink,
                            compat: satCell.compat,
                            maxControllers: satCell.maxControllers,
                            ownSlots: satCell.ownSlots,
                            otherSlots: satCell.otherSlots,
                            mouseControlStatus: satCell.mouseControlStatus,
                            pointerRefused: satCell.pointerRefused,
                            serverBusy: satCell.serverBusy,
                            backendAvailable: satCell.backendAvailable,
                            lastCloseReason: satCell.lastCloseReason,
                            moonlightSessionState: ""
                        })

                        Kit.PcCard {
                            id: satCard
                            width: pairedFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pairedFlow.width)
                                   : Tokens.cardWidth
                            label: satCell.label
                            kindBadge: qsTr("Satellite")
                            metaText: satCell.latencyText.length > 0 ? satCell.latencyText : satCell.ip
                            statusToken: page.pcStatusToken(satCell.pcModelData)
                            statusLabel: page.pcStatusLabel(satCell.pcModelData)
                            noteText: page.pcNoteText(satCell.pcModelData)
                            noteIsWarning: satCell.pointerRefused
                                           || satCell.mouseControlStatus === "disabledByHost"
                            ownSlots: satCell.ownSlots
                            otherSlots: satCell.otherSlots
                            maxControllers: satCell.maxControllers
                            showSlotMeter: true
                            primaryActionLabel: page.pcPrimaryActionLabel(satCell.pcModelData)
                            primaryEmphasized: !satCell.liveLink && !satCell.isConnecting
                            secondaryActionLabel: ""
                            contextMenuItemsProvider: function () {
                                return page.pcContextMenu(satCell.pcModelData, true, true);
                            }

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(satCell.connectionId, satCell.label);
                            }
                            onPrimaryActionRequested: {
                                if (satCell.liveLink || satCell.isConnecting) {
                                    App.disconnectConnection(satCell.connectionId);
                                    return;
                                }
                                if (satCell.linkState === "stale") {
                                    pairDialog.openFor(satCell.connectionId, satCell.label);
                                    return;
                                }
                                App.reconnectConnection(satCell.connectionId);
                            }
                            onContextActionTriggered: function (actionId) {
                                page.runPcContextAction(satCell.pcModelData, actionId);
                            }
                        }
                    }
                }

                Repeater {
                    model: pairedMoonlightModel

                    delegate: Item {
                        id: moonCell
                        width: moonCard.width
                        height: moonCard.height

                        required property string pcId
                        required property string kind
                        required property string label
                        required property string ip
                        required property string linkState
                        required property bool liveLink
                        required property string latencyText
                        required property string compat
                        required property string mouseControlStatus
                        required property bool pointerRefused
                        required property bool serverBusy
                        required property bool backendAvailable
                        required property int lastCloseReason
                        required property int ownSlots
                        required property int otherSlots
                        required property int maxControllers
                        required property string moonlightSessionState

                        readonly property bool isConnecting: !moonCell.liveLink
                                                           && (moonCell.linkState === "connecting"
                                                               || moonCell.linkState === "launching"
                                                               || moonCell.linkState === "pairing"
                                                               || moonCell.moonlightSessionState === "joining"
                                                               || moonCell.moonlightSessionState === "appsLoading"
                                                               || moonCell.moonlightSessionState === "pairingPin")

                        readonly property var pcModelData: ({
                            id: moonCell.pcId,
                            kind: moonCell.kind,
                            label: moonCell.label,
                            ip: moonCell.ip,
                            linkState: moonCell.linkState,
                            liveLink: moonCell.liveLink,
                            compat: moonCell.compat,
                            mouseControlStatus: moonCell.mouseControlStatus,
                            pointerRefused: moonCell.pointerRefused,
                            serverBusy: moonCell.serverBusy,
                            backendAvailable: moonCell.backendAvailable,
                            lastCloseReason: moonCell.lastCloseReason,
                            ownSlots: moonCell.ownSlots,
                            otherSlots: moonCell.otherSlots,
                            maxControllers: moonCell.maxControllers,
                            moonlightSessionState: moonCell.moonlightSessionState
                        })

                        Kit.PcCard {
                            id: moonCard
                            width: pairedFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pairedFlow.width)
                                   : Tokens.cardWidth
                            label: moonCell.label
                            kindBadge: qsTr("Moonlight")
                            metaText: moonCell.ip
                            statusToken: page.pcStatusToken(moonCell.pcModelData)
                            statusLabel: page.pcStatusLabel(moonCell.pcModelData)
                            noteText: page.pcNoteText(moonCell.pcModelData)
                            noteIsWarning: moonCell.pointerRefused
                                           || moonCell.mouseControlStatus === "disabledByHost"
                            ownSlots: moonCell.ownSlots
                            otherSlots: moonCell.otherSlots
                            maxControllers: moonCell.maxControllers
                            showSlotMeter: true
                            primaryActionLabel: page.pcPrimaryActionLabel(moonCell.pcModelData)
                            primaryEmphasized: !moonCell.liveLink && !moonCell.isConnecting
                            secondaryActionLabel: ""
                            contextMenuItemsProvider: function () {
                                return page.pcContextMenu(moonCell.pcModelData, true, true);
                            }

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(moonCell.pcId, moonCell.label);
                            }
                            onPrimaryActionRequested: {
                                if (moonCell.liveLink) {
                                    App.disconnectMoonlightHost(moonCell.pcId);
                                    return;
                                }
                                if (moonCell.isConnecting) {
                                    if (moonCell.linkState === "pairing"
                                            || moonCell.moonlightSessionState === "pairingPin")
                                        App.cancelMoonlightPairing(moonCell.pcId);
                                    else
                                        App.disconnectMoonlightHost(moonCell.pcId);
                                    return;
                                }
                                if (moonCell.linkState === "stale"
                                        || moonCell.moonlightSessionState === "trustLost"
                                        || moonCell.moonlightSessionState === "notPaired") {
                                    moonlightPairDialog.openFor(moonCell.pcId, moonCell.label);
                                    return;
                                }
                                App.connectMoonlightHost(moonCell.pcId, "");
                            }
                            onContextActionTriggered: function (actionId) {
                                page.runPcContextAction(moonCell.pcModelData, actionId);
                            }
                        }
                    }
                }
            }
        }

        // ── Found on network (unified unpaired Satellite + Moonlight) ────────
        ColumnLayout {
            visible: page.pairedCount > 0 || page.foundCount > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Kit.Eyebrow {
                    mutedTone: true
                    text: qsTr("Found on network")
                }
                Item { Layout.fillWidth: true }
                Kit.LiveStat {
                    visible: page.discoveryLive || page.foundCount > 0
                    live: page.discoveryLive
                    text: page.discoveryLive
                          ? qsTr("Searching…")
                          : qsTr("%n found", "", page.foundCount)
                }
            }

            Kit.DishProgressBar {
                visible: page.discoveryLive
                indeterminate: true
                Layout.fillWidth: true
                Layout.maximumWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
            }

            RowLayout {
                visible: page.foundCount === 0 && !page.discoveryLive && page.pairedCount > 0
                Layout.fillWidth: true
                spacing: Tokens.s3

                Label {
                    text: qsTr("No new PCs found")
                    color: Theme.mutedStrong
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Kit.DishButton {
                    text: qsTr("Get Satellite")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: App.openExternalUrl(page.satelliteUrl)
                }
            }

            Kit.CardGrid {
                id: foundFlow
                visible: page.foundCount > 0
                Layout.fillWidth: true
                spacing: Tokens.cardGap

                Repeater {
                    model: discoveredSatelliteModel

                    delegate: Item {
                        id: foundSatCell
                        width: foundSatCard.width
                        height: foundSatCard.height

                        required property string satId
                        required property string label
                        required property string ip

                        Kit.PcCard {
                            id: foundSatCard
                            width: foundFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, foundFlow.width)
                                   : Tokens.cardWidth
                            label: foundSatCell.label
                            kindBadge: qsTr("Satellite")
                            metaText: foundSatCell.ip
                            statusToken: "ready"
                            statusLabel: qsTr("Found")
                            showSlotMeter: false
                            primaryActionLabel: qsTr("Pair")
                            primaryEmphasized: true
                            secondaryActionLabel: ""
                            contextMenuItemsProvider: function () {
                                return page.pcContextMenu({
                                    id: foundSatCell.satId, kind: "satellite", label: foundSatCell.label,
                                    liveLink: false, linkState: "found", serverBusy: false,
                                    moonlightSessionState: ""
                                }, false, false);
                            }

                            onOpenRequested: pairDialog.openFor(foundSatCell.satId, foundSatCell.label)
                            onPrimaryActionRequested: pairDialog.openFor(foundSatCell.satId, foundSatCell.label)
                            onContextActionTriggered: function (actionId) {
                                if (actionId === "pair")
                                    pairDialog.openFor(foundSatCell.satId, foundSatCell.label);
                            }
                        }
                    }
                }

                Repeater {
                    model: discoveredMoonlightModel

                    delegate: Item {
                        id: foundMoonCell
                        width: foundMoonCard.width
                        height: foundMoonCard.height

                        required property string pcId
                        required property string label
                        required property string ip
                        required property string linkState
                        required property string moonlightSessionState

                        readonly property bool pairing: foundMoonCell.linkState === "pairing"
                                                        || foundMoonCell.moonlightSessionState === "pairingPin"

                        Kit.PcCard {
                            id: foundMoonCard
                            width: foundFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, foundFlow.width)
                                   : Tokens.cardWidth
                            label: foundMoonCell.label
                            kindBadge: qsTr("Moonlight")
                            metaText: foundMoonCell.ip
                            statusToken: foundMoonCell.pairing ? "connecting" : "ready"
                            statusLabel: foundMoonCell.pairing ? qsTr("Pairing…") : qsTr("Found")
                            showSlotMeter: false
                            primaryActionLabel: foundMoonCell.pairing ? qsTr("Cancel") : qsTr("Pair")
                            primaryEmphasized: !foundMoonCell.pairing
                            secondaryActionLabel: ""
                            contextMenuItemsProvider: function () {
                                return page.pcContextMenu({
                                    id: foundMoonCell.pcId, kind: "moonlight", label: foundMoonCell.label,
                                    liveLink: false, linkState: foundMoonCell.linkState,
                                    serverBusy: false,
                                    moonlightSessionState: foundMoonCell.moonlightSessionState
                                }, false, true);
                            }

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(foundMoonCell.pcId, foundMoonCell.label);
                            }
                            onPrimaryActionRequested: {
                                if (foundMoonCell.pairing)
                                    App.cancelMoonlightPairing(foundMoonCell.pcId);
                                else
                                    moonlightPairDialog.openFor(foundMoonCell.pcId, foundMoonCell.label);
                            }
                            onContextActionTriggered: function (actionId) {
                                page.runPcContextAction({
                                    id: foundMoonCell.pcId, kind: "moonlight", label: foundMoonCell.label,
                                    liveLink: false, linkState: foundMoonCell.linkState,
                                    moonlightSessionState: foundMoonCell.moonlightSessionState
                                }, actionId);
                            }
                        }
                    }
                }
            }
        }
    }

    footer: Item {
        implicitHeight: telemetryFlow.implicitHeight + Tokens.s8

        Flow {
            id: telemetryFlow
            x: Tokens.pagePadding
            y: Tokens.s0
            width: Math.min(Tokens.contentMaxGrid,
                            Math.max(0, (parent ? parent.width : 0) - 2 * Tokens.pagePadding))
            spacing: Tokens.s6

            Kit.LiveStat {
                text: qsTr("%n online", "", App.onlineCount) + " · "
                      + qsTr("%n bindings", "", App.boundSlotCount)
            }
            Kit.LiveStat {
                text: qsTr("%n paired", "", page.pairedCount)
            }
        }
    }

    CustomConnectionDialog {
        id: customConnectionDialog
        onMoonlightPairingRequested: function (hostId, hostName) {
            moonlightPairDialog.openFor(hostId, hostName);
        }
    }

    PairingDialog { id: pairDialog }
    MoonlightPairDialog { id: moonlightPairDialog }

    Kit.ConfirmDialog {
        id: forgetConfirm
        eyebrow: qsTr("Forget PC")
        heading: qsTr("Forget %1?").arg(page.pendingForgetPcLabel)
        bodyText: page.pendingForgetBody
        acceptText: qsTr("Forget")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forgetConfirm.close();
            if (page.pendingForgetPcId.length === 0)
                return;
            if (page.pendingForgetIsMoonlight)
                App.forgetMoonlightHost(page.pendingForgetPcId);
            else
                App.forgetConnection(page.pendingForgetPcId);
        }
    }
}
