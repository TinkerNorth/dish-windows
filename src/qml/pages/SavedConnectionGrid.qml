// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome
import "../kit" as Kit

Kit.CardGrid {
    id: page
    required property var shellApi
    property bool availableOnly: false
    readonly property int count: cards.count

    ListModel { id: cards }

    // Repeater learns its role names from the first ListModel entry. Seed
    // both transports even when only one kind of PC has been saved so far.
    function cardFields(row) {
        return {
            pcKey: row.pcKey,
            connectionId: row.connectionId,
            kind: row.kind,
            label: row.label,
            ip: row.ip,
            liveLink: row.liveLink,
            linkState: row.linkState,
            latencyText: row.latencyText || "",
            maxControllers: row.maxControllers,
            otherSlots: row.otherSlots,
            compat: row.compat || "",
            pointerRefused: row.pointerRefused === true,
            ownSlots: row.ownSlots,
            serverBusy: row.serverBusy,
            backendAvailable: row.backendAvailable !== false,
            lastCloseReason: row.lastCloseReason ?? -1,
            mouseControlStatus: row.mouseControlStatus,
            moonlightSessionState: row.moonlightSessionState || "",
            wakePhase: row.wakePhase || "idle"
        };
    }

    function refresh() {
        const rows = App.connections.savedConnectionCards(page.availableOnly).map(page.cardFields);
        const keep = new Set(rows.map(row => row.pcKey));
        for (let i = cards.count - 1; i >= 0; --i) {
            if (!keep.has(cards.get(i).pcKey))
                cards.remove(i);
        }
        for (let i = 0; i < rows.length; ++i) {
            let j = i;
            while (j < cards.count && cards.get(j).pcKey !== rows[i].pcKey)
                ++j;
            if (j === cards.count) {
                cards.insert(i, rows[i]);
                continue;
            }
            if (j !== i)
                cards.move(j, i, 1);
            cards.set(i, rows[i]);
        }
    }

    Component.onCompleted: page.refresh()
    Connections {
        target: App.connections
        function onStateChanged() { page.refresh(); }
        function onMoonlightHostsChanged() { page.refresh(); }
    }
    Connections {
        target: App.connections.connectionModel
        function onNonLatencyChanged() { page.refresh(); }
        function onLatencyChanged() {
            for (let i = 0; i < cards.count; ++i) {
                const pc = cards.get(i);
                if (pc.kind === "satellite")
                    cards.setProperty(i, "latencyText", App.connections.connectionModel.latencyTextFor(pc.connectionId));
            }
        }
    }

    property string pendingForgetPcId: ""
    property string pendingForgetPcLabel: ""
    property bool pendingForgetIsMoonlight: false
    property string pendingForgetBody: ""

    function openForgetConfirm(pcId, pcLabel, isMoonlight) {
        page.pendingForgetPcId = pcId;
        page.pendingForgetPcLabel = pcLabel;
        page.pendingForgetIsMoonlight = isMoonlight;
        const d = App.connections.pcDetail(pcId);
        const boundList = d && d.boundControllers ? d.boundControllers : [];
        if (boundList.length === 0) {
            page.pendingForgetBody = qsTranslate("ConnectionsPage", "Remove %1 from Dish? You will need to pair again to reconnect.")
                .arg(pcLabel);
        } else {
            const names = [];
            for (let i = 0; i < boundList.length; ++i)
                names.push(String(boundList[i].name || ""));
            page.pendingForgetBody = qsTranslate("ConnectionsPage", "Remove %1 from Dish? This will unbind: %2.")
                .arg(pcLabel).arg(names.join(", "));
        }
        if (!isMoonlight) {
            const scr = App.play.pcScreenDetail(pcId);
            if (scr && String(scr.videoOn || "") === "cast"
                    && String(scr.castSentBy || "") === "self"
                    && String(scr.castTargetName || "").length > 0) {
                page.pendingForgetBody += "\n\n" + qsTranslate("PcDetailPage", "Also stops the screen on %1.")
                    .arg(String(scr.castTargetName));
            }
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
        const raw = App.connections.pcContextMenuItems(
            paired, Boolean(pc.liveLink), isConnecting, isPairing,
            needsPairing, Boolean(pc.serverBusy), isMoonlight, canOpenDetail);
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTranslate("ConnectionsPage", "Open");
            else if (id === "connect") label = qsTranslate("ConnectionsPage", "Connect");
            else if (id === "disconnect") label = qsTranslate("ConnectionsPage", "Disconnect");
            else if (id === "cancel") label = qsTranslate("ConnectionsPage", "Cancel");
            else if (id === "retry") label = qsTranslate("ConnectionsPage", "Retry");
            else if (id === "pair") label = qsTranslate("ConnectionsPage", "Pair");
            else if (id === "pairAgain") label = qsTranslate("ConnectionsPage", "Pair again");
            else if (id === "forget") label = qsTranslate("ConnectionsPage", "Forget");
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
                App.connections.connectMoonlightHost(pcId, "");
            else
                App.connections.reconnectConnection(pcId);
        } else if (actionId === "disconnect") {
            if (isMoonlight)
                App.connections.disconnectMoonlightHost(pcId);
            else
                App.connections.disconnectConnection(pcId);
        } else if (actionId === "cancel") {
            if (isMoonlight) {
                if (isPairing)
                    App.connections.cancelMoonlightPairing(pcId);
                else
                    App.connections.disconnectMoonlightHost(pcId);
            } else {
                App.connections.disconnectConnection(pcId);
            }
        } else if (actionId === "pair" || actionId === "pairAgain") {
            if (page.shellApi) {
                if (isMoonlight)
                    page.shellApi.openMoonlightPairing(pcId, pcLabel);
                else
                    page.shellApi.openSatellitePairing(pcId, pcLabel);
            }
        } else if (actionId === "forget") {
            page.openForgetConfirm(pcId, pcLabel, isMoonlight);
        }
    }

    function isPcWaking(pc) {
        if (pc.liveLink) return false;
        const w = String(pc.wakePhase || "idle");
        return w === "waking" || w === "stillWaiting";
    }

    function pcStatusToken(pc) {
        if (page.isPcWaking(pc))
            return "connecting";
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
        if (page.isPcWaking(pc))
            return qsTranslate("ConnectionsPage", "Waking…");
        const kind = String(pc.kind || "satellite");
        const st = String(pc.linkState || "");
        const mSt = String(pc.moonlightSessionState || "");
        const closeReason = Number(pc.lastCloseReason !== undefined ? pc.lastCloseReason : -1);
        if (kind === "moonlight") {
            if (pc.liveLink || mSt === "live")
                return qsTranslate("ConnectionsPage", "Streaming");
            if (mSt === "endedByHost")
                return qsTranslate("ConnectionsPage", "Another device took over");
            if (mSt === "busyOther")
                return qsTranslate("ConnectionsPage", "PC is busy");
            if (mSt === "trustLost" || mSt === "hostReplaced")
                return qsTranslate("ConnectionsPage", "Needs pairing");
            if (mSt === "notPaired")
                return qsTranslate("ConnectionsPage", "Not paired yet");
            if (st === "pairing" || mSt === "pairingPin")
                return qsTranslate("ConnectionsPage", "Pairing…");
            if (st === "connecting" || st === "launching"
                || mSt === "joining" || mSt === "appsLoading")
                return qsTranslate("ConnectionsPage", "Connecting…");
            if (mSt === "dropped")
                return qsTranslate("ConnectionsPage", "Connection lost");
            return qsTranslate("ConnectionsPage", "Ready");
        }
        if (pc.serverBusy)
            return qsTranslate("ConnectionsPage", "PC is busy");
        if (st === "connected") {
            if (pc.backendAvailable === false)
                return qsTranslate("ConnectionsPage", "Virtual controller driver unavailable");
            return Number(pc.ownSlots || 0) > 0 ? qsTranslate("ConnectionsPage", "Streaming") : qsTranslate("ConnectionsPage", "Connected");
        }
        if (st === "connecting")
            return qsTranslate("ConnectionsPage", "Connecting…");
        if (st === "unstable")
            return qsTranslate("ConnectionsPage", "Connection unstable");
        if (st === "stale")
            return closeReason === 3 ? qsTranslate("ConnectionsPage", "The PC forgot this device") : qsTranslate("ConnectionsPage", "Needs pairing");
        if (closeReason === 0)
            return qsTranslate("ConnectionsPage", "Satellite stopped");
        if (closeReason === 1)
            return qsTranslate("ConnectionsPage", "Disconnected on the PC");
        if (closeReason === 2)
            return qsTranslate("ConnectionsPage", "Replaced by a newer session");
        if (st === "ready")
            return qsTranslate("ConnectionsPage", "Ready");
        return qsTranslate("ConnectionsPage", "Offline");
    }

    function pcNoteText(pc) {
        if (page.isPcWaking(pc))
            return qsTranslate("ConnectionsPage", "Still waiting for the PC");
        if (pc.pointerRefused === true)
            return qsTranslate("ConnectionsPage", "Pointer input blocked by elevated window");
        const mouse = String(pc.mouseControlStatus || "unknown");
        if (pc.liveLink && mouse === "disabledByHost")
            return qsTranslate("ConnectionsPage", "Mouse control is off on this PC");
        if (pc.liveLink && mouse === "notSupported" && String(pc.kind) === "satellite")
            return qsTranslate("ConnectionsPage", "Mouse control not supported");
        if (String(pc.compat) === "satelliteUpdateAvailable")
            return qsTranslate("ConnectionsPage", "Satellite update available");
        if (String(pc.compat) === "satelliteUpdateRequired")
            return qsTranslate("ConnectionsPage", "Update Satellite to connect");
        if (String(pc.compat) === "dishUpdateRequired")
            return qsTranslate("ConnectionsPage", "Update Dish to connect");
        return "";
    }

    function pcPrimaryActionLabel(pc) {
        if (page.isPcWaking(pc))
            return qsTranslate("ConnectionsPage", "Cancel");
        const st = String(pc.linkState || "");
        const mSt = String(pc.moonlightSessionState || "");
        if (pc.liveLink)
            return qsTranslate("ConnectionsPage", "Disconnect");
        if (st === "connecting" || st === "launching" || st === "pairing"
                || (String(pc.kind) === "moonlight"
                    && (mSt === "joining" || mSt === "appsLoading" || mSt === "pairingPin")))
            return qsTranslate("ConnectionsPage", "Cancel");
        if (st === "stale"
                || (String(pc.kind) === "moonlight" && (mSt === "trustLost" || mSt === "hostReplaced")))
            return qsTranslate("ConnectionsPage", "Pair again");
        if (String(pc.kind) === "moonlight" && mSt === "notPaired")
            return qsTranslate("ConnectionsPage", "Pair");
        if (pc.serverBusy)
            return qsTranslate("ConnectionsPage", "Retry");
        return qsTranslate("ConnectionsPage", "Connect");
    }

    Kit.ConfirmDialog {
        id: forgetConfirm
        eyebrow: qsTranslate("ConnectionsPage", "Forget PC")
        heading: qsTranslate("ConnectionsPage", "Forget %1?").arg(page.pendingForgetPcLabel)
        bodyText: page.pendingForgetBody
        acceptText: qsTranslate("ConnectionsPage", "Forget")
        rejectText: qsTranslate("ConnectionsPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            forgetConfirm.close();
            if (page.pendingForgetPcId.length === 0)
                return;
            if (page.pendingForgetIsMoonlight)
                App.connections.forgetMoonlightHost(page.pendingForgetPcId);
            else
                App.connections.forgetConnection(page.pendingForgetPcId);
        }
    }

    Repeater {
        model: cards
        delegate: Item {
            id: cell
            required property var model
            readonly property bool moon: cell.model.kind === "moonlight"
            width: Math.min(Tokens.cardWidth, page.width)
            height: card.height
            readonly property var pc: ({
                id: cell.model.connectionId, kind: cell.model.kind, label: cell.model.label,
                linkState: cell.model.linkState, liveLink: cell.model.liveLink,
                ownSlots: cell.model.ownSlots, serverBusy: cell.model.serverBusy,
                compat: cell.model.compat, mouseControlStatus: cell.model.mouseControlStatus,
                pointerRefused: cell.model.pointerRefused, backendAvailable: cell.model.backendAvailable,
                lastCloseReason: cell.model.lastCloseReason,
                moonlightSessionState: cell.moon ? cell.model.moonlightSessionState : "",
                wakePhase: cell.model.wakePhase || "idle"
            })

            Kit.PcCard {
                id: card
                width: cell.width
                label: cell.pc.label
                kindBadge: cell.moon ? qsTranslate("ConnectionsPage", "Moonlight") : qsTranslate("ConnectionsPage", "Satellite")
                metaText: !cell.moon && cell.model.latencyText ? cell.model.latencyText : cell.model.ip
                statusToken: page.pcStatusToken(cell.pc)
                statusLabel: page.pcStatusLabel(cell.pc)
                noteText: page.pcNoteText(cell.pc)
                noteIsWarning: cell.pc.pointerRefused === true || cell.pc.mouseControlStatus === "disabledByHost"
                ownSlots: cell.model.ownSlots
                otherSlots: cell.model.otherSlots
                maxControllers: cell.model.maxControllers
                showSlotMeter: true
                primaryActionLabel: page.pcPrimaryActionLabel(cell.pc)
                primaryEmphasized: !cell.pc.liveLink && card.statusToken !== "connecting"
                contextMenuItemsProvider: function () { return page.pcContextMenu(cell.pc, true, true); }
                onOpenRequested: page.runPcContextAction(cell.pc, "open")
                onPrimaryActionRequested: {
                    if (page.isPcWaking(cell.pc)) {
                        App.connections.cancelWakePc(cell.pc.id);
                        return;
                    }
                    const state = cell.pc.moonlightSessionState;
                    if (cell.pc.liveLink)
                        page.runPcContextAction(cell.pc, "disconnect");
                    else if (page.pcStatusToken(cell.pc) === "connecting")
                        page.runPcContextAction(cell.pc, "cancel");
                    else if (cell.pc.linkState === "stale" || state === "trustLost" || state === "notPaired")
                        page.runPcContextAction(cell.pc, "pair");
                    else
                        page.runPcContextAction(cell.pc, "connect");
                }
                onContextActionTriggered: function (actionId) { page.runPcContextAction(cell.pc, actionId); }
            }
        }
    }
}
