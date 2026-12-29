// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 app shell (D-63, D-65, D-69):
// - 4-place navigation rail: Home, Controllers, Connections, Settings (Support Dish
//   lives last inside Settings > About and Support Dish).
// - Reactive rail auto-collapse to 48 px whenever content space falls below
//   max(cardWidth(s), 640), while preserving manual pin when wide.
// - Shortcuts: Ctrl+1..Ctrl+4, Ctrl+N (Setup), Ctrl+, (Settings), F6, Alt+Left.
// - Multi-PC header session pill + SessionPopover flyout and global Mic chip.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import Dish.Chrome
import Dish.Kit.Face as Face
import "kit" as Kit

Item {
    id: shell

    // Dish 1.0 canonical 4-place navigation (D-63).
    readonly property var destinations: [
        { key: "home",        label: qsTr("Home"),        glyph: "dish-logo", source: "pages/HomePage.qml" },
        { key: "controllers", label: qsTr("Controllers"), glyph: "pad",       source: "pages/ControllersPage.qml" },
        { key: "connections", label: qsTr("Connections"), glyph: "satellite", source: "pages/ConnectionsPage.qml" },
        { key: "settings",    label: qsTr("Settings"),    glyph: "gear",      source: "pages/SettingsPage.qml" }
    ]

    property int currentIndex: 0
    // Retained top-level tabs: Home loads immediately; the other three stay
    // unloaded until first visit and remain alive once instantiated so tab
    // switches avoid destroying and recreating entire page trees.
    property bool homeVisited: true
    property bool controllersVisited: false
    property bool connectionsVisited: false
    property bool settingsVisited: false
    // D-080 Law 1 (amending D-65): monotonic reactive rail auto-collapse.
    // Reading Tokens.textScale registers a live QML binding dependency so scale
    // changes re-evaluate autoCollapsed immediately.
    readonly property bool autoCollapsed:
        Tokens.textScale > 0
        && Tokens.shouldAutoCollapseRail(Math.round(shell.width), Tokens.s8)
    readonly property bool collapsed: App.railCollapsed || shell.autoCollapsed

    property string currentTitle: destinations[0].label
    property var pendingCustomPrefill: null
    property string pendingRelayHost: ""
    property string pendingRelayCode: ""
    property string pendingRelayName: ""
    property bool modalDialogOpen: false
    property bool shellInteractive: true
    property var _focusStack: []
    readonly property Window hostWindow: Window.window
    readonly property Item hostOverlay: Overlay.overlay
    readonly property bool hasPendingDraft: Boolean(shell._cur && shell._cur.blocksLeave === true)
    readonly property string activeLivePcName: String(shell.sessionSummary.activeLabel || "")
    readonly property bool hasActiveStream: Boolean(shell.sessionSummary.hasActiveStream)
    readonly property bool pairingDialogOpen: shellPairDialog.visible || shellMoonlightPairDialog.visible
    readonly property string activePairingServerId: shellPairDialog.visible
        ? shellPairDialog.serverId
        : (shellMoonlightPairDialog.visible ? shellMoonlightPairDialog.hostId : "")

    signal pairingDialogClosed(string serverId, bool approved)

    function closeTopOverlayPopup() {
        const ov = shell.hostOverlay;
        if (!ov)
            return false;
        const kids = ov.children;
        let topPopup = null;
        let topZ = -1e9;
        for (let i = 0; i < kids.length; ++i) {
            const c = kids[i];
            if (!c || !c.visible)
                continue;
            const p = c.parent;
            if (c.opened === true && typeof c.close === "function" && c.z >= topZ) {
                topZ = c.z;
                topPopup = c;
            } else if (p && p.opened === true && typeof p.close === "function" && p.z >= topZ) {
                topZ = p.z;
                topPopup = p;
            }
        }
        if (topPopup !== null) {
            topPopup.close();
            return true;
        }
        return false;
    }

    function popWithFocusRestore() {
        contentStack.pop();
        const prevFocus = shell._focusStack.length > 0 ? shell._focusStack.pop() : null;
        if (prevFocus && prevFocus.visible && prevFocus.enabled
                && typeof prevFocus.forceActiveFocus === "function") {
            Qt.callLater(function () {
                if (prevFocus && prevFocus.visible)
                    prevFocus.forceActiveFocus(Qt.BacktabFocusReason);
            });
        }
    }

    // Centralized Back unwinding for keyboard, gamepad B, and mouse back.
    function handleBack() {
        if (sessionPopover.opened) {
            sessionPopover.close();
            return true;
        }
        if (shellPairDialog.visible) {
            shellPairDialog.close();
            return true;
        }
        if (shellMoonlightPairDialog.visible) {
            shellMoonlightPairDialog.close();
            return true;
        }
        if (pairRelayDialog.visible) {
            pairRelayDialog.close();
            return true;
        }
        if (shell.closeTopOverlayPopup()) {
            return true;
        }
        if (shell._cur && typeof shell._cur.handleGamepadBack === "function"
                && shell._cur.handleGamepadBack()) {
            return true;
        }
        if (shell.backVisible) {
            shell.requestNavigation(function () { shell.popWithFocusRestore(); });
            return true;
        }
        return false;
    }

    function openSatellitePairing(serverId, serverName) {
        if (!serverId || serverId.length === 0)
            return;
        shellPairDialog.openFor(serverId, serverName || serverId);
    }

    function openMoonlightPairing(hostId, hostName) {
        if (!hostId || hostId.length === 0)
            return;
        if (shellMoonlightPairDialog.visible && shellMoonlightPairDialog.hostId === hostId)
            return;
        shellMoonlightPairDialog.openFor(hostId, hostName || hostId);
    }

    function consumeCustomPrefill() {
        const out = shell.pendingCustomPrefill;
        shell.pendingCustomPrefill = null;
        return out;
    }

    function openDiagnostics() {
        shell.requestNavigation(function () {
            shell.selectDestination(3);
            shell.pushDetail("pages/DiagnosticsPage.qml", qsTr("Diagnostics"), {});
        });
    }

    // Routes allowlisted dish:// deep links through requestNavigation (N-12, N-14).
    function openDeepLink(route) {
        if (!route || !route.target)
            return;
        const target = String(route.target);
        const entityId = String(route.id || "");
        shell.requestNavigation(function () {
            if (target === "home") {
                shell.selectDestination(0);
            } else if (target === "binding") {
                shell.selectDestination(0);
                if (entityId.length > 0) {
                    const liveSlotId = App.controllers.resolveLiveSlotId(entityId) || entityId;
                    const slotDetail = App.controllers.slotDetail(liveSlotId);
                    if (slotDetail && String(slotDetail.slotId || "").length > 0
                            && Boolean(slotDetail.bound)) {
                        shell.openBindingEditor(liveSlotId, "");
                    } else {
                        shell.toast(qsTr("That binding isn’t active right now."), "warning");
                    }
                }
            } else if (target === "controllers") {
                shell.selectDestination(1);
            } else if (target === "controller") {
                shell.selectDestination(1);
                if (entityId.length > 0) {
                    const liveSlotId = App.controllers.resolveLiveSlotId(entityId) || entityId;
                    const slotDetail = App.controllers.slotDetail(liveSlotId);
                    if (slotDetail && String(slotDetail.slotId || "").length > 0) {
                        shell.openControllerDetail(liveSlotId, String(slotDetail.name || ""));
                    } else {
                        shell.toast(qsTr("That controller isn’t connected right now."), "warning");
                    }
                }
            } else if (target === "connections") {
                shell.selectDestination(2);
            } else if (target === "pc") {
                shell.selectDestination(2);
                if (entityId.length > 0) {
                    const detail = App.connections.pcDetail(entityId);
                    if (detail && String(detail.id || "").length > 0) {
                        shell.openPcDetail(entityId, String(detail.label || ""));
                    } else {
                        shell.toast(qsTr("That PC isn’t in Dish right now."), "warning");
                    }
                }
            } else if (target === "settings") {
                shell.selectDestination(3);
            } else if (target === "diagnostics") {
                shell.selectDestination(3);
                shell.pushDetail("pages/DiagnosticsPage.qml", qsTr("Diagnostics"), {});
            } else if (target === "setup") {
                shell.openSetupWizard(entityId);
            } else if (target === "scan") {
                shell.selectDestination(2);
                App.connections.rescanAll();
            } else if (target === "customConnection") {
                shell.pendingCustomPrefill = {
                    transport: String(route.transport || "satellite"),
                    address: String(route.address || ""),
                    name: String(route.name || ""),
                    udpPort: Number(route.udpPort || 0)
                };
                shell.selectDestination(2);
                if (shell._cur && typeof shell._cur.applyPendingCustomPrefill === "function")
                    shell._cur.applyPendingCustomPrefill();
            } else if (target === "pairRelay") {
                // Zero-auto-mutation: always prompt explicit confirmation before relaying.
                shell.pendingRelayHost = String(route.host || "");
                shell.pendingRelayCode = String(route.code || "");
                shell.pendingRelayName = String(route.name || "");
                if (shell.pendingRelayHost.length > 0 && shell.pendingRelayCode.length > 0)
                    pairRelayDialog.open();
            }
        });
    }

    function isTextInputFocused() {
        const win = shell.hostWindow;
        const item = win ? win.activeFocusItem : null;
        return item !== null && item["cursorPosition"] !== undefined && !item["readOnly"];
    }

    function focusFirstHeaderControl() {
        const controls = [backChevron, addBinding, sessionDisclosure, sessionPill,
                          configureKeepAwakeBtn, micChip];
        for (let i = 0; i < controls.length; ++i) {
            if (controls[i] && controls[i].visible && controls[i].enabled) {
                controls[i].forceActiveFocus(Qt.TabFocusReason);
                return true;
            }
        }
        return false;
    }

    function hasFocusableHeaderControl() {
        return (backChevron.visible && backChevron.enabled)
               || (addBinding.visible && addBinding.enabled)
               || (sessionDisclosure.visible && sessionDisclosure.enabled)
               || (sessionPill.visible && sessionPill.enabled)
               || (configureKeepAwakeBtn.visible && configureKeepAwakeBtn.enabled)
               || (micChip.visible && micChip.enabled);
    }

    function cyclePane(delta) {
        const panes = [];
        if (rail.visible)
            panes.push("rail");
        if (shell.hasFocusableHeaderControl())
            panes.push("header");
        panes.push("content");
        let currentPane = "content";
        if (rail.visible && shell.railFocused)
            currentPane = "rail";
        else if (shell.headerFocused)
            currentPane = "header";
        const idx = Math.max(0, panes.indexOf(currentPane));
        const nextIdx = (idx + delta + panes.length) % panes.length;
        const target = panes[nextIdx];
        if (target === "rail") {
            railHome.forceActiveFocus(Qt.TabFocusReason);
        } else if (target === "header") {
            shell.focusFirstHeaderControl();
        } else if (shell._cur) {
            shell._cur.forceActiveFocus(Qt.TabFocusReason);
        }
    }

    function refreshModalDeferred() {
        const ov = shell.hostOverlay;
        if (!ov) {
            shell.modalDialogOpen = false;
            return;
        }
        const kids = ov.children;
        let found = false;
        for (let i = 0; i < kids.length; ++i) {
            const child = kids[i];
            if (child && child.visible && child.objectName === "dishModalScrim") {
                found = true;
                break;
            }
        }
        shell.modalDialogOpen = found;
    }

    function selectDestination(index) {
        if (index < 0 || index >= shell.destinations.length)
            return;
        if (index === 0)
            shell.homeVisited = true;
        else if (index === 1)
            shell.controllersVisited = true;
        else if (index === 2)
            shell.connectionsVisited = true;
        else if (index === 3)
            shell.settingsVisited = true;

        if (index === shell.currentIndex && contentStack.depth <= 1)
            return;
        if (contentStack.depth > 1) {
            shell._focusStack = [];
            contentStack.pop(null);
        }
        shell.currentIndex = index;
        shell.currentTitle = shell.destinations[index].label;
    }

    function pushDetail(url, title, props) {
        const win = shell.hostWindow;
        shell._focusStack.push(win ? win.activeFocusItem : null);
        shell.currentTitle = title;
        contentStack.push(Qt.resolvedUrl(url), props || {});
    }

    function openPcDetail(pcId, title, scrollToScreen) {
        shell.pushDetail("pages/PcDetailPage.qml", title || qsTr("PC"),
                         { pcId: pcId || "", scrollToScreen: Boolean(scrollToScreen) });
    }

    function openAppLibrary(pcId, title) {
        shell.pushDetail("pages/AppLibraryPage.qml", qsTr("All apps"),
                         { pcId: pcId || "", pcLabel: title || qsTr("PC") });
    }

    function openControllerDetail(slotId, title) {
        if (contentStack.depth > 1 && shell._cur && shell._cur.objectName === "editBindingPage") {
            shell.currentTitle = title || qsTr("Controller");
            contentStack.replace(Qt.resolvedUrl("pages/ControllerPage.qml"), { slotId: slotId || "" });
            return;
        }
        shell.pushDetail("pages/ControllerPage.qml", title || qsTr("Controller"), { slotId: slotId || "" });
    }

    function openBindingEditor(slotId, hostId) {
        if (contentStack.depth > 1 && shell._cur && shell._cur.objectName === "controllerPage") {
            shell.currentTitle = qsTr("Edit binding");
            contentStack.replace(Qt.resolvedUrl("pages/EditBindingPage.qml"),
                                 { slotId: slotId || "", preselectedConnectionId: hostId || "" });
            return;
        }
        shell.pushDetail("pages/EditBindingPage.qml", qsTr("Edit binding"),
                         { slotId: slotId || "", preselectedConnectionId: hostId || "" });
    }

    function openSetupWizard(slotId) {
        // Defer switching the underlying tab until the wizard finishes so cancelling
        // returns the user to whichever tab they opened Setup from.
        shell.pushDetail("wizard/SetupWizardPage.qml", qsTr("Set up Dish"),
                         { seedSlotId: slotId || "" });
    }

    function requestNavigation(action) {
        const cur = shell._cur;
        if (cur && cur.blocksLeave === true && typeof cur.requestLeave === "function")
            cur.requestLeave(action);
        else
            action();
    }

    function toast(message, severity, actionLabel, onAction, onDismissed) {
        toastHost.show(message, severity, actionLabel, onAction, onDismissed);
    }

    readonly property var activeTabItem: shell.currentIndex === 0 ? homeTabLoader.item
                                       : shell.currentIndex === 1 ? controllersTabLoader.item
                                       : shell.currentIndex === 2 ? connectionsTabLoader.item
                                       : settingsTabLoader.item
    readonly property var _cur: contentStack.depth > 1
                                ? contentStack.currentItem : shell.activeTabItem
    readonly property string headerTitle: _cur && _cur.headerTitle !== undefined
                                          ? _cur.headerTitle : currentTitle
    readonly property string headerSub: _cur && _cur.headerSub !== undefined ? _cur.headerSub : ""
    readonly property string headerProgress: _cur && _cur.headerProgress !== undefined
                                             ? _cur.headerProgress : ""
    readonly property string headerDot: _cur && _cur.headerDot !== undefined ? _cur.headerDot : ""

    // Re-evaluated whenever state, connections, or Moonlight hosts change.
    property int sessionRevision: 0
    readonly property var sessionSummary: shell.sessionRevision >= 0 ? App.connections.sessionHeaderSummary() : ({})
    readonly property string sessionStateToken: String(shell.sessionSummary.stateToken || "idle")
    readonly property int sessionLiveCount: Number(shell.sessionSummary.liveCount || 0)
    readonly property bool hasSessions: shell.sessionSummary.entries?.length > 0
    property bool sessionCompact: false
    onHasSessionsChanged: if (!shell.hasSessions) shell.sessionCompact = false
    readonly property string headerPillText: {
        const st = shell.sessionStateToken;
        if (st === "streaming") {
            const name = String(shell.sessionSummary.activeLabel || "");
            if (App.keepAwakeReach === "display")
                return name.length > 0 ? qsTr("%1 · display awake").arg(name) : qsTr("Streaming · display awake");
            if (App.keepAwakeReach === "system")
                return name.length > 0 ? qsTr("%1 · PC awake").arg(name) : qsTr("Streaming · PC awake");
            return name.length > 0 ? qsTr("%1 · streaming").arg(name) : qsTr("Streaming");
        }
        if (st === "multiLive")
            return qsTr("%n PCs live", "", shell.sessionLiveCount);
        if (st === "connectedIdle")
            return qsTr("%1 · connected").arg(String(shell.sessionSummary.activeLabel || qsTr("PC")));
        if (st === "warning")
            return qsTr("Connection issue");
        if (st === "error")
            return qsTr("Needs attention");
        if (st === "connecting")
            return qsTr("Connecting…");
        return "";
    }

    readonly property bool backVisible: contentStack.depth > 1
                                        && !(_cur && _cur.suppressBack === true)

    readonly property bool updateBadgeVisible: App.updates.updatePhase === "available"
                                               || App.updates.updatePhase === "ready"

    readonly property bool railFocused: railHome.activeFocus || railControllers.activeFocus
                                        || railConnections.activeFocus || railAdd.activeFocus
                                        || railSettings.activeFocus
    readonly property bool headerFocused: backChevron.activeFocus || addBinding.activeFocus
                                          || sessionDisclosure.activeFocus
                                          || sessionPill.activeFocus
                                          || configureKeepAwakeBtn.activeFocus || micChip.activeFocus

    readonly property bool telemetryNeeded: shell.visible
        && (App.controllers.streamingSlotCount > 0
            || (shell._cur && shell._cur["needsLiveTelemetry"] === true))
    onTelemetryNeededChanged: App.diagnostics.setTelemetryActive(shell.telemetryNeeded)

    readonly property bool priorityDiscoveryNeeded: shell.visible
        && Boolean(shell._cur && shell._cur["needsPriorityDiscovery"] === true)
    onPriorityDiscoveryNeededChanged: App.connections.setPriorityDiscoveryActive(shell.priorityDiscoveryNeeded)

    Component.onCompleted: {
        App.diagnostics.setTelemetryActive(shell.telemetryNeeded);
        App.connections.setPriorityDiscoveryActive(shell.priorityDiscoveryNeeded);
        shell.refreshModalDeferred();
    }

    Connections {
        target: shell.hostOverlay
        function onChildrenChanged() { shell.refreshModalDeferred(); }
    }

    Connections {
        target: shell.hostWindow
        function onActiveFocusItemChanged() { shell.refreshModalDeferred(); }
    }

    Connections {
        target: App.gamepadNav
        function onPreviousTabRequested() {
            if (!App.handheldMode || shell.modalDialogOpen || App.play.playWindowOpen)
                return;
            const prev = (shell.currentIndex - 1 + shell.destinations.length) % shell.destinations.length;
            shell.requestNavigation(function () { shell.selectDestination(prev); });
        }
        function onNextTabRequested() {
            if (!App.handheldMode || shell.modalDialogOpen || App.play.playWindowOpen)
                return;
            const next = (shell.currentIndex + 1) % shell.destinations.length;
            shell.requestNavigation(function () { shell.selectDestination(next); });
        }
        function onBackPressed() {
            if (!App.handheldMode || App.play.playWindowOpen)
                return;
            shell.handleBack();
        }
        function onSecondaryPressed() {
            if (!App.handheldMode || shell.modalDialogOpen || App.play.playWindowOpen)
                return;
            if (shell._cur && typeof shell._cur.handleGamepadSecondary === "function"
                    && shell._cur.handleGamepadSecondary())
                return;
            if (shell.currentIndex === 2 && contentStack.depth <= 1)
                App.connections.rescanAll();
        }
        function onTertiaryPressed() {
            if (!App.handheldMode || shell.modalDialogOpen || App.play.playWindowOpen)
                return;
            if (shell._cur && typeof shell._cur.handleGamepadTertiary === "function")
                shell._cur.handleGamepadTertiary();
        }
    }

    Connections {
        target: App.connections
        function onStateChanged() {
            shell.sessionRevision += 1;
            if (App.connections.pairingActive) {
                const name = App.connections.pairingServerName;
                const id = App.connections.pairingServerId;
                App.connections.clearPairingTarget();
                shell.openSatellitePairing(id, name);
            }
        }
        function onMoonlightHostsChanged() { shell.sessionRevision += 1; }
    }
    Connections {
        target: App.connections.connectionModel
        function onNonLatencyChanged() { shell.sessionRevision += 1; }
    }

    // ── Dish 1.0 desktop keyboard shortcuts (D-63, D-65) ────────────────────
    Shortcut {
        sequence: "Ctrl+1"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.requestNavigation(function () { shell.selectDestination(0); })
    }
    Shortcut {
        sequence: "Ctrl+2"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.requestNavigation(function () { shell.selectDestination(1); })
    }
    Shortcut {
        sequence: "Ctrl+3"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.requestNavigation(function () { shell.selectDestination(2); })
    }
    Shortcut {
        sequence: "Ctrl+4"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.requestNavigation(function () { shell.selectDestination(3); })
    }
    Shortcut {
        sequence: "Ctrl+N"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.requestNavigation(function () { shell.openSetupWizard(""); })
    }
    Shortcut {
        sequence: "Ctrl+,"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.requestNavigation(function () { shell.selectDestination(3); })
    }
    Shortcut {
        sequence: "F5"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: App.connections.rescanAll()
    }
    Shortcut {
        sequence: "Ctrl+R"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: App.connections.rescanAll()
    }
    Shortcut {
        sequence: "F6"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.cyclePane(1)
    }
    Shortcut {
        sequence: "Shift+F6"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.cyclePane(-1)
    }
    Shortcut {
        sequence: "Alt+Left"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: shell.handleBack()
    }
    Shortcut {
        sequence: "Backspace"
        enabled: shell.shellInteractive && !shell.modalDialogOpen && !shell.isTextInputFocused()
        onActivated: shell.handleBack()
    }
    Shortcut {
        sequence: "Esc"
        enabled: shell.shellInteractive && !shell.modalDialogOpen
        onActivated: {
            if (sessionPopover.opened) {
                sessionPopover.close();
            } else if (shell.closeTopOverlayPopup()) {
                return;
            } else if (shell._cur && typeof shell._cur.handleGamepadBack === "function") {
                shell._cur.handleGamepadBack();
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        // D-100 Windows Gaming Handheld 48 px top LB/RB navigation bar with
        // folded window controls so vertical chrome stays <= 28% at 560 px.
        Kit.HandheldNavBar {
            id: handheldNavBar
            objectName: "handheldNavBar"
            visible: App.handheldMode
            showWindowControls: true
            Layout.fillWidth: true
            destinations: shell.destinations
            currentIndex: shell.currentIndex
            prevTabGlyph: App.gamepadNav ? App.gamepadNav.prevTabGlyph : "LB"
            nextTabGlyph: App.gamepadNav ? App.gamepadNav.nextTabGlyph : "RB"
            onTabSelected: function (index) {
                shell.requestNavigation(function () { shell.selectDestination(index); });
            }
            onMinimizeRequested: {
                if (shell.hostWindow)
                    shell.hostWindow.showMinimized();
            }
            onCloseRequested: {
                if (shell.hostWindow)
                    shell.hostWindow.close();
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Tokens.s0

            // ---- Left navigation rail: 236 px labeled / 48 px compact strip (hidden in Handheld Mode). ----
            Rectangle {
                id: rail
                visible: !App.handheldMode
                Layout.fillHeight: true
                Layout.preferredWidth: shell.collapsed ? Tokens.railCompact : Tokens.railExpanded
                color: Theme.surface
                clip: true

            Behavior on Layout.preferredWidth {
                NumberAnimation {
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                    easing.type: Easing.OutCubic
                }
            }

            Rectangle {
                anchors.right: parent.right
                width: 1
                height: parent.height
                color: Theme.outline
            }

            component RailItem: ItemDelegate {
                id: railItem
                required property int destIndex
                readonly property var dest: shell.destinations[destIndex]
                readonly property bool active: destIndex === shell.currentIndex

                implicitHeight: Math.max(Tokens.navItemHeight, railLabel.implicitHeight + Tokens.s4)
                padding: Tokens.s0
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: railItem.dest.label

                onClicked: shell.requestNavigation(function () {
                    shell.selectDestination(railItem.destIndex);
                })

                Kit.DishToolTip {
                    id: railTip
                    visible: (railItem.hovered || railItem.visualFocus) && shell.collapsed
                    delay: 500
                    text: railItem.dest.label
                    x: railItem.width + Tokens.s3
                    y: (railItem.height - railTip.implicitHeight) / 2
                }

                background: Rectangle {
                    radius: Tokens.radiusChip
                    color: railItem.active ? Theme.primaryFill
                         : railItem.hovered ? Theme.primaryHover
                         : "transparent"
                    border.width: railItem.visualFocus || (Theme.contrastThemeActive && railItem.active) ? 1 : 0
                    border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.primary

                    Rectangle {
                        visible: railItem.active
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: Tokens.glyphSm
                        radius: Tokens.radiusBar
                        color: Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.primary
                    }

                    Face.FocusFace {
                        anchors.fill: parent
                        active: railItem.visualFocus
                        cornerRadius: Tokens.radiusChip
                        contrastThemeActive: Theme.contrastThemeActive
                        ringColor: Theme.focusRing
                        innerColor: Theme.surface
                    }
                }

                contentItem: Item {
                    clip: true
                    Kit.BrandGlyph {
                        glyph: railItem.dest.glyph
                        width: Tokens.glyphSm
                        height: Tokens.glyphSm
                        anchors.verticalCenter: parent.verticalCenter
                        x: (Tokens.railCompact - Tokens.s4) / 2 - width / 2
                    }
                    Label {
                        id: railLabel
                        text: railItem.dest.label
                        color: railItem.active
                             ? (Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.onSurface)
                             : Theme.muted
                        font.pixelSize: Tokens.textBody
                        font.weight: railItem.active ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: Tokens.railCompact - Tokens.s4
                        anchors.right: parent.right
                        anchors.rightMargin: Tokens.s4
                        opacity: shell.collapsed ? 0 : 1
                        visible: opacity > 0
                        Behavior on opacity {
                            NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                        }
                    }
                    Rectangle {
                        visible: railItem.destIndex === 3 && shell.updateBadgeVisible
                        width: Tokens.s3
                        height: Tokens.s3
                        radius: width / 2
                        color: App.updates.updateRequired ? Theme.warning : Theme.primary
                        Accessible.ignored: true
                        x: (Tokens.railCompact - Tokens.s4) / 2 + Tokens.glyphSm / 2 - width / 2
                        y: (parent.height - Tokens.glyphSm) / 2 - height / 2
                    }
                }
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: Tokens.s2
                anchors.bottomMargin: Tokens.s4
                anchors.leftMargin: Tokens.s2
                anchors.rightMargin: Tokens.s2
                spacing: Tokens.s0

                RailItem { id: railHome;        destIndex: 0; Layout.fillWidth: true; Layout.margins: Tokens.s1 }
                RailItem { id: railControllers; destIndex: 1; Layout.fillWidth: true; Layout.margins: Tokens.s1 }
                RailItem { id: railConnections; destIndex: 2; Layout.fillWidth: true; Layout.margins: Tokens.s1 }

                Item { Layout.fillHeight: true }

                AbstractButton {
                    id: railAdd
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s3
                    Layout.rightMargin: Tokens.s3
                    Layout.topMargin: Tokens.s1
                    Layout.bottomMargin: Tokens.s4
                    implicitHeight: Math.max(Tokens.minTouch, railAddLabel.implicitHeight + Tokens.s4)
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus

                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Add a controller")

                    onClicked: shell.requestNavigation(function () { shell.openSetupWizard(""); })

                    background: Rectangle {
                        radius: Tokens.radiusButton
                        color: railAdd.down ? Theme.accentWash24
                             : railAdd.hovered ? Theme.primaryPress
                             : Theme.primaryFill
                        border.width: 1
                        border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.primary

                        Face.FocusFace {
                            anchors.fill: parent
                            active: railAdd.visualFocus
                            cornerRadius: Tokens.radiusButton
                            contrastThemeActive: Theme.contrastThemeActive
                            ringColor: Theme.focusRing
                            innerColor: Theme.surface
                        }
                    }
                    contentItem: Item {
                        clip: true
                        Text {
                            text: "+"
                            color: Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.primary
                            font.pixelSize: Tokens.textHeading
                            anchors.verticalCenter: parent.verticalCenter
                            x: (Tokens.railCompact - Tokens.s6) / 2 - width / 2
                        }
                        Label {
                            id: railAddLabel
                            text: qsTr("Add a controller")
                            color: Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.primary
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: Tokens.railCompact - Tokens.s6
                            anchors.right: parent.right
                            anchors.rightMargin: Tokens.s3
                            opacity: shell.collapsed ? 0 : 1
                            visible: opacity > 0
                            Behavior on opacity {
                                NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                            }
                        }
                    }

                    Kit.DishToolTip {
                        id: railAddTip
                        visible: (railAdd.hovered || railAdd.visualFocus) && shell.collapsed
                        delay: 500
                        text: qsTr("Add a controller (Ctrl+N)")
                        x: railAdd.width + Tokens.s3
                        y: (railAdd.height - railAddTip.implicitHeight) / 2
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s2
                    Layout.rightMargin: Tokens.s2
                    Layout.topMargin: Tokens.s2
                    Layout.bottomMargin: Tokens.s2
                    implicitHeight: 1
                    color: Theme.outline
                }

                RailItem { id: railSettings; destIndex: 3; Layout.fillWidth: true; Layout.margins: Tokens.s1 }

                Label {
                    text: qsTr("Dish %1").arg(App.appVersion)
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textMonoDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s4
                    Layout.rightMargin: Tokens.s4
                    Layout.topMargin: Tokens.s3
                    Layout.bottomMargin: Tokens.s1
                    opacity: shell.collapsed ? 0 : 1
                    visible: opacity > 0
                    Behavior on opacity {
                        NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                    }
                }
            }
        }

        // ---- Content column: per-page header + StackView. ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Tokens.s0

            ColumnLayout {
                id: headerColumn
                Layout.fillWidth: true
                Layout.leftMargin: Tokens.pageInset
                Layout.rightMargin: Tokens.pageInset
                Layout.topMargin: Tokens.s5
                Layout.bottomMargin: Tokens.s2
                spacing: Tokens.s2
                readonly property bool stackedHeader:
                    headerColumn.width < Math.round(620 * Tokens.textScale)

                GridLayout {
                    id: titleRow
                    Layout.fillWidth: true
                    readonly property bool stacked: headerColumn.stackedHeader
                    columns: (titleRow.stacked ? 1 : 2) + (addBinding.visible ? 1 : 0)
                    columnSpacing: Tokens.s6
                    rowSpacing: Tokens.s3

                    RowLayout {
                        Layout.fillWidth: headerColumn.stackedHeader || !headerBadgesFlow.visible
                        Layout.maximumWidth: headerColumn.width
                        Layout.alignment: Qt.AlignVCenter
                        spacing: Tokens.s4

                        AbstractButton {
                            id: backChevron
                            visible: shell.backVisible
                            implicitWidth: Tokens.minTouch
                            implicitHeight: Tokens.minTouch
                            hoverEnabled: true
                            focusPolicy: Qt.StrongFocus

                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Back")

                            onClicked: shell.handleBack()

                            background: Item {
                                Face.FocusFace {
                                    anchors.fill: parent
                                    active: backChevron.visualFocus
                                    cornerRadius: Tokens.radiusChip
                                    contrastThemeActive: Theme.contrastThemeActive
                                    ringColor: Theme.focusRing
                                    innerColor: Theme.surface
                                }
                            }
                            contentItem: Text {
                                text: "‹"
                                font.family: Tokens.sansFamily
                                font.pixelSize: Tokens.textTitle
                                color: backChevron.hovered ? Theme.primary : Theme.muted
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        Label {
                            id: titleLabel
                            text: shell.headerTitle
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textTitle
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            Layout.minimumWidth: addBinding.visible ? implicitWidth : 0
                        }
                    }

                    // Keep the Home action in the title row when sessions wrap below it.
                    Kit.OutlineButton {
                        id: addBinding
                        readonly property string label: shell._cur && shell._cur.headerAddBinding !== undefined
                                                        ? shell._cur.headerAddBinding : ""
                        readonly property bool plusOnly: titleRow.width < titleLabel.implicitWidth
                            + titleRow.columnSpacing + labelMetrics.advanceWidth + leftPadding + rightPadding
                        visible: label.length > 0
                        Layout.row: 0
                        Layout.column: titleRow.stacked || !shell.hasSessions ? 1 : 2
                        Layout.minimumWidth: Math.max(Tokens.minTouch, implicitWidth)
                        Layout.minimumHeight: Tokens.minTouch
                        size: Kit.DishButton.Small
                        text: addBinding.plusOnly ? "+" : addBinding.label
                        Accessible.name: addBinding.label
                        onClicked: shell.openSetupWizard("")

                        TextMetrics {
                            id: labelMetrics
                            font: addBinding.font
                            text: addBinding.label
                        }
                        Kit.DishToolTip {
                            visible: addBinding.plusOnly && (addBinding.hovered || addBinding.visualFocus)
                            text: addBinding.label
                        }
                    }

                    // Multi-PC header session pill, keep-awake shortcut, and global Mic chip;
                    // wrapped in Flow so narrow/scaled headers never clip or overlap.
                    Flow {
                        id: headerBadgesFlow
                        Layout.row: titleRow.stacked ? 1 : 0
                        Layout.column: titleRow.stacked ? 0 : 1
                        Layout.columnSpan: titleRow.stacked && addBinding.visible ? 2 : 1
                        visible: shell.hasSessions
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: Tokens.s4

                        Kit.SessionDisclosure {
                            id: sessionDisclosure
                            visible: shell.hasSessions
                            compactMode: shell.sessionCompact
                            summary: shell.headerPillText
                            onClicked: {
                                sessionPopover.close();
                                shell.sessionCompact = !shell.sessionCompact;
                            }
                        }

                        AbstractButton {
                            id: sessionPill
                            visible: shell.hasSessions && !shell.sessionCompact
                            leftPadding: Tokens.s4
                            rightPadding: Tokens.s4
                            topPadding: Tokens.s1
                            bottomPadding: Tokens.s1
                            implicitWidth: Math.min(
                                sessionPillRow.implicitWidth + sessionPill.leftPadding + sessionPill.rightPadding,
                                Math.max(Tokens.s24 * 2, headerBadgesFlow.width))
                            implicitHeight: Math.max(
                                Tokens.minTouch,
                                sessionPillRow.implicitHeight + sessionPill.topPadding + sessionPill.bottomPadding)
                            hoverEnabled: true
                            focusPolicy: Qt.StrongFocus

                            Accessible.role: Accessible.Button
                            Accessible.name: shell.headerPillText

                            onVisibleChanged: if (!sessionPill.visible) sessionPopover.close()
                            onClicked: sessionPopover.opened ? sessionPopover.close() : sessionPopover.open()

                            background: Item {
                                Rectangle {
                                    anchors.fill: parent
                                    radius: Tokens.radiusPill
                                    color: Theme.contrastThemeActive
                                         ? Theme.surface
                                         : shell.sessionStateToken === "error" ? Theme.errorFill
                                         : shell.sessionStateToken === "warning" ? Theme.warningFill
                                         : shell.sessionStateToken === "connecting" ? Theme.primaryFill
                                         : Theme.sessionPillFill
                                    border.width: Theme.bandBorderWidth
                                    border.color: Theme.contrastThemeActive ? Theme.onSurface
                                                : Theme.outline
                                }
                                Face.FocusFace {
                                    anchors.fill: parent
                                    active: sessionPill.visualFocus
                                    cornerRadius: Tokens.radiusPill
                                    contrastThemeActive: Theme.contrastThemeActive
                                    ringColor: Theme.focusRing
                                    innerColor: Theme.surface
                                }
                            }

                            contentItem: RowLayout {
                                id: sessionPillRow
                                spacing: Tokens.s2

                                Kit.StatusMark {
                                    Layout.alignment: Qt.AlignVCenter
                                    stateToken: shell.sessionStateToken === "error" ? "error"
                                              : shell.sessionStateToken === "warning" ? "warning"
                                              : shell.sessionStateToken === "connecting" ? "connecting"
                                              : "live"
                                }

                                Text {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    Layout.alignment: Qt.AlignVCenter
                                    elide: Text.ElideRight
                                    text: shell.headerPillText
                                    font.pixelSize: Tokens.textDetail
                                    font.weight: Font.DemiBold
                                    color: Theme.contrastThemeActive ? Theme.onSurface
                                         : shell.sessionStateToken === "error" ? Theme.error
                                         : shell.sessionStateToken === "warning" ? Theme.warning
                                         : Theme.sessionPillText
                                }
                            }

                            Kit.SessionPopover {
                                id: sessionPopover
                                x: 0
                                y: sessionPill.height + Tokens.s2
                                summaryTitle: shell.headerPillText
                                keepAwakeReach: App.keepAwakeReach
                                entries: sessionPopover.visible ? (shell.sessionSummary.entries || []) : []
                                onOpenPcRequested: function (pcId) {
                                    shell.requestNavigation(function () { shell.openPcDetail(pcId, ""); });
                                }
                                onConnectPcRequested: function (pcId, kind) {
                                    if (kind === "moonlight")
                                        App.connections.connectMoonlightHost(pcId, "");
                                    else
                                        App.connections.reconnectConnection(pcId);
                                }
                                onDisconnectPcRequested: function (pcId, kind) {
                                    if (kind === "moonlight")
                                        App.connections.disconnectMoonlightHost(pcId);
                                    else
                                        App.connections.disconnectConnection(pcId);
                                }
                            }
                        }

                        Kit.OutlineButton {
                            id: configureKeepAwakeBtn
                            visible: shell.hasSessions && !shell.sessionCompact && App.controllers.streamingSlotCount > 0
                            size: Kit.DishButton.Small
                            text: qsTr("Configure")
                            Accessible.name: qsTr("Configure keep-awake")
                            onClicked: shell.requestNavigation(function () {
                                shell.selectDestination(3);
                            })
                        }

                        // Global microphone indicator chip (Theme.micChipLive when live, arrow cursor).
                        AbstractButton {
                            id: micChip
                            readonly property bool live: App.controllers.micIndicator === "live"
                            visible: shell.hasSessions && App.controllers.micIndicator !== "hidden"
                            implicitWidth: shell.sessionCompact ? Tokens.minTouch : Math.min(micChipText.implicitWidth + Tokens.s8,
                                                    Math.max(Tokens.s24 * 2, headerBadgesFlow.width))
                            implicitHeight: Math.max(Tokens.minTouch, micChipText.implicitHeight + Tokens.s3)
                            hoverEnabled: true
                            focusPolicy: Qt.StrongFocus

                            Accessible.role: Accessible.Button
                            Accessible.name: micChip.live
                                             ? qsTr("Microphone is live. Click to mute it.")
                                             : qsTr("Microphone muted. Click to unmute it.")

                            onClicked: App.controllers.toggleAllMics()

                            background: Item {
                                Rectangle {
                                    anchors.fill: parent
                                    radius: Tokens.radiusChip
                                    color: Theme.contrastThemeActive
                                         ? Theme.surface
                                         : (micChip.live ? Theme.errorFill : Theme.surfaceDim)
                                    border.width: Theme.bandBorderWidth
                                    border.color: Theme.contrastThemeActive ? Theme.onSurface
                                                : Theme.outline
                                }
                                Face.FocusFace {
                                    anchors.fill: parent
                                    active: micChip.visualFocus
                                    cornerRadius: Tokens.radiusChip
                                    contrastThemeActive: Theme.contrastThemeActive
                                    ringColor: Theme.focusRing
                                    innerColor: Theme.surface
                                }
                            }
                            Accessible.checked: micChip.live
                            contentItem: Item {
                                Text {
                                    anchors.fill: parent
                                    visible: !shell.sessionCompact
                                    id: micChipText
                                    text: micChip.live ? qsTr("Mic live") : qsTr("Mic muted")
                                    font.family: Tokens.monoFamily
                                    font.pixelSize: Tokens.textCaption
                                    font.letterSpacing: Tokens.sectionLetterSpacing
                                    font.capitalization: Font.AllUppercase
                                    elide: Text.ElideRight
                                    color: Theme.contrastThemeActive ? Theme.onSurface
                                         : (micChip.live ? Theme.micChipLive : Theme.mutedStrong)
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                                Kit.BrandGlyph {
                                    visible: shell.sessionCompact
                                    anchors.centerIn: parent
                                    width: Tokens.glyphSm
                                    height: Tokens.glyphSm
                                    glyph: "cap-mic"
                                    useCustomTint: true
                                    tintColor: micChip.live ? Theme.micChipLive : Theme.mutedStrong
                                }
                                Kit.DishToolTip {
                                    visible: shell.sessionCompact && (micChip.hovered || micChip.visualFocus)
                                    text: micChip.Accessible.name
                                }
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: shell.headerSub.length > 0 || shell.headerProgress.length > 0
                    spacing: Tokens.s4

                    // Page-wide discovery stays here as the inventory scrolls.
                    Label {
                        id: progressLabel
                        visible: shell.headerProgress.length > 0
                        text: shell.headerProgress
                        Accessible.ignored: true
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                        Layout.maximumWidth: Math.max(0, titleRow.width - Tokens.glyphXl - Tokens.s4)
                    }
                    Kit.DishProgressBar {
                        visible: progressLabel.visible
                        Layout.fillWidth: true
                        Layout.minimumWidth: Tokens.glyphXl
                        Layout.maximumWidth: Tokens.cardWidth
                        Accessible.role: Accessible.ProgressBar
                        Accessible.name: shell.headerProgress
                    }

                    Kit.StatusDot {
                        token: shell.headerDot
                        visible: shell.headerDot.length > 0 && shell.headerSub.length > 0
                    }
                    Label {
                        visible: shell.headerSub.length > 0
                        Layout.minimumWidth: 0
                        text: shell.headerSub
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                StackLayout {
                    id: tabStack
                    anchors.fill: parent
                    visible: contentStack.depth <= 1
                    currentIndex: shell.currentIndex

                    Loader {
                        id: homeTabLoader
                        active: shell.homeVisited
                        sourceComponent: Component {
                            HomePage { hostShellApi: shell }
                        }
                    }
                    Loader {
                        id: controllersTabLoader
                        active: shell.controllersVisited
                        sourceComponent: Component {
                            ControllersPage { hostShellApi: shell }
                        }
                    }
                    Loader {
                        id: connectionsTabLoader
                        active: shell.connectionsVisited
                        sourceComponent: Component {
                            ConnectionsPage { hostShellApi: shell }
                        }
                    }
                    Loader {
                        id: settingsTabLoader
                        active: shell.settingsVisited
                        sourceComponent: Component {
                            SettingsPage { hostShellApi: shell }
                        }
                    }
                }

                StackView {
                    id: contentStack
                    anchors.fill: parent
                    visible: contentStack.depth > 1 || contentStack.busy
                    background: null
                    readonly property var shellApi: shell
                    clip: true
                    initialItem: Item { visible: false }

                    pushEnter: Transition {
                        ParallelAnimation {
                            NumberAnimation {
                                property: "opacity"
                                from: 0
                                to: 1
                                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                easing.type: Easing.OutCubic
                            }
                            NumberAnimation {
                                property: "y"
                                from: Tokens.reducedMotion ? 0 : Tokens.s3
                                to: 0
                                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                easing.type: Easing.OutCubic
                            }
                        }
                    }
                    pushExit: Transition {
                        NumberAnimation {
                            property: "opacity"
                            from: 1
                            to: 0
                            duration: Tokens.reducedMotion ? 0 : Tokens.durInstant
                            easing.type: Easing.OutCubic
                        }
                    }
                    popEnter: Transition {
                        ParallelAnimation {
                            PropertyAction { property: "y"; value: 0 }
                            NumberAnimation {
                                property: "opacity"
                                from: 0
                                to: 1
                                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                easing.type: Easing.OutCubic
                            }
                        }
                    }
                    popExit: Transition {
                        ParallelAnimation {
                            NumberAnimation {
                                property: "opacity"
                                from: 1
                                to: 0
                                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                easing.type: Easing.OutCubic
                            }
                            NumberAnimation {
                                property: "y"
                                from: 0
                                to: Tokens.reducedMotion ? 0 : Tokens.s2
                                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                easing.type: Easing.OutCubic
                            }
                        }
                    }
                    replaceEnter: Transition {
                        ParallelAnimation {
                            PropertyAction { property: "y"; value: 0 }
                            NumberAnimation {
                                property: "opacity"
                                from: 0
                                to: 1
                                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                easing.type: Easing.OutCubic
                            }
                        }
                    }
                    replaceExit: Transition {
                        NumberAnimation {
                            property: "opacity"
                            from: 1
                            to: 0
                            duration: Tokens.reducedMotion ? 0 : Tokens.durInstant
                            easing.type: Easing.OutCubic
                        }
                    }

                    onDepthChanged: {
                        if (contentStack.depth <= 1)
                            shell.currentTitle = shell.destinations[shell.currentIndex].label;
                    }
                }
            }
        }
        }

        // D-100 Windows Gaming Handheld 36 px dynamic-family Button Prompt Bar.
        Kit.ButtonPromptBar {
            id: handheldPromptBar
            objectName: "handheldPromptBar"
            visible: App.handheldMode
            Layout.fillWidth: true
            confirmGlyph: App.gamepadNav ? App.gamepadNav.confirmGlyph : "A"
            confirmLabel: shell._cur && shell._cur.promptConfirmLabel !== undefined
                          ? shell._cur.promptConfirmLabel : qsTr("Select")
            backGlyph: App.gamepadNav ? App.gamepadNav.backGlyph : "B"
            secondaryGlyph: App.gamepadNav ? App.gamepadNav.secondaryGlyph : "X"
            secondaryLabel: shell._cur && shell._cur.promptSecondaryLabel !== undefined
                            ? shell._cur.promptSecondaryLabel
                            : (shell.currentIndex === 2 && contentStack.depth <= 1 ? qsTr("Scan") : "")
            tertiaryGlyph: App.gamepadNav ? App.gamepadNav.tertiaryGlyph : "Y"
            tertiaryLabel: shell._cur && shell._cur.promptTertiaryLabel !== undefined
                           ? shell._cur.promptTertiaryLabel : ""
            showTertiary: Boolean(shell._cur && shell._cur.promptShowTertiary === true)
            showBack: shell.backVisible
        }
    }

    Kit.NotificationToastHost {
        id: toastHost
        anchors.fill: parent
        deferred: shell.modalDialogOpen || App.apply.applyInFlight
        extraBottomMargin: {
            const cur = shell._cur;
            const key = "footer";
            const f = cur && cur[key] ? cur[key] : null;
            const footerH = (f && f.visible) ? f.height : 0;
            const promptH = handheldPromptBar.visible ? handheldPromptBar.height : 0;
            return footerH + promptH;
        }
    }
    Connections {
        target: App
        function onErrorMessage(message) { toastHost.show(message); }
        function onActionToast(message, severity, actionLabel, actionToken) {
            toastHost.show(message, severity, actionLabel,
                           function () { App.invokeToastAction(actionToken); },
                           function () { App.dismissToastAction(actionToken); });
        }
    }

    Connections {
        target: App
        function onPausedWhileLidClosed() {
            toastHost.show(qsTr("Streaming paused while the lid was closed"), "warning");
        }
    }

    Connections {
        target: App.updates
        function onUpdateNotice(token, version) {
            if (token === "ready")
                toastHost.show(qsTr("Dish %1 is ready · restart when convenient.").arg(version),
                               "success");
            else if (token === "available")
                toastHost.show(qsTr("Update available: Dish %1. See Settings to download.")
                               .arg(version), "success");
            else if (token === "unsupported")
                toastHost.show(qsTr("This version of Dish is no longer supported. Please update."),
                               "warning");
            else if (token === "updated")
                toastHost.show(qsTr("Updated to Dish %1.").arg(version), "success");
        }
    }

    // Single shell-owned pairing dialogs (D-96 pairing continuity): navigating
    // between Home, Connections, PcDetailPage, or the wizard never tears down
    // or cancels an active pairing code.
    PairingDialog {
        id: shellPairDialog
        objectName: "shellPairingDialog"
        onClosed: shell.pairingDialogClosed(shellPairDialog.serverId,
                                            shellPairDialog.pairingSucceeded
                                            || App.connections.reversePairingPhase === "approved")
    }
    MoonlightPairDialog {
        id: shellMoonlightPairDialog
        objectName: "shellMoonlightPairingDialog"
    }

    Kit.ContentDialog {
        id: pairRelayDialog
        objectName: "pairRelayDialog"
        eyebrow: qsTr("Pair relay")
        heading: shell.pendingRelayName.length > 0
                 ? qsTr("Connect to %1?").arg(shell.pendingRelayName)
                 : qsTr("Pair with %1?").arg(shell.pendingRelayHost)
        acceptText: qsTr("Confirm pairing")
        rejectText: qsTr("Cancel")
        onAccepted: {
            const host = shell.pendingRelayHost;
            const code = shell.pendingRelayCode;
            const name = shell.pendingRelayName;
            pairRelayDialog.close();
            if (!App.connections.submitPairRelay(host, code, name)) {
                shell.toast(qsTr("Could not start pairing for %1.").arg(host), "error");
            }
        }
        onClosed: {
            shell.pendingRelayHost = "";
            shell.pendingRelayCode = "";
            shell.pendingRelayName = "";
        }
        body: [
            Label {
                Layout.fillWidth: true
                text: qsTr("A Dish link asked to pair this PC with %1 using code %2. Confirm only if you started this pairing.")
                          .arg(shell.pendingRelayHost).arg(shell.pendingRelayCode)
                color: Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
            }
        ]
    }
}
