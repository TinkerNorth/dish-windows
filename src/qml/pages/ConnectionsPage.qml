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

    readonly property int pairedCount: savedGrid.count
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

    function applyPendingCustomPrefill() {
        if (!page.shellApi || typeof page.shellApi.consumeCustomPrefill !== "function")
            return;
        const prefill = page.shellApi.consumeCustomPrefill();
        if (prefill)
            customConnectionDialog.openPrefilled(
                prefill.transport, prefill.address, prefill.name, Number(prefill.udpPort || 0));
    }

    // In-place synced ListModels keep PC cards stable across telemetry and
    // foreground discovery sweeps (D-82 + D-84.4).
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
            if (!entry.paired)
                foundDetails.push(entry);
        }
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

            SavedConnectionGrid {
                id: savedGrid
                Layout.fillWidth: true
                shellApi: page.shellApi
                satellitePairing: pairDialog
                moonlightPairing: moonlightPairDialog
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
                                return savedGrid.pcContextMenu({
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
                                return savedGrid.pcContextMenu({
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
                                savedGrid.runPcContextAction({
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
}
