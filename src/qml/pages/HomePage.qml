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

    readonly property string headerTitle: qsTr("Home")
    readonly property string headerSub: App.streamingSlotCount > 0
        ? qsTr("%n controller streaming", "", App.streamingSlotCount)
        : (App.slotCount === 0 && page.pcList.length === 0
           ? qsTr("Plug in a controller or add a PC to get started")
           : qsTr("%n connected", "", App.slotCount) + " · " + qsTr("%n PCs", "", page.pcList.length))
    readonly property string headerDot: App.streamingSlotCount > 0 ? "success"
                                      : App.onlineCount > 0 ? "primary" : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    property int pcRevision: 0
    readonly property var pcList: page.pcRevision >= 0 ? App.unifiedPcCards() : []

    Connections {
        target: App
        function onStateChanged() { page.pcRevision += 1; }
        function onMoonlightHostsChanged() { page.pcRevision += 1; }
        function onTelemetryChanged() { page.pcRevision += 1; }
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
            return qsTr("Device dropped during switch — replug it.");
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
            if (mSt === "live")
                return "streaming";
            if (mSt === "checking" || mSt === "joining" || mSt === "appsLoading" || mSt === "pairingPin")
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
            if (mSt === "live")
                return qsTr("Streaming");
            if (mSt === "endedByHost")
                return qsTr("Another device took over");
            if (mSt === "busyOther")
                return qsTr("PC is busy");
            if (mSt === "trustLost" || mSt === "notPaired")
                return qsTr("Needs pairing");
            if (mSt === "joining" || mSt === "checking")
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
        if (pc.liveLink)
            return qsTr("Open");
        if (st === "stale")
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
                    text: qsTr("Set up…")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                }
            }

            Kit.EmptyCard {
                visible: App.slotCount === 0
                Layout.preferredWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                glyph: "pad"
                title: qsTr("No controllers connected")
                body: qsTr("Plug in a controller over USB or pair one over Bluetooth to start playing.")
                actionLabel: qsTr("Set up a controller")
                cardHeight: Tokens.pcCardHeight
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
                    text: qsTr("Manage PCs")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: if (page.shellApi) page.shellApi.selectDestination(2)
                }
            }

            Kit.EmptyCard {
                visible: page.pcList.length === 0
                Layout.preferredWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                glyph: "satellite"
                title: qsTr("No PCs paired yet")
                body: qsTr("Pair a PC running Satellite or Moonlight to send controller input over your network.")
                actionLabel: qsTr("Add a PC")
                cardHeight: Tokens.pcCardHeight
                onActionRequested: if (page.shellApi) page.shellApi.selectDestination(2)
            }

            Flow {
                id: pcFlow
                visible: page.pcList.length > 0
                Layout.fillWidth: true
                spacing: Tokens.cardGap

                Repeater {
                    model: page.pcList

                    delegate: Item {
                        id: pcCell
                        width: pcCard.width
                        height: pcCard.height

                        required property var modelData
                        readonly property string pcId: String(modelData.id || "")
                        readonly property string pcKind: String(modelData.kind || "satellite")
                        readonly property string pcLabel: String(modelData.label || "")

                        Kit.PcCard {
                            id: pcCard
                            width: pcFlow.width > 0
                                   ? Math.min(Tokens.cardWidth, pcFlow.width)
                                   : Tokens.cardWidth
                            label: pcCell.pcLabel
                            kindBadge: pcCell.pcKind === "moonlight" ? qsTr("Moonlight") : qsTr("Satellite")
                            metaText: String(pcCell.modelData.latencyText || "").length > 0
                                      ? String(pcCell.modelData.latencyText)
                                      : String(pcCell.modelData.ip || "")
                            statusToken: page.pcStatusToken(pcCell.modelData)
                            statusLabel: page.pcStatusLabel(pcCell.modelData)
                            noteText: page.pcNoteText(pcCell.modelData)
                            noteIsWarning: pcCell.modelData.pointerRefused === true
                                           || String(pcCell.modelData.mouseControlStatus) === "disabledByHost"
                            ownSlots: Number(pcCell.modelData.ownSlots || 0)
                            otherSlots: Number(pcCell.modelData.otherSlots || 0)
                            maxControllers: Number(pcCell.modelData.maxControllers || 16)
                            showSlotMeter: true
                            primaryActionLabel: page.pcPrimaryActionLabel(pcCell.modelData)
                            primaryEmphasized: !pcCell.modelData.liveLink
                            secondaryActionLabel: pcCell.modelData.liveLink ? qsTr("Disconnect") : qsTr("Open")

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openPcDetail(pcCell.pcId, pcCell.pcLabel);
                            }
                            onPrimaryActionRequested: {
                                if (pcCell.modelData.liveLink) {
                                    if (page.shellApi)
                                        page.shellApi.openPcDetail(pcCell.pcId, pcCell.pcLabel);
                                    return;
                                }
                                if (pcCell.pcKind === "moonlight")
                                    App.connectMoonlightHost(pcCell.pcId, "");
                                else
                                    App.reconnectConnection(pcCell.pcId);
                            }
                            onSecondaryActionRequested: {
                                if (pcCell.modelData.liveLink) {
                                    if (pcCell.pcKind === "moonlight")
                                        App.disconnectMoonlightHost(pcCell.pcId);
                                    else
                                        App.disconnectConnection(pcCell.pcId);
                                } else if (page.shellApi) {
                                    page.shellApi.openPcDetail(pcCell.pcId, pcCell.pcLabel);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
