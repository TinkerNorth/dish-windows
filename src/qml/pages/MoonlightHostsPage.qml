// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight destination — the inventory of GameStream HOSTS (Sunshine,
// Apollo, Wolf), the sibling of ConnectionsPage's satellite inventory. It is
// deliberately a SEPARATE page rather than a second section of Connections: the
// two host kinds pair differently, carry different capabilities, and a merged
// list would make "Pair" mean two different things in one column.
//
// Every row states its kind in words ("Moonlight host"), because the only visual
// difference from a satellite row would otherwise be the glyph.
//
// THIS SCREEN OWNS TRUST, NOT SESSIONS. Moonlight has no bidirectional liveness:
// pairing is one-time trust that only we can check, the host never notifies us,
// and a host-side unpair is discovered on the next call. So a row carries a trust
// WORD verified when the screen is entered, never a connection light. Which
// controller drives which host, what it emulates and what the host runs are all
// questions the binding flow asks, because a session belongs to a host and its
// controllers rather than to this inventory.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Moonlight hosts")

    readonly property string headerTitle: qsTr("Moonlight hosts")
    readonly property string headerSub: page.pairedCount === 0
        ? qsTr("%n found", "", page.foundCount)
        : qsTr("%n paired", "", page.pairedCount)
    readonly property string headerDot: page.pairedCount === 0 ? "muted" : "success"

    // Where a user without a host goes to get one.
    readonly property string sunshineUrl: "https://github.com/LizardByte/Sunshine"

    property var hostRows: App.moonlightHosts()
    property string currentHostId: ""
    property string currentLabel: ""
    // Bumped on every host move so the invokable-backed trust and controller
    // counts re-evaluate: a call is not a binding dependency.
    property int accounting: 0
    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null
    readonly property bool needsPriorityDiscovery: true
    readonly property bool discoveryLive: App.discoveryActive || App.moonlightScanActive

    readonly property int pairedCount: page.countWhere(true)
    readonly property int foundCount: page.countWhere(false)

    function countWhere(paired) {
        var n = 0;
        for (var i = 0; i < page.hostRows.length; ++i)
            if (page.hostRows[i].paired === paired) n += 1;
        return n;
    }

    function refresh() {
        page.hostRows = App.moonlightHosts();
        page.accounting += 1;
    }

    // Remembered trust is re-verified on entering the screen and never polled.
    function reprobe() {
        for (var i = 0; i < page.hostRows.length; ++i)
            App.probeMoonlightHost(page.hostRows[i].id);
    }

    Component.onCompleted: {
        if (!App.moonlightScanActive)
            App.startMoonlightDiscovery();
        page.reprobe();
    }

    Connections {
        target: App
        function onStateChanged() {
            const isActive = page.StackView.view
                             ? page.StackView.status === StackView.Active
                             : page.visible;
            if (isActive && App.pairingActive && !satPairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                satPairDialog.openFor(id, name);
            }
        }
        function onMoonlightHostsChanged() { page.refresh(); }
        function onMoonlightPairingFinished(hostId, ok) { page.refresh(); }
    }

    ColumnLayout {
        id: bodyColumn
        // D-080 Law 5: single-column host list rows cap at contentMaxReading (680 px).
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : Tokens.contentMaxReading)
        spacing: Tokens.s5

        // ---- FOUND + manual add ---------------------------------------------
        GridLayout {
            Layout.fillWidth: true
            columns: bodyColumn.width < Math.round(580 * Tokens.textScale) ? 1 : 2
            columnSpacing: Tokens.s4
            rowSpacing: Tokens.s3

            Kit.SectionHeader {
                glyph: "dish-logo"
                label: qsTr("Found on network")
                Layout.fillWidth: bodyColumn.width >= Math.round(580 * Tokens.textScale)
            }

            Flow {
                Layout.fillWidth: bodyColumn.width < Math.round(580 * Tokens.textScale)
                Layout.alignment: Qt.AlignVCenter
                spacing: Tokens.s4

                Kit.LiveStat {
                    live: page.discoveryLive
                    text: page.discoveryLive ? qsTr("Searching…")
                                             : qsTr("%n found", "", page.foundCount)
                }
                Kit.DishButton {
                    visible: page.hostRows.length > 0
                    text: qsTr("Custom connection")
                    variant: Kit.DishButton.Outline
                    onClicked: customConnectionDialog.openFor("moonlight")
                }
                Kit.DishButton {
                    visible: page.hostRows.length > 0
                    text: qsTr("Scan again")
                    variant: Kit.DishButton.Outline
                    enabled: !(App.scanning || App.moonlightScanActive)
                    onClicked: App.rescanAll()
                }
            }
        }

        Kit.DishProgressBar {
            visible: page.discoveryLive
            indeterminate: true
            Layout.fillWidth: true
        }

        // Empty state reflects continuous scanning vs settled idle state cleanly.
        Kit.EmptyState {
            visible: page.hostRows.length === 0
            glyph: page.discoveryLive ? "satellite-broadcasting" : "satellite-off"
            title: page.discoveryLive
                   ? qsTr("Looking for PCs on your network…")
                   : qsTr("No Moonlight hosts found")
            body: page.discoveryLive
                  ? qsTr("Scanning your network for hosts advertising GameStream. They appear here as they answer.")
                  : qsTr("A PC shows up here once Sunshine, Apollo or Wolf is running on it and both machines are on the same network.")
            showAction: false
            Layout.fillWidth: true
            Layout.topMargin: Tokens.s5
            Layout.bottomMargin: Tokens.s5

            GridLayout {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: Tokens.s3
                columns: bodyColumn.width < Math.round(480 * Tokens.textScale) ? 1 : 3
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s3

                Kit.DishButton {
                    text: qsTr("Custom connection")
                    variant: Kit.DishButton.Outline
                    onClicked: customConnectionDialog.openFor("moonlight")
                }
                Kit.DishButton {
                    text: qsTr("Get Sunshine")
                    variant: Kit.DishButton.Outline
                    onClicked: App.openExternalUrl(page.sunshineUrl)
                }
                Kit.DishButton {
                    text: qsTr("Scan again")
                    variant: Kit.DishButton.Outline
                    enabled: !(App.scanning || App.moonlightScanActive)
                    onClicked: App.rescanAll()
                }
            }
        }

        // ---- One card per host ----------------------------------------------
        Repeater {
            model: page.hostRows

            delegate: Kit.Card {
                id: host
                required property var modelData

                readonly property string hostId: host.modelData.id
                readonly property string label: host.modelData.name
                readonly property bool paired: host.modelData.paired
                readonly property string phase: host.modelData.phase
                readonly property bool busy: host.phase === "pairing"

                readonly property string trust: page.accounting >= 0
                                                ? App.moonlightTrust(host.hostId) : ""
                readonly property int controllers: page.accounting >= 0
                                                   ? App.moonlightBoundSlotCount(host.hostId) : 0

                Layout.fillWidth: true

                Accessible.role: Accessible.ListItem
                Accessible.name: qsTr("%1, Moonlight host, %2")
                                     .arg(host.label).arg(vocab.trustText(host.trust))

                contentItem: ColumnLayout {
                    spacing: Tokens.s5

                    // ── Header: glyph, name/subtitle + wrapping meta chips ───
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.BrandGlyph {
                                glyph: "dish-logo"
                                Layout.preferredWidth: Tokens.glyphSm
                                Layout.preferredHeight: Tokens.glyphSm
                                Layout.alignment: Qt.AlignVCenter
                            }
                            ColumnLayout {
                                spacing: Tokens.s0
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter

                                Label {
                                    text: host.label
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                // The kind, in words: a glyph alone would not say it.
                                Label {
                                    text: qsTr("Moonlight host (Sunshine, Apollo or Wolf)")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.LiveStat {
                                text: host.modelData.ip
                            }
                            Kit.CapabilityChip {
                                text: linkVocab.tierText(host.modelData.tier)
                                tone: linkVocab.tierTone(host.modelData.tier)
                            }
                            Kit.CapabilityChip {
                                text: vocab.trustText(host.trust)
                                tone: vocab.trustTone(host.trust)
                            }
                            Kit.CapabilityChip {
                                visible: host.controllers > 0
                                text: qsTr("In use by %1")
                                        .arg(qsTr("%n controllers", "", host.controllers))
                                tone: Kit.CapabilityChip.Ok
                            }
                        }
                    }

                    // What a controller bound to this host will run, stated but
                    // never chosen here: the app belongs to the session, and the
                    // session belongs to the binding flow.
                    Label {
                        visible: host.paired
                        text: host.modelData.appName.length > 0
                              ? qsTr("Session · %1").arg(host.modelData.appName)
                              : qsTr("Session · whatever the host lists first")
                        color: Theme.mutedStrong
                        font.pixelSize: Tokens.textDetail
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    Kit.SlotMeter {
                        visible: host.paired
                        Layout.fillWidth: true
                        yours: host.controllers
                        elsewhere: 0
                        capacity: App.moonlightMaxControllers()
                    }

                    // ── Actions ─────────────────────────────────────────────
                    // Pair, Forget and one escape hatch. Connecting is implicit:
                    // binding a controller starts or joins the session and
                    // unbinding the last one tears it down.
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.DishButton {
                            visible: host.paired
                            text: qsTr("Open")
                            variant: Kit.DishButton.Outline
                            onClicked: if (page.shellApi) page.shellApi.openPcDetail(host.hostId, host.label)
                        }

                        Item { Layout.fillWidth: true }

                        Kit.DishButton {
                            visible: host.trust !== "paired"
                            text: qsTr("Pair")
                            variant: Kit.DishButton.Primary
                            enabled: !host.busy
                            onClicked: pairSheet.openFor(host.hostId, host.label)
                        }
                        Kit.DishButton {
                            text: "⋯"
                            variant: Kit.DishButton.Outline
                            Accessible.name: qsTr("More actions for %1").arg(host.label)
                            onClicked: {
                                page.currentHostId = host.hostId;
                                page.currentLabel = host.label;
                                hostMenu.popup();
                            }
                        }
                    }
                }
            }
        }
    }

    // ---- Host overflow ------------------------------------------------------
    Menu {
        id: hostMenu

        background: Rectangle {
            implicitWidth: Math.max(Tokens.menuMinWidth,
                                    Math.max(forgetItem.implicitWidth, quitItem.implicitWidth)
                                    + hostMenu.leftPadding + hostMenu.rightPadding)
            color: Theme.surface
            border.width: 1
            border.color: Theme.outline
            radius: Tokens.radiusButton
        }

        // The escape hatch for a host that is running something nobody here can
        // reach. /cancel answers 200 whether or not anything was running, so the
        // host is asked again afterwards rather than believed.
        MenuItem {
            id: quitItem
            text: qsTr("Quit session")

            contentItem: Text {
                text: quitItem.text
                font.pixelSize: Tokens.textSummary
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: quitItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: App.quitMoonlightApp(page.currentHostId)
        }

        MenuItem {
            id: forgetItem
            text: qsTr("Forget")

            contentItem: Text {
                text: forgetItem.text
                font.pixelSize: Tokens.textSummary
                color: Theme.error
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: forgetItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: forgetConfirm.open()
        }
    }

    Kit.ConfirmDialog {
        id: forgetConfirm
        eyebrow: qsTr("Forget")
        heading: qsTr("Forget %1?").arg(page.currentLabel)
        // Forget is UNILATERAL and the copy has to say so: the protocol has no
        // unpair verb, so the host keeps its own record of this device until a
        // human deletes it there.
        bodyText: qsTr("Dish deletes its pairing and you will need the PIN again. %1 keeps its own record of this device until you remove it there.").arg(page.currentLabel)
        acceptText: qsTr("Forget")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            App.forgetMoonlightHost(page.currentHostId);
            forgetConfirm.close();
        }
    }

    CustomConnectionDialog {
        id: customConnectionDialog
        onMoonlightPairingRequested: function (hostId, hostName) {
            pairSheet.openFor(hostId, hostName);
        }
    }
    MoonlightPairDialog { id: pairSheet }
    PairingDialog { id: satPairDialog }

    // ---- Tokens to localized copy -------------------------------------------
    // Shared with the destination step and the binding editor, so the three
    // surfaces that show a trust chip cannot drift apart on what it says.
    MoonlightVocabulary { id: vocab }
    LinkVocabulary { id: linkVocab }
}
