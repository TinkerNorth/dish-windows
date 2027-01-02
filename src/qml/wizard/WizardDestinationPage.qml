// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wizard page 2 — Destination. Which PC this pad should drive, pairing it if
// need be; the live scan IS the step, not a dialog over it. The trap here:
// pairingSucceeded is a GLOBAL signal — a background reconnect fires it too — so
// the pending host id is stored and compared before the wizard may move.
//
// Two host kinds live here, in two sections rather than one list, because they
// pair differently and a merged list would make Pair mean two things in one
// column. A Moonlight host is never pressed for a PIN from this step: pairing is
// remembered trust and the session step owns it.

// Bound: the row delegates read the outer `page` id alongside their required
// model properties.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit
import "../pages" as Pages

ColumnLayout {
    id: page

    property BindingDraft draft
    property var shellApi: null

    // The wizard advances only when the pairing THIS page started lands.
    signal advanceRequested()

    // ── The wizard's step contract ──────────────────────────────────────────
    readonly property bool canAdvance: page.draft.hasDestination
    readonly property string primaryLabel: page.selectedNeedsPairing ? qsTr("Pair")
                                                                     : qsTr("Continue ›")
    readonly property string hint: page.hostCount > 0
                                   ? qsTr("Picking an unpaired host asks for its PIN.")
                                   : page.discoveryLive ? qsTr("The scan keeps running while you read.") : ""
    readonly property bool shellPairingOpen: Boolean(page.shellApi && page.shellApi.pairingDialogOpen)
    readonly property bool modalOpen: page.shellPairingOpen || customConnectionDialog.visible

    onShellPairingOpenChanged: {
        if (!page.shellPairingOpen) {
            page.clearSelectionIfMissing();
        }
    }

    Connections {
        target: page.shellApi
        function onPairingDialogClosed(serverId, approved) {
            if (page.pendingHostId.length === 0 || serverId !== page.pendingHostId)
                return;
            if (approved && page.pendingHostId === page.draft.hostId) {
                page.pendingHostId = "";
                page.selectedNeedsPairing = false;
                page.advanceRequested();
            } else if (!approved) {
                page.pendingHostId = "";
            }
        }
    }

    function primaryActivated() {
        if (!page.selectedNeedsPairing)
            return true;
        if (!page.satelliteStillListed(page.draft.hostId)) {
            page.clearSelectionIfMissing();
            return false;
        }
        // Opens the single shell-owned pairing dialog; the wizard stays on this step.
        page.pendingHostId = page.draft.hostId;
        if (page.shellApi)
            page.shellApi.openSatellitePairing(page.draft.hostId, page.draft.hostName);
        return false;
    }

    function activated() {
        if (!App.connections.scanning)
            App.connections.startDiscovery();
        if (!App.connections.moonlightScanActive)
            App.connections.startMoonlightDiscovery();
        page.refreshMoonlight();
    }

    function refreshMoonlight() {
        page.moonlightRows = App.connections.moonlightHosts;
    }

    // ── Page state ──────────────────────────────────────────────────────────
    readonly property bool discoveryLive: App.connections.discoveryActive || App.connections.scanning || App.connections.moonlightScanActive
    readonly property string discoveryLabel: qsTr("Looking for PCs on your network…")
    readonly property int hostCount: App.connections.connectionModel.count + App.connections.discoveredServers.length
                                     + page.moonlightRows.length
    property var moonlightRows: []
    property bool selectedNeedsPairing: false
    // The host THIS page asked the user to pair. Compared on pairingSucceeded.
    property string pendingHostId: ""
    // Bumped on every state move so the invokable-backed slot accounting in the
    // row sub-lines re-evaluates.
    property int accounting: 0

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"
    readonly property string sunshineUrl: "https://github.com/LizardByte/Sunshine"

    spacing: Tokens.s6

    // ── Row copy ────────────────────────────────────────────────────────────

    function chipTextFor(chip) {
        switch (chip) {
        case "found":
            return qsTr("Found");
        case "needsPairing":
            return qsTr("Needs pairing");
        case "offline":
            return qsTr("Offline");
        case "ready":
            return qsTr("Ready");
        case "connecting":
            return qsTr("Connecting…");
        case "online":
            return qsTr("Online");
        case "unstable":
            return qsTr("Unsteady");
        }
        return "";
    }

    function chipToneFor(chip) {
        if (chip === "online")
            return Kit.CapabilityChip.Ok;
        if (chip === "needsPairing" || chip === "connecting" || chip === "unstable")
            return Kit.CapabilityChip.Warn;
        if (chip === "ready")
            return Kit.CapabilityChip.Present;
        return Kit.CapabilityChip.Neutral;
    }

    // Never assert a slot NUMBER before bindSlot allocates one. The zero case is
    // its own message: it states a consequence rather than counting anything.
    function slotsFreeText(connectionId) {
        const cap = App.setup.hostSlotCapacityFor(connectionId);
        const free = page.accounting >= 0
                   ? Math.max(0, cap - App.setup.hostBoundSlotCount(connectionId)
                                     - App.setup.hostOtherSlotCount(connectionId)) : 0;
        if (free <= 0)
            return qsTr("0 slots free · one pad will be unbound");
        return qsTr("%n slots free", "", free);
    }

    function rowSubText(ip, source, connectionId) {
        const parts = [];
        if (ip.length > 0)
            parts.push(ip);
        if (source.length > 0)
            parts.push(source);
        parts.push(page.slotsFreeText(connectionId));
        return parts.join(" · ");
    }

    function satelliteStillListed(id) {
        if (!id || id.length === 0)
            return false;
        const detail = App.connections.pcDetail(id);
        if (detail && String(detail.id || "").length > 0)
            return true;
        const found = App.connections.discoveredServers;
        for (let i = 0; i < found.length; ++i) {
            if (found[i] && String(found[i].id || "") === id)
                return true;
        }
        return false;
    }

    function clearSelectionIfMissing() {
        if (page.draft.hostKind !== "satellite" || page.draft.hostId.length === 0)
            return;
        if (page.satelliteStillListed(page.draft.hostId))
            return;
        page.pendingHostId = "";
        page.selectedNeedsPairing = false;
        page.draft.chooseDestination("", "", "satellite");
    }

    function pick(id, name, needsPairing) {
        page.selectedNeedsPairing = needsPairing;
        page.draft.chooseDestination(id, name, "satellite");
    }

    // A Moonlight host is picked without a PIN: its pairing is remembered trust
    // and the session step re-verifies it, so nothing here can block the bind.
    function pickMoonlight(id, name) {
        page.selectedNeedsPairing = false;
        page.draft.chooseDestination(id, name, "moonlight");
    }

    // The trust words, shared with the hosts screen and the binding editor.
    MoonlightVocabulary { id: vocab }
    LinkVocabulary { id: linkVocab }

    Connections {
        target: App.connections

        function onStateChanged() {
            page.accounting += 1;
            if (page.visible && !page.shellPairingOpen)
                page.clearSelectionIfMissing();
        }
        function onDiscoveredChanged() {
            if (page.visible && !page.shellPairingOpen)
                page.clearSelectionIfMissing();
        }
        function onMoonlightHostsChanged() { page.refreshMoonlight(); }

        // Gate on THIS page's pending host: a background reconnect raises the
        // same signal, and following it would bind a host the user never saw.
        function onPairingSucceeded() {
            if (page.pendingHostId.length === 0)
                return;
            if (page.pendingHostId !== page.draft.hostId)
                return;
            page.pendingHostId = "";
            page.selectedNeedsPairing = false;
            page.advanceRequested();
        }
    }

    // ── Head ────────────────────────────────────────────────────────────────
    Label {
        text: qsTr("Which PC?")
        color: Theme.onSurface
        font.pixelSize: Tokens.textStatus
        font.bold: true
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    Label {
        visible: page.hostCount > 0
        text: qsTr("Pick the PC this controller should drive.")
        color: Theme.muted
        font.pixelSize: Tokens.textSummary
        lineHeight: 1.5
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    // ── The list ────────────────────────────────────────────────────────────
    RowLayout {
        spacing: Tokens.s5
        Layout.fillWidth: true
        Layout.topMargin: Tokens.s2

        Kit.Eyebrow {
            mutedTone: true
            text: qsTr("Found on network")
            Layout.fillWidth: true
        }
        // Counts the rows the picker OFFERS (remembered ∪ found) — App.connections.foundCount
        // is the un-remembered subset and would read 0 beside a listed host.
        Label {
            text: qsTr("%n found", "", page.hostCount)
            color: Theme.mutedStrong
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textCaption

            Accessible.role: Accessible.StaticText
            Accessible.name: text
        }
    }

    // Remembered satellites — model-backed, so a latency tick patches a row
    // instead of resetting the picker.
    ListView {
        id: rememberedList
        visible: App.connections.connectionModel.count > 0
        interactive: false
        spacing: Tokens.s3
        model: App.connections.connectionModel
        Layout.fillWidth: true
        // The layout owns the height: a content-sized, non-interactive list so
        // the page's own scroller is the only scroll region.
        Layout.preferredHeight: contentHeight

        delegate: Kit.SelectRow {
            id: rememberedRow

            required property string connectionId
            required property string label
            required property string ip
            required property string chip
            required property string trust
            required property string dotColor
            required property string tier
            required property string compat

            readonly property bool needsPin: rememberedRow.trust !== "paired"

            width: rememberedList.width
            selected: page.draft.hostId === rememberedRow.connectionId
            title: rememberedRow.label
            subtitle: page.rowSubText(rememberedRow.ip, "", rememberedRow.connectionId)
            dotToken: rememberedRow.dotColor
            chipText: page.chipTextFor(rememberedRow.chip)
            chipTone: page.chipToneFor(rememberedRow.chip)

            onPicked: page.pick(rememberedRow.connectionId, rememberedRow.label,
                                rememberedRow.needsPin)

            // The rank cue, and the protocol chip when the last negotiation
            // had something to say about this satellite.
            Row {
                spacing: Tokens.s2
                Kit.CapabilityChip {
                    text: linkVocab.tierText(rememberedRow.tier)
                    tone: linkVocab.tierTone(rememberedRow.tier)
                }
                Kit.CapabilityChip {
                    visible: text.length > 0
                    text: linkVocab.compatText(rememberedRow.compat)
                    tone: linkVocab.compatTone(rememberedRow.compat)
                }
            }
        }
    }

    // The un-remembered rest of the scan. Every one of these owes a PIN.
    Repeater {
        model: App.connections.discoveredServers

        delegate: Kit.SelectRow {
            id: foundRow

            required property var modelData

            Layout.fillWidth: true
            selected: page.draft.hostId === foundRow.modelData.id
            title: foundRow.modelData.name
            subtitle: page.rowSubText(foundRow.modelData.ip, foundRow.modelData.source,
                                      foundRow.modelData.id)
            dotToken: foundRow.modelData.discovered === false ? "muted" : "warning"
            chipText: foundRow.modelData.discovered === false ? qsTr("Offline") : qsTr("Not paired yet")
            chipTone: foundRow.modelData.discovered === false ? Kit.CapabilityChip.Neutral : Kit.CapabilityChip.Warn

            onPicked: page.pick(foundRow.modelData.id, foundRow.modelData.name, true)

            Kit.CapabilityChip {
                text: linkVocab.tierText(foundRow.modelData.tier)
                tone: linkVocab.tierTone(foundRow.modelData.tier)
            }
        }
    }

    // ── Moonlight hosts, their own section ──────────────────────────────────
    RowLayout {
        visible: page.moonlightRows.length > 0
        spacing: Tokens.s5
        Layout.fillWidth: true
        Layout.topMargin: Tokens.s2

        Kit.Eyebrow {
            mutedTone: true
            text: qsTr("Moonlight hosts")
            Layout.fillWidth: true
        }
    }

    Repeater {
        model: page.moonlightRows

        delegate: Kit.SelectRow {
            id: moonlightRow

            required property var modelData

            readonly property string trust: page.accounting >= 0
                                            ? App.connections.moonlightTrust(moonlightRow.modelData.id) : ""

            Layout.fillWidth: true
            selected: page.draft.hostId === moonlightRow.modelData.id
            title: moonlightRow.modelData.name
            subtitle: qsTr("Moonlight host · %1").arg(moonlightRow.modelData.ip)
            // Trust is a word, never a liveness light: the host cannot tell us it
            // has forgotten us.
            chipText: vocab.trustText(moonlightRow.trust)
            chipTone: vocab.trustTone(moonlightRow.trust)

            onPicked: page.pickMoonlight(moonlightRow.modelData.id, moonlightRow.modelData.name)

            Kit.CapabilityChip {
                text: linkVocab.tierText(moonlightRow.modelData.tier)
                tone: linkVocab.tierTone(moonlightRow.modelData.tier)
            }
        }
    }

    Kit.EmptyState {
        visible: page.moonlightRows.length === 0 && !App.connections.moonlightScanActive
                 && page.hostCount > 0
        glyph: "satellite-off"
        title: qsTr("No Moonlight hosts found")
        body: qsTr("A PC appears here once Sunshine, Apollo or Wolf is running on it and both machines are on the same network.")
        actionText: qsTr("Custom connection")
        showAction: true
        onActionRequested: customConnectionDialog.openFor("moonlight")
        Layout.fillWidth: true
        Layout.topMargin: Tokens.s5
    }

    // Empty is a STATE, with the next step in it — never a bare spinner and
    // never a bare "none found".
    Kit.EmptyState {
        visible: page.hostCount === 0
        glyph: "satellite-off"
        title: qsTr("No PCs found yet")
        body: qsTr("A PC shows up here once the free Satellite app is running on it and both machines are on the same network.")
        Layout.fillWidth: true
        Layout.topMargin: Tokens.s8
    }

    Item {
        Layout.fillHeight: true
        Layout.minimumHeight: Tokens.s5
    }

    // ── Bottom-pinned: the ways forward on an empty scan ────────────────────
    Kit.Callout {
        visible: page.hostCount === 0
        tone: Kit.Callout.Info
        text: qsTr("Don’t see your PC? Install the free Satellite app on it, or connect by address.")
        Layout.fillWidth: true

        Kit.DishButton {
            text: qsTr("Custom connection")
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            onClicked: customConnectionDialog.openFor("auto")
        }
        Kit.DishButton {
            text: qsTr("Get Satellite")
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            onClicked: App.openExternalUrl(page.satelliteUrl)
        }
        Kit.DishButton {
            text: qsTr("Get Sunshine")
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            onClicked: App.openExternalUrl(page.sunshineUrl)
        }
        Kit.DishButton {
            text: qsTr("Rescan")
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            enabled: !(App.connections.scanning || App.connections.moonlightScanActive)
            onClicked: App.connections.rescanAll()
        }
    }

    RowLayout {
        visible: page.hostCount > 0
        spacing: Tokens.s4
        Layout.fillWidth: true

        Label {
            text: qsTr("Pairing is one-time. After this, Dish reconnects to it by itself.")
            color: Theme.mutedStrong
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Kit.DishButton {
            text: qsTr("Custom connection")
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            onClicked: customConnectionDialog.openFor("auto")
        }
        Kit.DishButton {
            text: qsTr("Rescan")
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            enabled: !(App.connections.scanning || App.connections.moonlightScanActive)
            onClicked: App.connections.rescanAll()
        }
    }

    Pages.CustomConnectionDialog {
        id: customConnectionDialog
        onMoonlightPairingRequested: function (hostId, hostName) {
            if (page.shellApi)
                page.shellApi.openMoonlightPairing(hostId, hostName);
        }
    }
}
