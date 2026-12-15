// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Home — Dish 1.0 responsive Flow grid of desktop Controller cards (340x242 at
// 1.0x) and unified PC cards (340x174 at 1.0x, Satellite + Moonlight). Cards
// scale cleanly with Tokens.textScale and reflow monotonically without overlap.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: qsTr("Home")

    readonly property int totalPcCount: App.connectionModel.count
                                      + pairedMoonlightModel.count
                                      + discoveredSatelliteModel.count
                                      + discoveredMoonlightModel.count
    readonly property string headerTitle: qsTr("Home")
    readonly property string headerSub: App.streamingSlotCount > 0
        ? qsTr("%n controller streaming", "", App.streamingSlotCount)
        : (App.slotCount === 0 && page.totalPcCount === 0
           ? qsTr("Plug in a controller or add a PC to get started")
           : qsTr("%n connected", "", App.slotCount) + " · " + qsTr("%n PCs", "", page.totalPcCount))
    readonly property string headerDot: App.streamingSlotCount > 0 ? "success"
                                      : App.onlineCount > 0 ? "primary" : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    // In-place synced ListModels keep delegates stable across telemetry ticks and
    // foreground discovery sweeps (D-82 + D-83.2): paired Satellites/Moonlight
    // render first, discovered unpaired Satellites/Moonlight render below them.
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

    Component.onCompleted: {
        page.syncMoonlightPcs();
        page.syncDiscoveredSatellites();
    }

    Connections {
        target: App
        function onStateChanged() {
            page.syncMoonlightPcs();
            const isActive = page.StackView.view
                             ? page.StackView.status === StackView.Active
                             : page.visible;
            if (isActive && App.pairingActive && !homePairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                homePairDialog.openFor(id, name);
            }
        }
        function onMoonlightHostsChanged() { page.syncMoonlightPcs(); }
        function onDiscoveredChanged() { page.syncDiscoveredSatellites(); }
    }

    function controllerStatusToken(row) {
        if (row.registering || row.claimInProgress)
            return "connecting";
        if (row.directFailure && row.directFailure.length > 0)
            return "error";
        if (row.pathPhase === "needsReplug" || row.pathPhase === "restoreStuck")
            return "warning";
        if (row.waitingForController)
            return "ready";
        if (row.bound && row.live)
            return "streaming";
        if (row.bound)
            return "warning";
        return "ready";
    }

    function controllerStatusLabel(row) {
        if (row.registering)
            return qsTr("Registering…");
        if (row.claimInProgress)
            return qsTr("Switching to Direct…");
        if (row.directFailure && row.directFailure.length > 0)
            return qsTr("Direct access failed");
        if (row.pathPhase === "needsReplug")
            return qsTr("Replug to finish switching");
        if (row.pathPhase === "restoreStuck")
            return qsTr("Standard mode not responding");
        if (row.waitingForController)
            return qsTr("Waiting for controller");
        if (row.bound && row.live)
            return qsTr("Streaming");
        if (row.bound)
            return qsTr("PC offline");
        return qsTr("Ready to bind");
    }

    function controllerTransportMeta(row) {
        const parts = [];
        parts.push(row.bluetooth ? qsTr("Bluetooth") : qsTr("USB"));
        if (row.pathSupported && !row.bluetooth)
            parts.push(row.pathPhase === "direct" ? qsTr("Direct") : qsTr("Standard"));
        if (row.gamepadHzShown && row.gamepadHz > 0)
            parts.push(row.gamepadHzLive ? qsTr("%1 Hz").arg(row.gamepadHz) : qsTr("~%1 Hz").arg(row.gamepadHz));
        return parts.join(" · ");
    }

    function controllerIssueText(row) {
        if (row.directFailure === "permissionDenied")
            return qsTr("Direct access denied by another app.");
        if (row.directFailure === "busy")
            return qsTr("Device is held by another app or driver.");
        if (row.directFailure === "initFailed")
            return qsTr("Direct mode could not read this pad.");
        if (row.directFailure === "dropped")
            return qsTr("Device dropped during switch. Replug it.");
        if (row.pathPhase === "needsReplug")
            return qsTr("Unplug and replug to apply path change.");
        return "";
    }

    function controllerBadges(row) {
        const badges = [];
        if (row.hasMotion)
            badges.push({ text: qsTr("Motion"), tone: Kit.CapabilityChip.Present });
        if (row.hasTouchpad)
            badges.push({ text: qsTr("Touchpad"), tone: Kit.CapabilityChip.Present });
        if (row.hasLightbar)
            badges.push({ text: qsTr("Lightbar"), tone: Kit.CapabilityChip.Present });
        if (row.micArmed)
            badges.push({ text: row.micMuted ? qsTr("Mic muted") : qsTr("Mic live"),
                          tone: row.micMuted ? Kit.CapabilityChip.Neutral : Kit.CapabilityChip.Low });
        return badges;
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
        if (st === "connected")
            return Number(pc.ownSlots || 0) > 0 ? "streaming" : "live";
        if (st === "connecting")
            return "connecting";
        if (st === "unstable" || pc.backendAvailable === false)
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
            return qsTr("Open");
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

        // ── Controllers section (responsive Flow of 340x242 cards) ──────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader {
                    glyph: "pad"
                    label: qsTr("Controllers")
                }
                Item { Layout.fillWidth: true }
                Kit.DishButton {
                    visible: App.slotCount > 0
                    text: qsTr("Set up")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                }
            }

            Kit.EmptyCard {
                visible: App.slotCount === 0
                Layout.preferredWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                glyph: "pad"
                title: qsTr("No controllers yet")
                body: qsTr("Wired or Bluetooth.")
                actionLabel: qsTr("Add a controller")
                cardHeight: Tokens.controllerCardHeight
                onActionRequested: if (page.shellApi) page.shellApi.openSetupWizard("")
            }

            Flow {
                id: controllerFlow
                visible: App.slotCount > 0
                Layout.fillWidth: true
                spacing: Tokens.cardGap

                Repeater {
                    model: App.slotModel

                    delegate: Item {
                        id: ctrlCell
                        width: ctrlCard.width
                        height: ctrlCard.height

                        required property string slotId
                        required property string name
                        required property bool bound
                        required property string boundLabel
                        required property string emulateName
                        required property bool registering
                        required property bool live
                        required property bool bluetooth
                        required property bool hasMotion
                        required property bool hasTouchpad
                        required property bool hasLightbar
                        required property int batteryLevel
                        required property int batteryStatus
                        required property int gamepadHz
                        required property bool gamepadHzLive
                        required property bool gamepadHzShown
                        required property string pathPhase
                        required property bool pathSupported
                        required property bool claimInProgress
                        required property string directFailure
                        required property bool waitingForController
                        required property bool bindable
                        required property bool micArmed
                        required property bool micMuted

                        Kit.ControllerCard {
                            id: ctrlCard
                            width: controllerFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, controllerFlow.width)
                                   : Tokens.cardWidth
                            name: ctrlCell.name
                            transportMeta: page.controllerTransportMeta(ctrlCell)
                            statusToken: page.controllerStatusToken(ctrlCell)
                            statusLabel: page.controllerStatusLabel(ctrlCell)
                            destinationText: ctrlCell.bound
                                             ? qsTr("→ %1").arg(ctrlCell.boundLabel)
                                             : (ctrlCell.bindable ? qsTr("Not bound to a PC")
                                                                  : qsTr("Wireless receiver"))
                            emulateText: ctrlCell.bound && ctrlCell.emulateName.length > 0
                                         ? qsTr("as %1").arg(ctrlCell.emulateName) : ""
                            issueText: page.controllerIssueText(ctrlCell)
                            issueIsError: ctrlCell.directFailure.length > 0
                            batteryLevel: ctrlCell.batteryLevel
                            batteryStatus: ctrlCell.batteryStatus
                            featureBadges: page.controllerBadges(ctrlCell)
                            bound: ctrlCell.bound
                            bindable: ctrlCell.bindable
                            micArmed: ctrlCell.micArmed
                            micMuted: ctrlCell.micMuted
                            primaryActionLabel: !ctrlCell.bindable ? qsTr("Open")
                                              : ctrlCell.bound ? qsTr("Open")
                                              : qsTr("Bind…")
                            primaryEmphasized: ctrlCell.bindable && !ctrlCell.bound
                            secondaryActionLabel: ctrlCell.bound ? qsTr("Configure") : ""

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openControllerDetail(ctrlCell.slotId, ctrlCell.name);
                            }
                            onPrimaryActionRequested: {
                                if (!page.shellApi)
                                    return;
                                if (ctrlCell.bindable && !ctrlCell.bound)
                                    page.shellApi.openBindingEditor(ctrlCell.slotId, "");
                                else
                                    page.shellApi.openControllerDetail(ctrlCell.slotId, ctrlCell.name);
                            }
                            onSecondaryActionRequested: {
                                if (page.shellApi)
                                    page.shellApi.openBindingEditor(ctrlCell.slotId, "");
                            }
                            onMicMuteToggled: App.toggleSlotMicMute(ctrlCell.slotId)
                        }
                    }
                }
            }
        }

        // ── PCs section (responsive Flow of 340x174 unified Satellite + Moonlight cards) ──
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader {
                    glyph: "satellite"
                    label: qsTr("PCs")
                }
                Item { Layout.fillWidth: true }
                Kit.DishButton {
                    visible: page.totalPcCount > 0
                    text: qsTr("Manage connections")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: if (page.shellApi) page.shellApi.selectDestination(2)
                }
            }

            ColumnLayout {
                visible: page.totalPcCount === 0 && App.discoveryActive
                Layout.preferredWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                spacing: Tokens.s2

                Kit.DishProgressBar {
                    indeterminate: true
                    Layout.fillWidth: true
                }

                Label {
                    text: qsTr("Looking for PCs on your network…")
                    color: Theme.mutedStrong
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            Kit.EmptyCard {
                visible: page.totalPcCount === 0
                Layout.preferredWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                glyph: "satellite"
                title: qsTr("No PCs yet")
                body: qsTr("Install Satellite on a PC, or add a Moonlight host.")
                actionLabel: qsTr("Add a connection")
                cardHeight: Tokens.pcCardHeight
                onActionRequested: if (page.shellApi) page.shellApi.selectDestination(2)
            }

            Kit.DishButton {
                visible: page.totalPcCount === 0
                text: qsTr("Custom connection")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                onClicked: customConnectionDialog.openFor("satellite")
            }

            Flow {
                id: pcFlow
                visible: page.totalPcCount > 0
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

                        readonly property var pcModelData: ({
                            id: satCell.connectionId,
                            kind: "satellite",
                            label: satCell.label,
                            ip: satCell.ip,
                            linkState: satCell.linkState,
                            liveLink: satCell.liveLink,
                            latencyText: satCell.latencyText,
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

                        readonly property bool isConnecting: !satCell.liveLink
                                                           && satCell.linkState === "connecting"

                        Kit.PcCard {
                            id: satCard
                            width: pcFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pcFlow.width)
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
                            secondaryActionLabel: satCell.liveLink ? qsTr("Disconnect") : qsTr("Open")

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(satCell.connectionId, satCell.label);
                            }
                            onPrimaryActionRequested: {
                                if (satCell.liveLink) {
                                    if (page.shellApi)
                                        page.shellApi.openPcDetail(satCell.connectionId, satCell.label);
                                    return;
                                }
                                if (satCell.isConnecting) {
                                    App.disconnectConnection(satCell.connectionId);
                                    return;
                                }
                                if (satCell.linkState === "stale") {
                                    homePairDialog.openFor(satCell.connectionId, satCell.label);
                                    return;
                                }
                                App.reconnectConnection(satCell.connectionId);
                            }
                            onSecondaryActionRequested: {
                                if (satCell.liveLink)
                                    App.disconnectConnection(satCell.connectionId);
                                else if (page.shellApi)
                                    page.shellApi.openPcDetail(satCell.connectionId, satCell.label);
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

                        readonly property var pcModelData: ({
                            id: moonCell.pcId,
                            kind: moonCell.kind,
                            label: moonCell.label,
                            ip: moonCell.ip,
                            linkState: moonCell.linkState,
                            liveLink: moonCell.liveLink,
                            latencyText: moonCell.latencyText,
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

                        readonly property bool isConnecting: !moonCell.liveLink
                                                           && (moonCell.linkState === "connecting"
                                                               || moonCell.linkState === "launching"
                                                               || moonCell.linkState === "pairing"
                                                               || moonCell.moonlightSessionState === "joining"
                                                               || moonCell.moonlightSessionState === "appsLoading"
                                                               || moonCell.moonlightSessionState === "pairingPin")

                        Kit.PcCard {
                            id: moonCard
                            width: pcFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pcFlow.width)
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
                            secondaryActionLabel: moonCell.liveLink ? qsTr("Disconnect") : qsTr("Open")

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(moonCell.pcId, moonCell.label);
                            }
                            onPrimaryActionRequested: {
                                if (moonCell.liveLink) {
                                    if (page.shellApi)
                                        page.shellApi.openPcDetail(moonCell.pcId, moonCell.label);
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
                            onSecondaryActionRequested: {
                                if (moonCell.liveLink)
                                    App.disconnectMoonlightHost(moonCell.pcId);
                                else if (page.shellApi)
                                    page.shellApi.openPcDetail(moonCell.pcId, moonCell.label);
                            }
                        }
                    }
                }

                // Discovered unpaired Satellites sorted strictly below paired PCs (D-83.2).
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
                            width: pcFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pcFlow.width)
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

                            onOpenRequested: homePairDialog.openFor(foundSatCell.satId, foundSatCell.label)
                            onPrimaryActionRequested: homePairDialog.openFor(foundSatCell.satId, foundSatCell.label)
                        }
                    }
                }

                // Discovered unpaired Moonlight hosts sorted strictly below paired PCs (D-83.2).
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
                            width: pcFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pcFlow.width)
                                   : Tokens.cardWidth
                            label: foundMoonCell.label
                            kindBadge: qsTr("Moonlight")
                            metaText: foundMoonCell.ip
                            statusToken: foundMoonCell.pairing ? "connecting" : "ready"
                            statusLabel: foundMoonCell.pairing ? qsTr("Pairing…") : qsTr("Found")
                            showSlotMeter: false
                            primaryActionLabel: foundMoonCell.pairing ? qsTr("Cancel") : qsTr("Pair")
                            primaryEmphasized: !foundMoonCell.pairing
                            secondaryActionLabel: qsTr("Open")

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
                            onSecondaryActionRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(foundMoonCell.pcId, foundMoonCell.label);
                            }
                        }
                    }
                }
            }
        }
    }

    CustomConnectionDialog {
        id: customConnectionDialog
        onMoonlightPairingRequested: function (hostId, hostName) {
            moonlightPairDialog.openFor(hostId, hostName);
        }
    }
    PairingDialog { id: homePairDialog }
    MoonlightPairDialog { id: moonlightPairDialog }
}
