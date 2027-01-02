// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Headless QtQuickTest runtime flow verification covering:
//   1. AppShell navigation across Home, Controllers, Connections, Settings,
//      PcDetailPage, and EditBindingPage.
//   2. Pairing continuity: ONE shell-owned PairingDialog, zero PcCard click
//      bleed on Pair button, PC stays in Found until paired, 4-digit code &
//      live m:ss countdown survive navigation and wrong Path A PIN, Try again
//      mints fresh PIN, inline Rename this PC works, PcDetailPage shows active
//      pairing banner.
//   3. D-96 ScreenPlayWindow: zero chrome at rest, hover NEVER reveals overlay,
//      single-click & windowed Escape & Tab summon overlay, Telemetry toggle
//      persists & HUD is non-interactive pointer-passthrough, Escape precedence
//      never stops stream, Leave stream keeps app running, Close app ->
//      Still running -> Force close (?force=true).

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import Dish.Chrome
import "../../src/qml/kit" as Kit

Item {
    id: root
    width: 1100
    height: 760

    // The visible item inside `item` that shows exactly `text`.
    function findText(item, text) {
        if (!item || item.visible === false)
            return null;
        if (item.text === text)
            return item;
        for (let i = 0; i < item.children.length; ++i) {
            const hit = findText(item.children[i], text);
            if (hit)
                return hit;
        }
        return null;
    }

    function findVisibleObject(item, name, visited) {
        if (!item)
            return null;
        const seen = visited || [];
        if (seen.indexOf(item) >= 0)
            return null;
        seen.push(item);
        if (item.objectName === name && item.visible)
            return item;
        const containers = [item.children, item.data, item.contentData, item.contentChildren];
        for (let c = 0; c < containers.length; ++c) {
            const list = containers[c];
            if (!list)
                continue;
            for (let i = 0; i < list.length; ++i) {
                const hit = findVisibleObject(list[i], name, seen);
                if (hit)
                    return hit;
            }
        }
        return null;
    }

    function findObject(item, name, visited) {
        if (!item)
            return null;
        const seen = visited || [];
        if (seen.indexOf(item) >= 0)
            return null;
        seen.push(item);
        if (item.objectName === name)
            return item;
        const containers = [item.children, item.data, item.contentData, item.contentChildren];
        for (let c = 0; c < containers.length; ++c) {
            const list = containers[c];
            if (!list)
                continue;
            for (let i = 0; i < list.length; ++i) {
                const hit = findObject(list[i], name, seen);
                if (hit)
                    return hit;
            }
        }
        const singles = [item.item, item.contentItem, item.currentItem, item.header, item.footer];
        for (let s = 0; s < singles.length; ++s) {
            if (singles[s] && singles[s] !== item) {
                const hit = findObject(singles[s], name, seen);
                if (hit)
                    return hit;
            }
        }
        return null;
    }

    Component {
        id: shellComponent
        AppShell {
            anchors.fill: parent
        }
    }

    Component {
        id: contextMenuComponent
        Kit.DishContextMenu {
            items: [
                { id: "open", label: "Open", group: 0, destructive: false },
                { id: "connect", label: "Connect", group: 0, destructive: false },
                { id: "forget", label: "Forget", group: 1, destructive: true }
            ]
        }
    }

    Component {
        id: actionCardComponent
        Kit.ActionCard {
            width: 280
            height: 80
            title: "Add controller"
            showPlus: true
        }
    }

    Component {
        id: wizardBannerComponent
        Kit.WizardBanner {
            width: 720
            padSlot: ({ title: "Looking", sub: "scanning", empty: true, hot: true, tone: "accent" })
            hostSlot: ({ title: "No host", sub: "", empty: true, hot: false, tone: "accent" })
        }
    }

    Component {
        id: pcCardComponent
        Kit.PcCard {
            width: 340
            label: "Desk PC"
            statusToken: "ready"
            statusLabel: "Found"
            showSlotMeter: false
            primaryActionLabel: "Pair"
            primaryEmphasized: true
        }
    }

    Component {
        id: pcDetailPageComponent
        PcDetailPage {
            anchors.fill: parent
        }
    }

    Component {
        id: savedGridComponent
        SavedConnectionGrid {
            width: 900
            shellApi: null
        }
    }

    Component {
        id: controllerPageComponent
        ControllerPage {
            anchors.fill: parent
        }
    }

    Component {
        id: playWindowComponent
        ScreenPlayWindow {}
    }

    Component {
        id: joinDialogComponent
        MultiStreamJoinDialog {}
    }

    Component {
        id: destinationSheetComponent
        PlayDestinationSheet {}
    }

    Component {
        id: castingCardComponent
        CastingLiveCard {
            width: 340
            pcId: "mid:den-1"
            label: "Den PC"
            castTargetName: "Living Room TV"
            currentAppId: "steam:1091500"
            currentAppName: "Cyberpunk 2077"
            overlayMode: "intro"
        }
    }

    TestCase {
        id: tests
        name: "CriticalFlows"
        when: windowShown

        function init() {
            App.testReset();
        }

        function test_pc_card_button_never_bleeds_into_open_requested() {
            const card = createTemporaryObject(pcCardComponent, root);
            verify(card !== null);
            waitForRendering(card);

            let openCount = 0;
            let primaryCount = 0;
            card.openRequested.connect(function () { ++openCount; });
            card.primaryActionRequested.connect(function () { ++primaryCount; });

            const pairBtn = root.findObject(card, "pcCardPrimaryButton");
            verify(pairBtn !== null);
            verify(pairBtn.visible);

            // Clicking the Pair button must trigger ONLY primaryActionRequested, never openRequested.
            mouseClick(pairBtn);
            compare(primaryCount, 1);
            compare(openCount, 0);

            // Clicking the top header area of the card opens detail cleanly.
            mouseClick(card, card.width * 0.5, 24);
            compare(openCount, 1);
            compare(primaryCount, 1);
        }

        function test_shell_navigation_across_all_places_and_details() {
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            compare(shell.currentIndex, 0);

            shell.selectDestination(1);
            tryVerify(function () { return shell.currentIndex === 1 && shell.controllersVisited; });

            shell.selectDestination(2);
            tryVerify(function () { return shell.currentIndex === 2 && shell.connectionsVisited; });

            shell.selectDestination(3);
            tryVerify(function () { return shell.currentIndex === 3 && shell.settingsVisited; });

            shell.openPcDetail("mid:den-1", "Den PC");
            tryVerify(function () { return shell.backVisible && shell.headerTitle === "Den PC"; });

            shell.openBindingEditor("slot-1", "mid:den-1");
            tryVerify(function () { return shell.headerTitle === "Edit binding"; });

            shell.selectDestination(0);
            tryVerify(function () { return shell.currentIndex === 0 && !shell.backVisible; });
        }

        function test_saved_pc_says_whether_it_is_there_away_or_forgot_us() {
            const grid = createTemporaryObject(savedGridComponent, root);
            verify(grid !== null);
            const pc = (linkState, closeReason) => ({
                kind: "satellite", linkState: linkState, lastCloseReason: closeReason
            });
            compare(grid.pcStatusLabel(pc("ready", -1)), "Ready");
            compare(grid.pcStatusLabel(pc("saved", -1)), "Offline");
            compare(grid.pcPrimaryActionLabel(pc("saved", -1)), "Connect");
            compare(grid.pcStatusLabel(pc("stale", -1)), "Needs pairing");
            compare(grid.pcStatusLabel(pc("stale", 3)), "The PC forgot this device");
            compare(grid.pcPrimaryActionLabel(pc("stale", -1)), "Pair again");
        }

        function test_page_of_a_pc_that_never_refused_us_offers_pairing() {
            const page = createTemporaryObject(pcDetailPageComponent, root, { pcId: "mid:keyless-1" });
            verify(page !== null);
            waitForRendering(page);
            verify(root.findText(page, "Found · Not paired yet") !== null);
            verify(root.findText(page, "Pair") !== null);
            verify(root.findText(page, "Pair again") === null);
            verify(root.findText(page, "Connect") === null);

            const offlinePage = createTemporaryObject(pcDetailPageComponent, root, { pcId: "mid:keyless-offline-1" });
            verify(offlinePage !== null);
            waitForRendering(offlinePage);
            verify(root.findText(offlinePage, "Offline") !== null);
            verify(root.findText(offlinePage, "Pair") !== null);
            verify(root.findText(offlinePage, "Edit address") !== null);
            verify(root.findText(offlinePage, "Forget Den PC") !== null);
            verify(root.findText(offlinePage, "Pair again") === null);
            verify(root.findText(offlinePage, "Connect") === null);

            const pairingPage = createTemporaryObject(pcDetailPageComponent, root, { pcId: "mid:keyless-pairing-1" });
            verify(pairingPage !== null);
            waitForRendering(pairingPage);
            verify(root.findText(pairingPage, "Pairing…") !== null);
            verify(root.findText(pairingPage, "Pair") !== null);
            verify(root.findText(pairingPage, "Pair again") === null);
            verify(root.findText(pairingPage, "Connect") === null);
            verify(root.findText(pairingPage, "Cancel") === null);
        }

        function test_page_of_a_pc_that_refused_us_leads_with_pair_again() {
            const page = createTemporaryObject(pcDetailPageComponent, root, { pcId: "mid:refused-1" });
            verify(page !== null);
            waitForRendering(page);
            verify(root.findText(page, "Needs pairing") !== null);
            compare(root.findText(page, "Pair again").variant, Kit.DishButton.Primary);
            verify(root.findText(page, "Connect") === null);
        }

        function test_controller_page_says_whom_its_binding_is_saved_for() {
            const page = createTemporaryObject(controllerPageComponent, root, { slotId: "xbox-pad" });
            verify(page !== null);
            waitForRendering(page);
            const note = root.findObject(page, "bindingNote");
            verify(note !== null);
            verify(note.visible);
            compare(note.text, "Saved for Xbox controller 1, not for this controller");

            page.slotId = "slot-1";
            tryCompare(note, "text", "Emulated as Xbox");
        }

        function test_pairing_continuity_across_navigation_wrong_pin_and_try_again() {
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            shell.selectDestination(2);
            tryVerify(function () { return shell.currentIndex === 2; });

            // Open pairing directly via the single shell-owned surface (e.g. Pair from Connections).
            shell.openSatellitePairing("mid:desk-1", "Desk PC");
            tryVerify(function () { return shell.pairingDialogOpen; });

            const firstPin = App.connections.reversePairingPin;
            compare(firstPin.length, 4);
            compare(App.connections.reversePairingServerId, "mid:desk-1");
            compare(App.connections.reversePairingRemainingSec, 120);

            // Unpaired PC stays in Found (discoveredServers) and NEVER prematurely enters Paired.
            compare(App.connections.discoveredServers.length, 1);
            compare(App.connections.savedConnectionCards(false).length, 1);

            const dialog = root.findObject(shell, "shellPairingDialog");
            verify(dialog !== null);
            const countdown = root.findObject(dialog, "pairingCountdownLabel");
            verify(countdown !== null);
            compare(countdown.text, "2:00");

            // 1 Hz countdown tick updates live m:ss label.
            App.testTickReverseCountdown();
            compare(countdown.text, "1:59");

            // Wrong Path A PIN clears PinCells and shows inline error WITHOUT canceling Path B.
            const pinInput = root.findObject(dialog, "pairingPinInput");
            verify(pinInput !== null);
            pinInput.text = "1111";
            App.testSimulatePathAFail("mid:desk-1", "wrongPin");
            compare(pinInput.text, "");
            const pinErr = root.findObject(dialog, "pairingPinErrorLabel");
            verify(pinErr !== null);
            verify(pinErr.visible);
            compare(App.connections.reversePairingPhase, "awaiting");
            compare(App.connections.reversePairingPin, firstPin);
            compare(countdown.text, "1:59");

            // Inline Rename this PC updates deviceName without dropping Path B.
            const renameBtn = root.findObject(dialog, "pairingRenamePcButton");
            verify(renameBtn !== null);
            renameBtn.clicked();
            const renameField = root.findObject(dialog, "pairingRenameInput");
            verify(renameField !== null);
            renameField.text = "Emir-Desktop";
            renameField.accepted();
            compare(App.settings.deviceName, "Emir-Desktop");
            compare(App.connections.reversePairingPhase, "awaiting");
            compare(App.connections.reversePairingPin, firstPin);

            // Navigating between Home, Connections, and PcDetailPage keeps the ONE shell dialog
            // open with the exact same 4-digit PIN, and PcDetailPage displays the active-pairing banner.
            shell.selectDestination(0);
            verify(shell.pairingDialogOpen);
            compare(App.connections.reversePairingPin, firstPin);

            shell.openPcDetail("mid:desk-1", "Desk PC");
            tryVerify(function () { return shell.backVisible; });
            verify(shell.pairingDialogOpen);
            compare(App.connections.reversePairingPin, firstPin);
            const banner = root.findObject(shell, "pcDetailActivePairingBanner");
            verify(banner !== null);
            verify(banner.visible);
            verify(banner.text.indexOf(firstPin) >= 0);

            // Path B decline -> Try again mints a brand-new 4-digit PIN.
            App.testSimulatePathBDecline();
            const tryAgainBtn = root.findObject(dialog, "pairingTryAgainButton");
            verify(tryAgainBtn !== null);
            tryVerify(function () { return tryAgainBtn.visible; });
            tryAgainBtn.clicked();
            compare(App.connections.reversePairingPhase, "awaiting");
            verify(App.connections.reversePairingPin.length === 4);
            verify(App.connections.reversePairingPin !== firstPin);

            // Approval closes dialog and transitions Desk PC cleanly from Found into Paired.
            App.testApproveReversePairing();
            tryVerify(function () { return !shell.pairingDialogOpen; });
            compare(App.connections.discoveredServers.length, 0);
            compare(App.connections.savedConnectionCards(false).length, 2);
        }

        function test_d96_play_window_zero_chrome_overlay_telemetry_and_close_flows() {
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);

            App.testOpenPlayWindow("steam", "Steam Big Picture", false);
            tryVerify(function () { return win.visible; });

            const overlay = win.contentItem ? root.findObject(win.contentItem, "playOverlayResumeButton") : null;
            verify(overlay !== null);

            // 1. Zero persistent chrome at rest over clean streaming video.
            compare(win.overlayVisible, false);
            compare(App.settings.playTelemetryHudEnabled, false);
            const hud = win.telemetryHud;
            verify(hud !== null);
            compare(hud.activeVisible, false);
            compare(hud.enabled, false);
            compare(hud.activeFocusOnTab, false);
            const banner = root.findObject(win.contentItem, "playStatusBanner");
            verify(banner !== null);
            compare(banner.hasStatus, false);

            // 2. Passive mouse hover NEVER summons the command overlay.
            const surface = root.findObject(win.contentItem, "playSurface");
            verify(surface !== null);
            surface.singleClickDebounceMs = 0;
            mouseMove(surface, surface.width * 0.5, surface.height * 0.5);
            mouseMove(surface, surface.width * 0.6, surface.height * 0.4);
            wait(50);
            compare(win.overlayVisible, false);

            // 2b. Single-click on picture summons overlay; second single-click dismisses it.
            surface.pictureSingleClicked();
            tryVerify(function () { return win.overlayVisible; });
            surface.pictureSingleClicked();
            tryVerify(function () { return !win.overlayVisible; });

            // 3. Windowed Escape summons the overlay; second Escape dismisses it (NEVER leaves stream).
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            compare(App.leaveStreamCalls, 0);

            win.handleEscapeKey();
            tryVerify(function () { return !win.overlayVisible; });
            compare(App.leaveStreamCalls, 0);

            // 4. Fullscreen Escape precedence resolves to exitFullScreen without stopping stream.
            compare(App.play.resolvePlayEscapeAction(false, false, true), "exitFullScreen");
            compare(App.play.resolvePlayEscapeAction(true, true, true), "closeDialog");
            compare(App.play.resolvePlayEscapeAction(false, true, true), "dismissOverlay");
            compare(App.play.resolvePlayEscapeAction(false, false, false), "summonOverlay");

            // 5. Telemetry toggle persists and shows pointer-passthrough non-focusable HUD
            //    in a click-through child Window without blocking Direct DXGI presentation.
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            const telemetryBtn = root.findObject(win.contentItem, "playOverlayTelemetryButton");
            verify(telemetryBtn !== null);
            telemetryBtn.clicked();
            compare(App.settings.playTelemetryHudEnabled, true);
            tryVerify(function () { return hud.activeVisible; });
            compare(hud.enabled, false);
            compare(hud.displayLine1, "1920x1080 \u00B7 60 fps");
            compare(hud.displayLine2, "HEVC \u00B7 Virtual");
            verify(hud.displayLine3.indexOf("RTT 2 ms") >= 0);
            verify(hud.displayLine4.indexOf("Sound on") >= 0);
            // Dismissing the command overlay keeps Telemetry HUD live with directPresenterBlocked === false!
            win.handleEscapeKey();
            tryVerify(function () { return !win.overlayVisible; });
            compare(hud.activeVisible, true);
            compare(win.directPresenterBlocked, false);
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });

            // 6. Close app -> confirm -> DELETE /api/screen/apps/{id}; stillRunning -> Force close
            //    -> confirm -> DELETE /api/screen/apps/{id}?force=true.
            const closeBtn = root.findObject(win.contentItem, "playOverlayCloseAppButton");
            verify(closeBtn !== null);
            tryVerify(function () { return closeBtn.visible; });
            closeBtn.clicked();
            tryVerify(function () { return win.anyConfirmOpen; });
            // Escape closes confirm dialog first without dismissing overlay.
            win.handleEscapeKey();
            tryVerify(function () { return !win.anyConfirmOpen; });
            verify(win.overlayVisible);

            App.play.closeScreenApp("mid:den-1", "steam");
            compare(App.closeAppCalls, 1);
            compare(App.lastCloseAppId, "steam");

            // Escalation to stillRunning surfaces Force close banner & overlay action.
            App.testSetStillRunning(true);
            tryVerify(function () { return banner.statusKey === "stillRunning"; });
            verify(banner.statusText.indexOf("Steam Big Picture") >= 0);
            const forceBtn = root.findObject(win.contentItem, "playOverlayForceCloseButton");
            verify(forceBtn !== null);
            tryVerify(function () { return forceBtn.visible; });
            forceBtn.clicked();
            tryVerify(function () { return win.anyConfirmOpen; });
            App.play.closeScreenApp("mid:den-1", "steam", true);
            compare(App.forceCloseAppCalls, 1);
            compare(App.lastForceCloseAppId, "steam");
            tryVerify(function () { return !win.visible && !win.anyConfirmOpen; });

            // 7. Leave stream stops viewing here (POST /api/screen video:none) without closing app.
            App.testOpenPlayWindow("steam", "Steam Big Picture", false);
            tryVerify(function () { return win.visible; });
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            const leaveBtn = root.findObject(win.contentItem, "playOverlayLeaveStreamButton");
            verify(leaveBtn !== null);
            leaveBtn.clicked();
            compare(App.leaveStreamCalls, 1);
        }

        function test_d99_d101_mode_toggle_quick_settings_hud_cycle_and_handheld_shell() {
            // 1. Handheld Mode shows 48 px top nav bar + 36 px bottom prompt bar.
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);
            const navBar = root.findObject(shell, "handheldNavBar");
            const promptBar = root.findObject(shell, "handheldPromptBar");
            verify(navBar !== null);
            verify(promptBar !== null);
            compare(navBar.visible, false);
            compare(promptBar.visible, false);

            App.settings.setLayoutPreference("handheld");
            tryVerify(function () { return App.handheldMode && navBar.visible && promptBar.visible; });
            compare(navBar.implicitHeight, Tokens.handheldNavBar);
            compare(promptBar.implicitHeight, Tokens.handheldPromptBar);

            App.settings.setLayoutPreference("desktop");
            tryVerify(function () { return !App.handheldMode && !navBar.visible; });

            // 2. Play window: 3-mode HUD cycle (off -> compact -> full -> off),
            //    Game <-> Desktop mode toggle, and Quick Settings drawer.
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam", "Steam Big Picture", false);
            tryVerify(function () { return win.visible; });

            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });

            const telemetryBtn = root.findObject(win.contentItem, "playOverlayTelemetryButton");
            verify(telemetryBtn !== null);
            compare(App.settings.telemetryHudMode, "off");
            telemetryBtn.clicked();
            compare(App.settings.telemetryHudMode, "compact");
            telemetryBtn.clicked();
            compare(App.settings.telemetryHudMode, "full");
            telemetryBtn.clicked();
            compare(App.settings.telemetryHudMode, "off");

            const modeBtn = root.findObject(win.contentItem, "playOverlayModeButton");
            verify(modeBtn !== null);
            compare(App.play.sessionInputMode, "game");
            modeBtn.clicked();
            compare(App.play.sessionInputMode, "desktop");
            modeBtn.clicked();
            compare(App.play.sessionInputMode, "game");

            const qsBtn = root.findObject(win.contentItem, "playOverlayQuickSettingsButton");
            const qsDrawer = root.findObject(win.contentItem, "playQuickSettingsDrawer");
            verify(qsBtn !== null);
            verify(qsDrawer !== null);
            compare(qsDrawer.drawerOpen, false);
            qsBtn.clicked();
            compare(qsDrawer.drawerOpen, true);
            win.handleEscapeKey();
            compare(qsDrawer.drawerOpen, false);
        }

        function test_d103_d104_global_settings_rich_library_per_game_drawer_and_live_overlay() {
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            // 1. SettingsPage hosts Global Streaming defaults with live Auto display summary.
            shell.selectDestination(3);
            tryVerify(function () { return shell.currentIndex === 3 && shell.settingsVisited; });
            const globalEditor = root.findObject(shell, "globalStreamSettingsEditor");
            verify(globalEditor !== null);
            verify(globalEditor.autoDisplaySummary.indexOf("144 Hz") >= 0);

            App.streamSettings.saveGlobalStreamSettings({ refreshRateHz: 120, hdr: "on" });
            tryVerify(function () { return globalEditor.hasOverrides === true; });
            const globalResetBtn = root.findObject(globalEditor, "streamSettingsResetButton");
            verify(globalResetBtn !== null);
            globalResetBtn.clicked();
            tryVerify(function () { return globalEditor.hasOverrides === false; });

            // 2. Full-page AppLibraryPage navigation, search, filter chips, and 340 px
            //    trailing Per-Game Detail & Settings Drawer.
            shell.openAppLibrary("mid:den-1", "Den PC");
            tryVerify(function () { return shell.backVisible && shell.headerTitle === "All apps"; });

            const cpCard = root.findObject(shell, "libraryPosterCard_steam:1091500");
            const balCard = root.findObject(shell, "libraryPosterCard_gog:balatro");
            verify(cpCard !== null);
            verify(balCard !== null);

            // Filter by Running chip hides non-running Cyberpunk 2077, keeps Balatro.
            const runningChip = root.findObject(shell, "libraryFilterChip_running");
            verify(runningChip !== null);
            runningChip.clicked();
            tryVerify(function () {
                return root.findObject(shell, "libraryPosterCard_gog:balatro") !== null
                       && root.findObject(shell, "libraryPosterCard_steam:1091500") === null;
            });

            const allChip = root.findObject(shell, "libraryFilterChip_all");
            verify(allChip !== null);
            allChip.clicked();
            tryVerify(function () {
                return root.findObject(shell, "libraryPosterCard_steam:1091500") !== null;
            });

            // Open trailing 340 px Game Detail & Settings Drawer for Cyberpunk 2077.
            const cpGear = root.findObject(shell, "posterGearBtn_steam:1091500");
            verify(cpGear !== null);
            cpGear.clicked();
            const inspector = root.findObject(shell, "gameInspectorDrawer");
            verify(inspector !== null);
            tryVerify(function () { return inspector.visible; });
            tryVerify(function () { return Math.round(inspector.width) === Tokens.desktopInspectorWidth; });

            const perGameEditor = root.findObject(inspector, "perGameStreamSettingsEditor");
            verify(perGameEditor !== null);
            compare(perGameEditor.hasOverrides, false);
            App.streamSettings.savePerGameStreamSettings("mid:den-1", "steam:1091500", { refreshRateHz: 144 });
            tryVerify(function () { return perGameEditor.hasOverrides === true; });

            const playBtn = root.findObject(inspector, "gameInspectorPlayButton");
            verify(playBtn !== null);
            playBtn.clicked();
            compare(App.playAppCalls, 1);
            compare(App.lastPlayedAppId, "steam:1091500");

            const closeInspectorBtn = root.findObject(inspector, "gameInspectorCloseButton");
            verify(closeInspectorBtn !== null);
            closeInspectorBtn.clicked();
            tryVerify(function () { return !inspector.visible; });

            // 3. Live Overlay Quick Settings (144/240 Hz, Display strategy, Save for this game/PC)
            //    and PlayStatusBanner Applying… / Switching… states.
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            tryVerify(function () { return win.visible; });

            const banner = root.findObject(win.contentItem, "playStatusBanner");
            verify(banner !== null);
            App.testSetSettingsTransition(true, false);
            tryVerify(function () { return banner.statusKey === "applyingSettings"; });
            App.testSetSettingsTransition(false, true);
            tryVerify(function () { return banner.statusKey === "switchingSettings"; });
            App.testSetSettingsTransition(false, false);
            tryVerify(function () { return !banner.hasStatus; });

            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            const qsBtn = root.findObject(win.contentItem, "playOverlayQuickSettingsButton");
            const qsDrawer = root.findObject(win.contentItem, "playQuickSettingsDrawer");
            verify(qsBtn !== null && qsDrawer !== null);
            qsBtn.clicked();
            tryVerify(function () { return qsDrawer.drawerOpen; });

            // D-110: Video stream drawer wraps StreamSettingsEditor(domain:"video") with ZERO audio knobs visible.
            const videoEditor = root.findObject(qsDrawer, "videoStreamEditor");
            verify(videoEditor !== null);
            compare(videoEditor.domain, "video");
            const audioKnob = root.findObject(videoEditor, "streamKnobAudioChannels");
            verify(audioKnob !== null);
            compare(audioKnob.visible, false);

            const saveGame = root.findObject(qsDrawer, "videoStreamSaveForGame");
            const savePc = root.findObject(qsDrawer, "videoStreamSaveForPc");
            verify(saveGame !== null && savePc !== null);

            App.streamSettings.applyLiveStreamSettings("mid:den-1", "steam:1091500", { refreshRateHz: 240, displayStrategy: "virtual" });
            tryVerify(function () { return saveGame.enabled && savePc.enabled; });
            verify(App.liveApplyCalls >= 1);
            saveGame.clicked();
            compare(App.promoteToGameCalls, 1);
            App.streamSettings.applyLiveStreamSettings("mid:den-1", "steam:1091500", { displayStrategy: "virtual" });
            tryVerify(function () { return savePc.enabled; });
            savePc.clicked();
            compare(App.promoteToPcCalls, 1);
        }

        function test_multistream_cast_destination_and_back_handling() {
            // 1. MultiStreamJoinDialog opens with Join Together, Virtual Screen, and Takeover.
            const joinDlg = createTemporaryObject(joinDialogComponent, root);
            verify(joinDlg !== null);
            joinDlg.openFor("mid:den-1", "Den PC", "desktop");
            tryVerify(function () { return joinDlg.visible; });
            const joinOpt = root.findObject(joinDlg, "multiStreamJoinTogetherOption");
            verify(joinOpt !== null);
            joinOpt.clicked();
            compare(App.joinSharedStreamCalls, 1);

            // 2. PlayDestinationSheet toggles target picker polling strictly while open.
            const destSheet = createTemporaryObject(destinationSheetComponent, root);
            verify(destSheet !== null);
            compare(App.targetPickerOpenCount, 0);
            destSheet.openFor("mid:den-1", "Den PC");
            tryVerify(function () { return destSheet.visible; });
            compare(App.targetPickerOpenCount, 1);
            destSheet.close();
            tryVerify(function () { return !destSheet.visible; });
            compare(App.targetPickerOpenCount, 0);

            // 3. CastingLiveCard emits overlay mode changes to /api/screen/overlay.
            const castCard = createTemporaryObject(castingCardComponent, root);
            verify(castCard !== null);
            let pickedOverlay = "";
            castCard.overlayModeSelected.connect(function (m) {
                pickedOverlay = m;
                App.play.setTvOverlayMode("mid:den-1", m);
            });
            castCard.overlayModeSelected("pinned");
            compare(pickedOverlay, "pinned");
            compare(App.lastTvOverlayMode, "pinned");

            // 4. AppShell.handleBack() unwinds pair-relay dialog (zero auto-mutation).
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);
            shell.openDeepLink({ target: "pairRelay", host: "192.168.1.50", code: "4821", name: "Desk PC" });
            const relayDlg = root.findObject(shell, "pairRelayDialog");
            verify(relayDlg !== null);
            tryVerify(function () { return relayDlg.visible; });
            compare(shell.handleBack(), true);
            tryVerify(function () { return !relayDlg.visible; });
        }

        function test_round3_play_overlay_stack_scrim_handheld_gamepad_b_and_moonlight_audio() {
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            tryVerify(function () { return win.visible; });

            // 1. Open CommandOverlay -> Audio stream drawer -> scrim click unwinds ONLY Audio drawer
            //    and leaves CommandOverlay open (PlayOverlayStack Z-order & focus return).
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            App.play.overlay.openSubDrawer("audioSettings", "sound", true);
            const audioDrawer = root.findObject(win.contentItem, "playAudioStreamDrawer");
            verify(audioDrawer !== null);
            tryVerify(function () { return audioDrawer.drawerOpen; });

            // D-113 / ERR-UX-09: Desktop Mode Gamepad B MUST NOT dismiss Play chrome!
            App.settings.setLayoutPreference("desktop");
            compare(App.handheldMode, false);
            App.gamepadNav.backPressed();
            compare(audioDrawer.drawerOpen, true);
            compare(win.interactiveOverlayOpen, true);
            compare(win.overlayVisible, false);

            // D-113: Handheld Mode Gamepad B unwinds Audio drawer -> keeps CommandOverlay open -> 2nd B dismisses overlay!
            App.settings.setLayoutPreference("handheld");
            tryVerify(function () { return App.handheldMode; });
            App.gamepadNav.backPressed();
            tryVerify(function () { return !audioDrawer.drawerOpen; });
            compare(win.overlayVisible, true);
            App.gamepadNav.backPressed();
            tryVerify(function () { return !win.overlayVisible; });

            // 2. Scrim click unwinds Video stream drawer back to CommandOverlay, and toggle chord clears all atomically.
            win.handleEscapeKey();
            App.play.overlay.openSubDrawer("videoSettings", "video", true);
            const qsDrawer = root.findObject(win.contentItem, "playQuickSettingsDrawer");
            verify(qsDrawer !== null);
            tryVerify(function () { return qsDrawer.drawerOpen; });
            const scrim = root.findVisibleObject(win.Overlay.overlay, "playSubDrawerScrim");
            verify(scrim !== null && scrim.visible);
            win.surfaceHost.handlePlayBack("scrim");
            tryVerify(function () { return !qsDrawer.drawerOpen; });
            compare(win.overlayVisible, true);

            App.play.overlay.openSubDrawer("videoSettings", "video", true);
            App.play.overlay.handleToggleChord();
            tryVerify(function () { return !qsDrawer.drawerOpen && !win.overlayVisible; });

            // 3. Canonical v8 audio wire tokens (B1/B2): "pc_only", "system_default", "app_process".
            win.handleEscapeKey();
            App.play.overlay.openSubDrawer("audioSettings", "sound", true);
            tryVerify(function () { return audioDrawer.drawerOpen; });
            const pcOnlyChip = root.findObject(audioDrawer, "audioStreamRoutePcOnly");
            verify(pcOnlyChip !== null);
            pcOnlyChip.clicked();
            compare(App.lastAudioRouteV8, "pc_only");
            const advToggle = root.findObject(audioDrawer, "audioStreamAdvancedToggle");
            verify(advToggle !== null);
            advToggle.clicked();
            const srcAppChip = root.findObject(audioDrawer, "audioStreamSourceApp");
            const srcSysChip = root.findObject(audioDrawer, "audioStreamSourceSystem");
            verify(srcAppChip !== null && srcSysChip !== null);
            srcAppChip.clicked();
            compare(App.lastAudioSourceV8, "app_process");
            srcSysChip.clicked();
            compare(App.lastAudioSourceV8, "system_default");
            App.play.overlay.clearAll();

            // 4. Moonlight hosts also open PlayAudioStreamDrawer cleanly (D-110).
            App.testSetPlayMoonlight(true);
            win.handleEscapeKey();
            App.play.overlay.openSubDrawer("audioSettings", "sound", true);
            tryVerify(function () { return audioDrawer.drawerOpen && audioDrawer.isMoonlight && !audioDrawer.isSatellite; });
            App.play.overlay.clearAll();
            App.testSetPlayMoonlight(false);
        }

        function test_round3_dark_cinema_tokens_and_6_digit_pin_entry() {
            // DRIFT-019 / B10: playPill* dark-cinema tokens and Play drawers stay high-contrast
            // dark even when Windows Light Mode is active.
            App.testSetThemeLight(true);
            Theme.refresh();
            verify(Theme.playPillSurface.r < 0.2 && Theme.playPillSurface.g < 0.2);
            verify(Theme.playPillText.r > 0.8 && Theme.playPillText.g > 0.8);
            verify(Theme.playPillSuccess.g > 0.7);
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            tryVerify(function () { return win.visible; });
            App.play.overlay.openSubDrawer("videoSettings", "video", true);
            const darkGuide = root.findObject(win.contentItem, "streamBitrateGuideToggleDark");
            verify(darkGuide !== null && darkGuide.visible);
            App.play.overlay.openSubDrawer("roster", "roster", true);
            const rosterClose = root.findObject(win.contentItem, "rosterDrawerCloseButton");
            verify(rosterClose !== null && rosterClose.visible);
            App.play.overlay.clearAll();
            App.testSetThemeLight(false);
            Theme.refresh();

            // DRIFT-052: PairingDialog accepts 6-digit PINs (4..6 digits).
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);
            shell.openSatellitePairing("mid:desk-1", "Desk PC");
            tryVerify(function () { return shell.pairingDialogOpen; });
            const dialog = root.findObject(shell, "shellPairingDialog");
            verify(dialog !== null);
            const pinInput = root.findObject(dialog, "pairingPinInput");
            verify(pinInput !== null);
            pinInput.text = "123456";
            compare(pinInput.text, "123456");
            // ERR-UX-06: canonical Path B closed-window guidance renders without crashing.
            App.testSetReversePairingPhase("windowClosed");
            tryVerify(function () { return App.connections.reversePairingPhase === "windowClosed"; });
        }

        function test_round4_all_10_split_subfacades_and_navigation() {
            // Verify all 10 QML_FOREIGN sub-facades + PlayTelemetryModel + PlayUiController
            // are reachable and live through the thin App root singleton.
            verify(App.connections !== null && App.connections !== undefined);
            verify(App.controllers !== null && App.controllers !== undefined);
            verify(App.setup !== null && App.setup !== undefined);
            verify(App.apply !== null && App.apply !== undefined);
            verify(App.settings !== null && App.settings !== undefined);
            verify(App.streamSettings !== null && App.streamSettings !== undefined);
            verify(App.library !== null && App.library !== undefined);
            verify(App.play !== null && App.play !== undefined);
            verify(App.play.overlay !== null && App.play.overlay !== undefined);
            verify(App.play.telemetry !== null && App.play.telemetry !== undefined);
            verify(App.diagnostics !== null && App.diagnostics !== undefined);
            verify(App.updates !== null && App.updates !== undefined);

            // 1. Shell destination navigation + back-stack across all 4 destinations + subpages.
            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);
            shell.selectDestination(1);
            tryVerify(function () { return shell.currentIndex === 1; });
            shell.selectDestination(2);
            tryVerify(function () { return shell.currentIndex === 2; });
            shell.selectDestination(3);
            tryVerify(function () { return shell.currentIndex === 3; });
            shell.openDiagnostics();
            tryVerify(function () { return shell.backVisible; });
            compare(shell.handleBack(), true);
            tryVerify(function () { return !shell.backVisible; });
            shell.selectDestination(0);
            tryVerify(function () { return shell.currentIndex === 0; });

            // 2. Domain sub-facade state & commands: connections, controllers, setup, apply,
            //    settings, streamSettings, library, diagnostics, updates, play.telemetry.
            verify(App.connections.connectionModel !== null);
            compare(App.connections.moonlightMaxControllers, 4);
            verify(App.controllers.slotModel !== null);
            compare(App.controllers.slotCount, 1);
            verify(App.setup.hostSlotCapacityFor("mid:den-1") >= 4);
            compare(App.apply.applyInFlight, false);
            App.settings.setTelemetryHudMode("full");
            compare(App.settings.telemetryHudMode, "full");
            compare(App.settings.playTelemetryHudEnabled, true);
            verify(App.streamSettings.globalStreamSettings !== null);
            verify(App.library.gamesModel !== null && App.library.launchersModel !== null);
            verify(App.diagnostics.machineModel.length > 0);
            compare(App.updates.updatePhase, "idle");

            // 3. PlayTelemetryHud reads live stats strictly via App.play.telemetry.
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            tryVerify(function () { return win.visible; });
            const stats = App.play.telemetry.screenStatsFor("mid:den-1");
            verify(stats !== null && stats !== undefined);
            App.settings.setTelemetryHudMode("off");
            App.play.closePlayWindow();
            tryVerify(function () { return !App.play.playWindowOpen; });
        }

        function test_round4_b2_play_side_drawer_context_menu_and_dashed_frame() {
            // 1. PlaySideDrawer (H02): in-scene modal Popup (Popup.Item, Popup.NoAutoClose)
            //    with scrim click and Escape unwinding only the drawer while keeping
            //    CommandOverlay open and PlayOverlayStack as sole owner.
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            tryVerify(function () { return win.visible; });

            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            App.play.overlay.openSubDrawer("videoSettings", "video", true);
            const qsDrawer = root.findObject(win.contentItem, "playQuickSettingsDrawer");
            verify(qsDrawer !== null);
            tryVerify(function () { return qsDrawer.opened; });
            compare(qsDrawer.modal, true);
            compare(qsDrawer.focus, true);
            compare(qsDrawer.popupType, Popup.Item);
            compare(qsDrawer.closePolicy, Popup.NoAutoClose);

            // Real scrim click unwinds only the sub-drawer via Overlay.onReleased.
            const scrim = root.findVisibleObject(win.Overlay.overlay, "playSubDrawerScrim");
            verify(scrim !== null && scrim.visible);
            mouseClick(scrim, 12, 12);
            tryVerify(function () { return !qsDrawer.drawerOpen && !qsDrawer.visible; });
            compare(win.overlayVisible, true);

            // Real Escape key inside the focused drawer unwinds only the sub-drawer.
            App.play.overlay.openSubDrawer("roster", "roster", true);
            const rosterDrawer = root.findObject(win.contentItem, "playRosterDrawer");
            verify(rosterDrawer !== null);
            tryVerify(function () { return rosterDrawer.opened; });
            const closeBtn = root.findObject(rosterDrawer, "rosterDrawerCloseButton");
            verify(closeBtn !== null);
            tryVerify(function () { return closeBtn.activeFocus; });
            keyClick(Qt.Key_Escape);
            tryVerify(function () { return !rosterDrawer.drawerOpen && !rosterDrawer.visible; });
            compare(win.overlayVisible, true);

            // Bottom-docked PlayVirtualKeyboard shares PlaySideDrawer Popup invariants.
            App.play.overlay.openSubDrawer("virtualKeyboard", "keyboard", true);
            const osk = root.findObject(win.contentItem, "playVirtualKeyboard");
            verify(osk !== null);
            tryVerify(function () { return osk.opened; });
            compare(osk.dockBottom, true);
            compare(osk.popupType, Popup.Item);
            compare(osk.closePolicy, Popup.NoAutoClose);
            App.play.overlay.clearAll();
            App.play.closePlayWindow();
            tryVerify(function () { return !App.play.playWindowOpen; });

            // 2. DishContextMenu (H04): native MenuSeparator between distinct groups + trigger.
            const ctxMenu = createTemporaryObject(contextMenuComponent, root);
            verify(ctxMenu !== null);
            let triggered = "";
            ctxMenu.actionTriggered.connect(function (id) { triggered = id; });
            verify(ctxMenu.popup(20, 20));
            const menuPopup = root.findObject(ctxMenu, "dishContextMenuPopup");
            verify(menuPopup !== null);
            tryVerify(function () { return menuPopup.visible; });
            // 3 MenuItems + 1 native MenuSeparator between group 0 and group 1.
            compare(menuPopup.count, 4);
            const sep = menuPopup.itemAt(2);
            verify(sep !== null && (sep instanceof MenuSeparator));
            const firstItem = menuPopup.itemAt(0);
            verify(firstItem !== null);
            firstItem.triggered();
            compare(triggered, "open");
            ctxMenu.close();

            // 3. ActionCard & WizardBanner (H05): GPU QtQuick.Shapes DashedFrame renders
            //    cleanly with zero image://ui/ provider registered.
            const card = createTemporaryObject(actionCardComponent, root);
            verify(card !== null);
            waitForRendering(card);
            const banner = createTemporaryObject(wizardBannerComponent, root);
            verify(banner !== null);
            waitForRendering(banner);
        }
    }
}
