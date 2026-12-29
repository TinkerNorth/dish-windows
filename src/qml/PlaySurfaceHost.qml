// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlaySurfaceHost — Phase 0 unified Play surface & overlay stack host
// driven declaratively by App.play (PlayOverlayStack). Enforces strict Z-order
// Back precedence (ConfirmDialog > SubMenu > SubDrawer > CommandOverlay),
// opener focus return, full-window sub-drawer scrim, Mouse XButton1 Back,
// Handheld-only Gamepad B (D-113), and non-interactive Telemetry HUD isolation
// so Direct DXGI & HDR10 remain active when only the HUD is shown.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import "kit" as Kit

FocusScope {
    id: host

    property string pcId: ""
    property string pcLabel: qsTr("PC")
    property string appId: ""
    property string appKind: ""
    property string displayAppName: ""
    property string stillRunningAppId: ""
    property string stillRunningAppName: ""
    property var stateMap: ({})
    property bool isFullScreen: false
    property bool cursorIdle: false
    property bool windowVisible: false

    readonly property bool interactiveOverlayOpen: App.play.overlay.chromeInteractive
    // Telemetry HUD lives in a click-through child QWindow, so ONLY interactive
    // chrome or abnormal status banners ever disable Direct DXGI presentation.
    readonly property bool directPresenterBlocked: App.play.overlay.chromeInteractive
                                                   || statusBanner.visible
    readonly property bool hasFrame: surface.hasFrame
    readonly property int activeViewerCount: Math.max(1, Number(host.stateMap.activeViewerCount || 1))

    signal cursorActivity()
    signal toggleFullscreenRequested()

    function handlePlayBack(triggerToken) {
        if (destinationSheet.visible)
            destinationSheet.close();
        App.play.overlay.handleBack(triggerToken, host.isFullScreen);
    }

    function runSoundAction() {
        if (host.pcId.length === 0)
            return;
        const action = String(host.stateMap.soundAction || host.stateMap.pillSoundAction || "none");
        if (action === "audioStream") {
            App.play.overlay.openSubDrawer("audioSettings", "sound", true);
        } else if (action === "mute") {
            App.play.setScreenSoundOff(host.pcId);
        } else if (action === "unmute" || action === "soundWithScreen") {
            App.play.setScreenSoundWithScreen(host.pcId);
        } else if (action === "soundHere") {
            App.play.setScreenSoundHere(host.pcId, true);
        }
    }

    function syncDialogsFromStack() {
        const sub = App.play.overlay.activeSubDrawer;
        if (sub === "destination") {
            if (!destinationSheet.visible && host.pcId.length > 0)
                destinationSheet.openFor(host.pcId, host.pcLabel);
        } else if (destinationSheet.visible) {
            destinationSheet.close();
        }

        const confirm = App.play.overlay.activeConfirm;
        if (confirm === "closeApp") {
            if (!closeAppConfirm.visible)
                closeAppConfirm.open();
            if (forceCloseConfirm.visible)
                forceCloseConfirm.close();
        } else if (confirm === "forceCloseApp") {
            if (!forceCloseConfirm.visible)
                forceCloseConfirm.open();
            if (closeAppConfirm.visible)
                closeAppConfirm.close();
        } else {
            if (closeAppConfirm.visible)
                closeAppConfirm.close();
            if (forceCloseConfirm.visible)
                forceCloseConfirm.close();
        }
    }

    focus: true

    // Layer-0 pure Mouse Back (XButton1) unwinding when chrome is interactive.
    TapHandler {
        acceptedButtons: Qt.BackButton
        enabled: App.play.overlay.chromeInteractive
        onTapped: host.handlePlayBack("mouseBack")
    }

    Connections {
        target: App.play.overlay
        function onStateChanged() { host.syncDialogsFromStack(); }
        function onFocusReturnRequested(token) {
            if (App.play.overlay.commandOverlayInteractive)
                commandOverlay.focusControl(token);
        }
        function onFocusRootVideoRequested() {
            host.forceActiveFocus(Qt.OtherFocusReason);
        }
        function onExitFullscreenRequested() {
            host.toggleFullscreenRequested();
        }
    }

    // D-113 Tier-1: Gamepad B unwinds Play chrome in Handheld Mode ONLY.
    Connections {
        target: App.gamepadNav
        function onCommandOverlayChordPressed() {
            if (host.windowVisible)
                App.play.overlay.handleToggleChord();
        }
        function onBackPressed() {
            if (App.handheldMode && host.windowVisible && App.play.overlay.chromeInteractive)
                host.handlePlayBack("gamepad");
        }
    }

    Connections {
        target: ChromeBridge
        function onPlayCommandOverlayRequested() {
            if (host.windowVisible)
                App.play.overlay.handleToggleChord();
        }
    }

    Connections {
        target: App.play
        function onVirtualKeyboardToggleRequested() {
            if (!host.windowVisible)
                return;
            if (App.play.overlay.activeSubDrawer === "virtualKeyboard")
                App.play.overlay.closeSubDrawer(true);
            else
                App.play.overlay.openSubDrawer("virtualKeyboard", "keyboard", false);
        }
    }

    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_F11) {
            host.toggleFullscreenRequested();
            event.accepted = true;
        } else if (event.key === Qt.Key_Escape) {
            host.handlePlayBack("escape");
            event.accepted = true;
        } else if (event.key === Qt.Key_Tab) {
            if (!App.play.overlay.chromeInteractive) {
                App.play.overlay.summonOverlay("default");
                commandOverlay.focusControl("default");
                event.accepted = true;
            }
        } else if (event.key === Qt.Key_Menu
                   || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
            App.play.overlay.summonOverlay("default");
            commandOverlay.focusControl("default");
            event.accepted = true;
        }
    }

    ScreenPlaySurface {
        id: surface
        objectName: "playSurface"
        anchors.fill: parent
        overlayActive: host.directPresenterBlocked
        interactiveOverlayOpen: host.interactiveOverlayOpen
        pointerLocked: App.play.pointerLocked
        desktopModeActive: App.play.sessionInputMode === "desktop"
        framePacingMode: String(host.stateMap.framePacingMode || "auto")
        hideCursor: (host.isFullScreen
                     && host.cursorIdle
                     && !host.interactiveOverlayOpen)
                    || App.play.pointerLocked
        onCursorActivity: host.cursorActivity()
        onPointerPressed: host.forceActiveFocus(Qt.MouseFocusReason)
        onDesktopPointerAbs: function (normX, normY, buttons, wheelV, wheelH, hasMove, hasButtons, hasScroll) {
            App.play.sendDesktopPointerAbs(normX, normY, buttons, wheelV, wheelH,
                                      hasMove, hasButtons, hasScroll);
        }
        onPictureSingleClicked: App.play.overlay.handlePictureClick(App.play.pointerLocked)
        onToggleFullscreenRequested: host.toggleFullscreenRequested()
    }

    // Non-blocking transient status banner for abnormal / in-flight states only.
    PlayStatusBanner {
        id: statusBanner
        objectName: "playStatusBanner"
        anchors.top: parent.top
        anchors.topMargin: App.play.overlay.commandOverlayOpen ? (Tokens.s24 + Tokens.s4) : Tokens.s8
        anchors.horizontalCenter: parent.horizontalCenter
        appName: host.displayAppName
        appStarting: Boolean(host.stateMap.appStarting)
        hasFirstFrame: Boolean(host.stateMap.hasFirstFrame) || surface.hasFrame
        viewerStalled: Boolean(host.stateMap.viewerStalled)
        cannotCapture: Boolean(host.stateMap.cannotCapture)
        closingApp: Boolean(host.stateMap.closingApp)
        appStillRunning: Boolean(host.stateMap.appStillRunning)
                         || Boolean(host.stateMap.stillRunningTransient)
        stillRunningAppName: host.stillRunningAppName
        soundFailedTransient: Boolean(host.stateMap.soundFailedTransient)
        soundOffTransient: Boolean(host.stateMap.soundOffTransient)
        applyingSettings: Boolean(host.stateMap.applyingSettings)
        switchingSettings: Boolean(host.stateMap.switchingSettings)
        reconfigureNotice: String(host.stateMap.reconfigureNotice || "")

        onForceCloseRequested: App.play.overlay.openConfirm("forceCloseApp", "closeApp")
        onDismissStillRunningRequested: {
            if (host.pcId.length > 0)
                App.play.dismissStillRunningBanner(host.pcId);
        }
    }

    // Layer 1: On-demand video-player command overlay (hidden at rest).
    PlayCommandOverlay {
        id: commandOverlay
        anchors.fill: parent
        overlayOpen: App.play.overlay.commandOverlayOpen
        enabled: App.play.overlay.commandOverlayInteractive
        pcLabel: host.pcLabel
        displayAppName: host.displayAppName
        soundAction: String(host.stateMap.soundAction || host.stateMap.pillSoundAction || "audioStream")
        pillSoundAction: String(host.stateMap.pillSoundAction || "")
        mutedLocally: Boolean(host.stateMap.mutedLocally)
        showCloseApp: Boolean(host.stateMap.showCloseApp)
        appStillRunning: Boolean(host.stateMap.appStillRunning)
                         || Boolean(host.stateMap.stillRunningTransient)
        telemetryEnabled: App.settings.playTelemetryHudEnabled
        telemetryMode: App.settings.telemetryHudMode
        sessionInputMode: App.play.sessionInputMode
        pointerLocked: App.play.pointerLocked
        canSyncClipboard: Boolean(host.stateMap.canSyncClipboard)
        canMoveDestination: Boolean(host.stateMap.isSatellite)
        multiStream: Boolean(host.stateMap.multiStream)
        myInputPolicyLabel: String(host.stateMap.myInputPolicyLabel || "")
        activeViewerCount: host.activeViewerCount
        diagnosticCode: String(host.stateMap.diagnosticCode || "")
        diagnosticAction: Number(host.stateMap.diagnosticAction || 0)
        switchableApps: host.stateMap.switchableApps || []
        currentAppId: host.appId
        isFullScreen: host.isFullScreen
        confirmOpen: App.play.overlay.autoHideOverlayPaused
        screenReaderActive: ChromeBridge.screenReaderActive

        onDismissed: {
            if (App.play.overlay.commandOverlayInteractive)
                App.play.overlay.clearAll();
            host.forceActiveFocus(Qt.OtherFocusReason);
        }
        onLeaveStreamRequested: {
            App.play.overlay.clearAll();
            if (Boolean(host.stateMap.multiStream) && host.pcId.length > 0)
                App.play.leaveOwnStream(host.pcId);
            else
                App.play.closePlayWindow();
        }
        onCloseAppRequested: App.play.overlay.openConfirm("closeApp", "closeApp")
        onForceCloseRequested: App.play.overlay.openConfirm("forceCloseApp", "closeApp")
        onToggleTelemetryRequested: {
            const cur = App.settings.telemetryHudMode;
            if (cur === "off")
                App.settings.setTelemetryHudMode("compact");
            else if (cur === "compact")
                App.settings.setTelemetryHudMode("full");
            else
                App.settings.setTelemetryHudMode("off");
            commandOverlay.restartAutoHide();
        }
        onSoundActionRequested: {
            host.runSoundAction();
            commandOverlay.restartAutoHide();
        }
        onOpenAudioStreamRequested: App.play.overlay.openSubDrawer("audioSettings", "sound", true)
        onToggleFullscreenRequested: {
            host.toggleFullscreenRequested();
            commandOverlay.restartAutoHide();
        }
        onToggleInputModeRequested: {
            App.play.toggleSessionInputMode();
            commandOverlay.restartAutoHide();
        }
        onTogglePointerLockRequested: {
            App.play.pointerLocked = !App.play.pointerLocked;
            App.play.overlay.clearAll();
        }
        onOpenQuickSettingsRequested: App.play.overlay.openSubDrawer("videoSettings", "video", true)
        onOpenVirtualKeyboardRequested: App.play.overlay.openSubDrawer("virtualKeyboard", "keyboard", true)
        onOpenDestinationRequested: {
            if (host.pcId.length > 0)
                App.play.overlay.openSubDrawer("destination", "destination", true);
        }
        onOpenRosterRequested: App.play.overlay.openSubDrawer("roster", "roster", true)
        onDiagnosticFixRequested: function (actionCode) {
            if (actionCode === 2 && host.pcId.length > 0) {
                App.connections.reconnectConnection(host.pcId);
            } else {
                App.play.overlay.openSubDrawer("videoSettings", "video", true);
            }
        }
        onSyncClipboardRequested: {
            App.play.syncClipboardNow();
            commandOverlay.restartAutoHide();
        }
        onSpecialKeyRequested: function (keyToken) {
            App.play.sendSpecialKey(keyToken);
            commandOverlay.restartAutoHide();
        }
        onSwitchAppRequested: function (targetAppId) {
            if (host.pcId.length > 0 && targetAppId.length > 0)
                App.play.playScreenApp(host.pcId, targetAppId);
            App.play.overlay.clearAll();
        }
    }

    // Layer 2 scrim: clicking outside an open sub-drawer dismisses ONLY that
    // sub-drawer and returns focus cleanly to the CommandOverlay opener button.
    Rectangle {
        id: subDrawerScrim
        objectName: "playSubDrawerScrim"
        anchors.fill: parent
        visible: App.play.overlay.activeSubDrawer.length > 0 && App.play.overlay.activeSubDrawer !== "destination"
        color: Theme.playOverlayScrim

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: host.handlePlayBack("scrim")
        }
    }

    // Layer 2: Edge-docked Video stream drawer (0 audio knobs).
    PlayQuickSettingsDrawer {
        id: quickSettingsDrawer
        objectName: "playQuickSettingsDrawer"
        anchors.right: parent.right
        anchors.rightMargin: Tokens.s6
        anchors.top: parent.top
        anchors.topMargin: Tokens.s24 + Tokens.s4
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s24 + Tokens.s8
        drawerOpen: App.play.overlay.activeSubDrawer === "videoSettings"
        pcId: host.pcId
        appId: host.appId
        onCloseRequested: host.handlePlayBack("done")
    }

    // Layer 2: Edge-docked Audio stream drawer (Satellite + Moonlight).
    PlayAudioStreamDrawer {
        id: audioStreamDrawer
        objectName: "playAudioStreamDrawer"
        anchors.right: parent.right
        anchors.rightMargin: Tokens.s6
        anchors.top: parent.top
        anchors.topMargin: Tokens.s24 + Tokens.s4
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s24 + Tokens.s8
        drawerOpen: App.play.overlay.activeSubDrawer === "audioSettings"
        pcId: host.pcId
        appId: host.appId
        stateMap: host.stateMap
        onCloseRequested: host.handlePlayBack("done")
    }

    // Layer 2: Multi-stream Viewer Roster drawer.
    MultiStreamRosterDrawer {
        id: rosterDrawer
        objectName: "playRosterDrawer"
        anchors.right: parent.right
        anchors.rightMargin: Tokens.s6
        anchors.top: parent.top
        anchors.topMargin: Tokens.s24 + Tokens.s4
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s24 + Tokens.s8
        drawerOpen: App.play.overlay.activeSubDrawer === "roster"
        pcId: host.pcId
        onCloseRequested: host.handlePlayBack("done")
    }

    // Layer 2: Built-in Virtual Keyboard drawer (Desktop Mode).
    PlayVirtualKeyboard {
        id: virtualKeyboard
        objectName: "playVirtualKeyboard"
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s24 + Tokens.s8
        width: Math.min(Tokens.contentMaxReading, parent.width - Tokens.s12)
        height: Tokens.s24 * 7
        keyboardOpen: App.play.overlay.activeSubDrawer === "virtualKeyboard"
        onTextSubmitted: function (text) { App.play.sendVirtualKeyboardText(text); }
        onSpecialKeyPressed: function (keyToken) { App.play.sendSpecialKey(keyToken); }
        onCloseRequested: host.handlePlayBack("done")
    }

    // Layer 2: Cast Destination picker sheet.
    PlayDestinationSheet {
        id: destinationSheet
        objectName: "playDestinationSheet"
        onClosed: {
            if (App.play.overlay.activeSubDrawer === "destination")
                App.play.overlay.closeSubDrawer(false);
        }
        onDestinationSelected: function (kind, targetId, label) {
            if (host.pcId.length > 0)
                App.play.moveScreenToDestination(host.pcId, kind, targetId);
            App.play.overlay.clearAll();
        }
    }

    // Layer 4: Viewer-count aware Close app confirmation.
    Kit.ConfirmDialog {
        id: closeAppConfirm
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(host.displayAppName)
        bodyText: host.activeViewerCount > 1
                  ? qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.",
                         "", host.activeViewerCount).arg(host.displayAppName)
                  : (qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
                     + "\n\n"
                     + qsTr("The picture stops on every device when it has closed."))
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onClosed: {
            if (App.play.overlay.activeConfirm === "closeApp")
                App.play.overlay.closeConfirm();
        }
        onAccepted: {
            App.play.overlay.clearAll();
            if (host.pcId.length > 0 && host.appId.length > 0)
                App.play.closeScreenApp(host.pcId, host.appId);
        }
    }

    // Layer 4: Force close escalation confirmation.
    Kit.ConfirmDialog {
        id: forceCloseConfirm
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(host.stillRunningAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(host.stillRunningAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onClosed: {
            if (App.play.overlay.activeConfirm === "forceCloseApp")
                App.play.overlay.closeConfirm();
        }
        onAccepted: {
            App.play.overlay.clearAll();
            if (host.pcId.length > 0 && host.stillRunningAppId.length > 0)
                App.play.closeScreenApp(host.pcId, host.stillRunningAppId, true);
        }
    }
}
