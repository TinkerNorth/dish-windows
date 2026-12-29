// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ScreenPlayWindow — D-96 dedicated desktop Play window separate from the main
// four-place shell window. Renders the PC's picture aspect-fitted onto solid
// Theme.pictureGround (#000000), draws ZERO persistent chrome at rest over live
// video, shows PlayStatusBanner strictly for abnormal/in-flight conditions,
// hosts the opt-in non-interactive 2 Hz PlayTelemetryHud, and summons
// PlayCommandOverlay on explicit intent (single-click picture, windowed Escape,
// Tab, Shift+F10, Menu). Exact Escape precedence: close dialog -> dismiss
// overlay -> exit fullscreen -> summon overlay in windowed mode. Escape NEVER
// stops the stream; Alt+F4 / OS window close performs Leave stream.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import "kit" as Kit

ApplicationWindow {
    id: playWindow

    // Main window geometry used to center the first opening on the same display.
    property int hostWindowX: 0
    property int hostWindowY: 0
    property int hostWindowWidth: Tokens.windowDefaultWidth
    property int hostWindowHeight: Tokens.windowDefaultHeight

    readonly property var stateMap: App.playWindowState
    readonly property string pcId: String(stateMap.pcId || "")
    readonly property string pcLabel: String(stateMap.pcLabel || qsTr("PC"))
    readonly property string appId: String(stateMap.appId || "")
    readonly property string appKind: String(stateMap.appKind || "")
    readonly property string displayAppName: {
        const raw = String(stateMap.appName || "");
        if (raw.length > 0)
            return raw;
        if (playWindow.appKind === "desktop" || playWindow.appId === "desktop")
            return qsTr("Desktop");
        return "";
    }
    readonly property string stillRunningAppId: String(stateMap.stillRunningAppId || playWindow.appId)
    readonly property string stillRunningAppName: {
        const raw = String(stateMap.stillRunningAppName || "");
        if (raw.length > 0)
            return raw;
        return playWindow.displayAppName;
    }
    readonly property bool isFullScreen: playWindow.visibility === Window.FullScreen
    readonly property bool anyConfirmOpen: closeAppConfirm.visible
                                           || forceCloseConfirm.visible
                                           || destinationSheet.visible
    readonly property bool overlayVisible: commandOverlay.overlayOpen
                                           || quickSettingsDrawer.drawerOpen
                                           || audioStreamDrawer.drawerOpen
                                           || rosterDrawer.drawerOpen
                                           || virtualKeyboard.keyboardOpen
    // Interactive overlays capture local mouse & keyboard and pause remote
    // gamepad forwarding. Non-interactive HUD/banners block only Direct DXGI
    // (so QRhi composites them cleanly) without breaking Desktop Mode mouse!
    readonly property bool interactiveOverlayOpen: playWindow.overlayVisible
                                                   || playWindow.anyConfirmOpen
    readonly property bool directPresenterBlocked: playWindow.interactiveOverlayOpen
                                                   || telemetryHud.visible
                                                   || statusBanner.visible

    property int priorVisibility: Window.Windowed
    property bool geometryReady: false
    property int normalX: 0
    property int normalY: 0
    property int normalWidth: Tokens.playWindowDefaultWidth
    property int normalHeight: Tokens.playWindowDefaultHeight
    property bool cursorIdle: false

    visible: false
    transientParent: null
    color: Theme.pictureGround
    minimumWidth: Tokens.playWindowMinWidth
    minimumHeight: Tokens.playWindowMinHeight
    width: Tokens.playWindowDefaultWidth
    height: Tokens.playWindowDefaultHeight
    title: playWindow.displayAppName.length > 0
        ? qsTr("%1 · %2").arg(playWindow.displayAppName).arg(playWindow.pcLabel)
        : playWindow.pcLabel

    function recordNormalBounds() {
        if (!playWindow.geometryReady || playWindow.visibility !== Window.Windowed)
            return;
        if (playWindow.width <= 0 || playWindow.height <= 0)
            return;
        playWindow.normalX = Math.round(playWindow.x);
        playWindow.normalY = Math.round(playWindow.y);
        playWindow.normalWidth = Math.round(playWindow.width);
        playWindow.normalHeight = Math.round(playWindow.height);
    }

    function persistGeometry() {
        if (!playWindow.geometryReady)
            return;
        if (playWindow.visibility === Window.Windowed)
            playWindow.recordNormalBounds();
        if (playWindow.normalWidth > 0 && playWindow.normalHeight > 0) {
            App.savePlayWindowGeometry(playWindow.normalX, playWindow.normalY,
                                       playWindow.normalWidth, playWindow.normalHeight);
        }
    }

    function scheduleGeometrySave() {
        if (!playWindow.geometryReady || playWindow.visibility !== Window.Windowed)
            return;
        playWindow.recordNormalBounds();
        saveTimer.restart();
    }

    function noteCursorActivity() {
        playWindow.cursorIdle = false;
        if (playWindow.isFullScreen)
            cursorHideTimer.restart();
        else
            cursorHideTimer.stop();
    }

    function openWindowed() {
        ChromeBridge.refreshScreenReaderState();
        const rect = App.restoredPlayWindowGeometry(
            playWindow.hostWindowX, playWindow.hostWindowY,
            playWindow.hostWindowWidth, playWindow.hostWindowHeight);
        playWindow.geometryReady = false;
        if (rect && rect.width > 0 && rect.height > 0) {
            playWindow.x = rect.x;
            playWindow.y = rect.y;
            playWindow.width = rect.width;
            playWindow.height = rect.height;
            playWindow.normalX = rect.x;
            playWindow.normalY = rect.y;
            playWindow.normalWidth = rect.width;
            playWindow.normalHeight = rect.height;
        }
        playWindow.priorVisibility = Window.Windowed;
        playWindow.cursorIdle = false;
        commandOverlay.dismiss();
        if (closeAppConfirm.visible)
            closeAppConfirm.close();
        if (forceCloseConfirm.visible)
            forceCloseConfirm.close();
        ChromeBridge.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        if (App.handheldMode)
            playWindow.showFullScreen();
        else
            playWindow.showNormal();
        playWindow.raise();
        playWindow.requestActivate();
        ChromeBridge.applyPlayWindowChrome(playWindow);
        ChromeBridge.attachDesktopInputWindow(playWindow);
        ChromeBridge.setDesktopInputMode(App.sessionInputMode);
        ChromeBridge.setDesktopInteractiveOverlayOpen(playWindow.interactiveOverlayOpen);
        App.setPlayChromeInteractive(playWindow.interactiveOverlayOpen);
        App.refreshDisplayProbe();
        playWindow.geometryReady = true;
        App.setPlayWindowState(playWindow.visible, playWindow.visibility === Window.Minimized);
    }

    function bringToFront() {
        if (!playWindow.visible) {
            playWindow.openWindowed();
            return;
        }
        if (playWindow.visibility === Window.Minimized)
            playWindow.showNormal();
        playWindow.raise();
        playWindow.requestActivate();
    }

    function toggleFullscreen() {
        if (playWindow.isFullScreen) {
            if (playWindow.priorVisibility === Window.Maximized)
                playWindow.showMaximized();
            else
                playWindow.showNormal();
        } else {
            playWindow.persistGeometry();
            playWindow.priorVisibility = playWindow.visibility === Window.Maximized
                ? Window.Maximized : Window.Windowed;
            playWindow.showFullScreen();
        }
        ChromeBridge.applyPlayWindowChrome(playWindow);
        playWindow.noteCursorActivity();
    }

    function handleEscapeKey() {
        if (destinationSheet.visible) {
            destinationSheet.close();
            return;
        }
        if (rosterDrawer.drawerOpen) {
            rosterDrawer.drawerOpen = false;
            return;
        }
        if (audioStreamDrawer.drawerOpen) {
            audioStreamDrawer.drawerOpen = false;
            return;
        }
        if (quickSettingsDrawer.drawerOpen) {
            quickSettingsDrawer.drawerOpen = false;
            return;
        }
        if (virtualKeyboard.keyboardOpen) {
            virtualKeyboard.keyboardOpen = false;
            return;
        }
        const action = App.resolvePlayEscapeAction(
            playWindow.anyConfirmOpen, commandOverlay.overlayOpen, playWindow.isFullScreen);
        if (action === "closeDialog") {
            if (forceCloseConfirm.visible)
                forceCloseConfirm.close();
            else if (closeAppConfirm.visible)
                closeAppConfirm.close();
        } else if (action === "dismissOverlay") {
            commandOverlay.dismiss();
            rootItem.forceActiveFocus(Qt.ShortcutFocusReason);
        } else if (action === "exitFullScreen") {
            playWindow.toggleFullscreen();
        } else {
            commandOverlay.summon(true);
        }
    }

    function runSoundAction() {
        if (playWindow.pcId.length === 0)
            return;
        const action = String(playWindow.stateMap.soundAction || playWindow.stateMap.pillSoundAction || "none");
        if (action === "mute")
            App.setScreenSoundOff(playWindow.pcId);
        else if (action === "unmute" || action === "soundWithScreen")
            App.setScreenSoundWithScreen(playWindow.pcId);
        else if (action === "soundHere")
            App.setScreenSoundHere(playWindow.pcId, true);
    }

    function syncPlayOpenState() {
        if (App.playWindowOpen) {
            if (!playWindow.visible)
                playWindow.openWindowed();
        } else if (playWindow.visible) {
            saveTimer.stop();
            cursorHideTimer.stop();
            playWindow.persistGeometry();
            commandOverlay.dismiss();
            quickSettingsDrawer.drawerOpen = false;
            audioStreamDrawer.drawerOpen = false;
            rosterDrawer.drawerOpen = false;
            virtualKeyboard.keyboardOpen = false;
            if (destinationSheet.visible)
                destinationSheet.close();
            ChromeBridge.setDesktopInteractiveOverlayOpen(false);
            App.setPlayChromeInteractive(false);
            ChromeBridge.releaseDesktopKeys();
            ChromeBridge.attachDesktopInputWindow(null);
            if (closeAppConfirm.visible)
                closeAppConfirm.close();
            if (forceCloseConfirm.visible)
                forceCloseConfirm.close();
            playWindow.hide();
            App.setPlayWindowState(false, false);
        }
    }

    Timer {
        id: saveTimer
        interval: 400
        repeat: false
        onTriggered: playWindow.persistGeometry()
    }

    Timer {
        id: cursorHideTimer
        interval: 4000
        repeat: false
        onTriggered: playWindow.cursorIdle = true
    }

    onXChanged: playWindow.scheduleGeometrySave()
    onYChanged: playWindow.scheduleGeometrySave()
    onWidthChanged: playWindow.scheduleGeometrySave()
    onHeightChanged: playWindow.scheduleGeometrySave()
    onIsFullScreenChanged: playWindow.noteCursorActivity()
    onInteractiveOverlayOpenChanged: {
        ChromeBridge.setDesktopInteractiveOverlayOpen(playWindow.interactiveOverlayOpen);
        App.setPlayChromeInteractive(playWindow.interactiveOverlayOpen);
    }
    onVisibleChanged: {
        if (playWindow.visible)
            ChromeBridge.applyPlayWindowChrome(playWindow);
        App.setPlayWindowState(playWindow.visible, playWindow.visibility === Window.Minimized);
    }
    onVisibilityChanged: {
        if (playWindow.visible)
            ChromeBridge.applyPlayWindowChrome(playWindow);
        playWindow.scheduleGeometrySave();
        App.setPlayWindowState(playWindow.visible, playWindow.visibility === Window.Minimized);
    }
    onActiveChanged: {
        if (playWindow.active)
            ChromeBridge.refreshScreenReaderState();
    }
    onScreenChanged: {
        if (playWindow.visible) {
            ChromeBridge.applyPlayWindowChrome(playWindow);
            App.refreshDisplayProbe();
        }
    }

    // Closing the Play window (Close button or Alt+F4) performs Leave stream:
    // POST /api/screen {"video":"none"}, keeping the app running on the PC.
    onClosing: function (close) {
        saveTimer.stop();
        cursorHideTimer.stop();
        playWindow.persistGeometry();
        close.accepted = false;
        if (Boolean(playWindow.stateMap.multiStream) && playWindow.pcId.length > 0)
            App.leaveOwnStream(playWindow.pcId);
        else
            App.closePlayWindow();
    }

    Connections {
        target: App
        function onScreenStateChanged() { playWindow.syncPlayOpenState(); }
        function onRaisePlayWindowRequested() { playWindow.bringToFront(); }
        function onSessionInputModeChanged() {
            ChromeBridge.setDesktopInputMode(App.sessionInputMode);
        }
        function onPointerLockedChanged() {
            ChromeBridge.setDesktopPointerLocked(App.pointerLocked);
        }
    }

    Connections {
        target: ChromeBridge
        function onPlayCommandOverlayRequested() {
            if (!commandOverlay.overlayOpen)
                commandOverlay.summon(true);
            else
                commandOverlay.dismiss();
        }
    }

    Connections {
        target: App
        function onVirtualKeyboardToggleRequested() {
            if (playWindow.visible) {
                virtualKeyboard.keyboardOpen = !virtualKeyboard.keyboardOpen;
            }
        }
    }

    Connections {
        target: App.gamepadNav
        function onCommandOverlayChordPressed() {
            if (playWindow.visible) {
                if (!commandOverlay.overlayOpen)
                    commandOverlay.summon(true);
                else
                    commandOverlay.dismiss();
            }
        }
    }

    Component.onCompleted: playWindow.syncPlayOpenState()
    Component.onDestruction: {
        saveTimer.stop();
        cursorHideTimer.stop();
        playWindow.persistGeometry();
        App.setPlayWindowState(false, false);
    }

    Item {
        id: rootItem
        anchors.fill: parent
        focus: true

        Keys.onPressed: function (event) {
            if (event.key === Qt.Key_F11) {
                playWindow.toggleFullscreen();
                event.accepted = true;
            } else if (event.key === Qt.Key_Escape) {
                playWindow.handleEscapeKey();
                event.accepted = true;
            } else if (event.key === Qt.Key_Tab) {
                if (!commandOverlay.overlayOpen) {
                    commandOverlay.summon(true);
                    event.accepted = true;
                }
            } else if (event.key === Qt.Key_Menu
                       || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                commandOverlay.summon(true);
                event.accepted = true;
            }
        }

        ScreenPlaySurface {
            id: surface
            objectName: "playSurface"
            anchors.fill: parent
            overlayActive: playWindow.directPresenterBlocked
            interactiveOverlayOpen: playWindow.interactiveOverlayOpen
            pointerLocked: App.pointerLocked
            desktopModeActive: App.sessionInputMode === "desktop"
            framePacingMode: String(playWindow.stateMap.framePacingMode || "auto")
            hideCursor: (playWindow.isFullScreen
                         && playWindow.cursorIdle
                         && !playWindow.interactiveOverlayOpen)
                        || App.pointerLocked
            onCursorActivity: playWindow.noteCursorActivity()
            onPointerPressed: rootItem.forceActiveFocus(Qt.MouseFocusReason)
            onDesktopPointerAbs: function (normX, normY, buttons, wheelV, wheelH, hasMove, hasButtons, hasScroll) {
                App.sendDesktopPointerAbs(normX, normY, buttons, wheelV, wheelH,
                                          hasMove, hasButtons, hasScroll);
            }
            onPictureSingleClicked: {
                if (commandOverlay.overlayOpen)
                    commandOverlay.dismiss();
                else
                    commandOverlay.summon(false);
            }
            onToggleFullscreenRequested: playWindow.toggleFullscreen()
        }

        // Opt-in 2 Hz telemetry HUD (Off | Compact | Full; pointer-passthrough).
        PlayTelemetryHud {
            id: telemetryHud
            objectName: "playTelemetryHud"
            anchors.left: parent.left
            anchors.leftMargin: Tokens.s8
            anchors.top: parent.top
            anchors.topMargin: commandOverlay.overlayOpen ? (Tokens.s8 + Tokens.s24) : Tokens.s8
            pcId: playWindow.pcId
            hudEnabled: App.playTelemetryHudEnabled
            hudMode: App.telemetryHudMode
            overlayVisible: commandOverlay.overlayOpen
            stateMap: playWindow.stateMap

            Behavior on anchors.topMargin {
                NumberAnimation {
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                    easing.type: Easing.OutCubic
                }
            }
        }

        // Non-blocking transient status banner for abnormal / in-flight states only.
        PlayStatusBanner {
            id: statusBanner
            objectName: "playStatusBanner"
            anchors.top: parent.top
            anchors.topMargin: commandOverlay.overlayOpen ? (Tokens.s24 + Tokens.s4) : Tokens.s8
            anchors.horizontalCenter: parent.horizontalCenter
            appName: playWindow.displayAppName
            appStarting: Boolean(playWindow.stateMap.appStarting)
            hasFirstFrame: Boolean(playWindow.stateMap.hasFirstFrame) || surface.hasFrame
            viewerStalled: Boolean(playWindow.stateMap.viewerStalled)
            cannotCapture: Boolean(playWindow.stateMap.cannotCapture)
            closingApp: Boolean(playWindow.stateMap.closingApp)
            appStillRunning: Boolean(playWindow.stateMap.appStillRunning)
                             || Boolean(playWindow.stateMap.stillRunningTransient)
            stillRunningAppName: playWindow.stillRunningAppName
            soundFailedTransient: Boolean(playWindow.stateMap.soundFailedTransient)
            soundOffTransient: Boolean(playWindow.stateMap.soundOffTransient)
            applyingSettings: Boolean(playWindow.stateMap.applyingSettings)
            switchingSettings: Boolean(playWindow.stateMap.switchingSettings)
            reconfigureNotice: String(playWindow.stateMap.reconfigureNotice || "")

            onForceCloseRequested: forceCloseConfirm.open()
            onDismissStillRunningRequested: {
                if (playWindow.pcId.length > 0)
                    App.dismissStillRunningBanner(playWindow.pcId);
            }
        }

        // On-demand video-player command overlay (hidden at rest).
        PlayCommandOverlay {
            id: commandOverlay
            anchors.fill: parent
            pcLabel: playWindow.pcLabel
            displayAppName: playWindow.displayAppName
            soundAction: String(playWindow.stateMap.soundAction || playWindow.stateMap.pillSoundAction || "mute")
            pillSoundAction: String(playWindow.stateMap.pillSoundAction || "")
            mutedLocally: Boolean(playWindow.stateMap.mutedLocally)
            showCloseApp: Boolean(playWindow.stateMap.showCloseApp)
            appStillRunning: Boolean(playWindow.stateMap.appStillRunning)
                             || Boolean(playWindow.stateMap.stillRunningTransient)
            telemetryEnabled: App.playTelemetryHudEnabled
            telemetryMode: App.telemetryHudMode
            sessionInputMode: App.sessionInputMode
            pointerLocked: App.pointerLocked
            canSyncClipboard: Boolean(playWindow.stateMap.canSyncClipboard)
            canMoveDestination: Boolean(playWindow.stateMap.isSatellite)
            multiStream: Boolean(playWindow.stateMap.multiStream)
            myInputPolicyLabel: String(playWindow.stateMap.myInputPolicyLabel || "")
            activeViewerCount: Number(playWindow.stateMap.activeViewerCount || 1)
            diagnosticCode: String(playWindow.stateMap.diagnosticCode || "")
            diagnosticAction: Number(playWindow.stateMap.diagnosticAction || 0)
            switchableApps: playWindow.stateMap.switchableApps || []
            currentAppId: playWindow.appId
            isFullScreen: playWindow.isFullScreen
            confirmOpen: playWindow.anyConfirmOpen || quickSettingsDrawer.drawerOpen
                         || audioStreamDrawer.drawerOpen
                         || rosterDrawer.drawerOpen
                         || virtualKeyboard.keyboardOpen
            screenReaderActive: ChromeBridge.screenReaderActive

            onDismissed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
            onLeaveStreamRequested: {
                commandOverlay.dismiss();
                if (Boolean(playWindow.stateMap.multiStream) && playWindow.pcId.length > 0)
                    App.leaveOwnStream(playWindow.pcId);
                else
                    App.closePlayWindow();
            }
            onCloseAppRequested: closeAppConfirm.open()
            onForceCloseRequested: forceCloseConfirm.open()
            onToggleTelemetryRequested: {
                const cur = App.telemetryHudMode;
                if (cur === "off")
                    App.setTelemetryHudMode("compact");
                else if (cur === "compact")
                    App.setTelemetryHudMode("full");
                else
                    App.setTelemetryHudMode("off");
                commandOverlay.restartAutoHide();
            }
            onSoundActionRequested: {
                playWindow.runSoundAction();
                commandOverlay.restartAutoHide();
            }
            onOpenAudioStreamRequested: {
                audioStreamDrawer.drawerOpen = !audioStreamDrawer.drawerOpen;
                quickSettingsDrawer.drawerOpen = false;
                rosterDrawer.drawerOpen = false;
                virtualKeyboard.keyboardOpen = false;
            }
            onToggleFullscreenRequested: {
                playWindow.toggleFullscreen();
                commandOverlay.restartAutoHide();
            }
            onToggleInputModeRequested: {
                App.toggleSessionInputMode();
                commandOverlay.restartAutoHide();
            }
            onTogglePointerLockRequested: {
                App.setPointerLocked(!App.pointerLocked);
                commandOverlay.dismiss();
            }
            onOpenQuickSettingsRequested: {
                quickSettingsDrawer.drawerOpen = !quickSettingsDrawer.drawerOpen;
                audioStreamDrawer.drawerOpen = false;
                rosterDrawer.drawerOpen = false;
                virtualKeyboard.keyboardOpen = false;
            }
            onOpenVirtualKeyboardRequested: {
                virtualKeyboard.keyboardOpen = !virtualKeyboard.keyboardOpen;
                quickSettingsDrawer.drawerOpen = false;
                audioStreamDrawer.drawerOpen = false;
                rosterDrawer.drawerOpen = false;
            }
            onOpenDestinationRequested: {
                if (playWindow.pcId.length > 0)
                    destinationSheet.openFor(playWindow.pcId, playWindow.pcLabel);
            }
            onOpenRosterRequested: {
                rosterDrawer.drawerOpen = !rosterDrawer.drawerOpen;
                quickSettingsDrawer.drawerOpen = false;
                audioStreamDrawer.drawerOpen = false;
                virtualKeyboard.keyboardOpen = false;
            }
            onDiagnosticFixRequested: function (actionCode) {
                if (actionCode === 2 && playWindow.pcId.length > 0) {
                    App.reconnectConnection(playWindow.pcId);
                } else {
                    quickSettingsDrawer.drawerOpen = true;
                    audioStreamDrawer.drawerOpen = false;
                    rosterDrawer.drawerOpen = false;
                    virtualKeyboard.keyboardOpen = false;
                }
            }
            onSyncClipboardRequested: {
                App.syncClipboardNow();
                commandOverlay.restartAutoHide();
            }
            onSpecialKeyRequested: function (keyToken) {
                App.sendSpecialKey(keyToken);
                commandOverlay.restartAutoHide();
            }
            onSwitchAppRequested: function (targetAppId) {
                if (playWindow.pcId.length > 0 && targetAppId.length > 0)
                    App.playScreenApp(playWindow.pcId, targetAppId);
                commandOverlay.dismiss();
            }
        }

        PlayQuickSettingsDrawer {
            id: quickSettingsDrawer
            objectName: "playQuickSettingsDrawer"
            anchors.right: parent.right
            anchors.rightMargin: Tokens.s6
            anchors.top: parent.top
            anchors.topMargin: Tokens.s24 + Tokens.s4
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Tokens.s24 + Tokens.s8
            pcId: playWindow.pcId
            appId: playWindow.appId
            onCloseRequested: quickSettingsDrawer.drawerOpen = false
        }

        PlayAudioStreamDrawer {
            id: audioStreamDrawer
            objectName: "playAudioStreamDrawer"
            anchors.right: parent.right
            anchors.rightMargin: Tokens.s6
            anchors.top: parent.top
            anchors.topMargin: Tokens.s24 + Tokens.s4
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Tokens.s24 + Tokens.s8
            pcId: playWindow.pcId
            appId: playWindow.appId
            stateMap: playWindow.stateMap
            onCloseRequested: audioStreamDrawer.drawerOpen = false
        }

        MultiStreamRosterDrawer {
            id: rosterDrawer
            objectName: "playRosterDrawer"
            anchors.right: parent.right
            anchors.rightMargin: Tokens.s6
            anchors.top: parent.top
            anchors.topMargin: Tokens.s24 + Tokens.s4
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Tokens.s24 + Tokens.s8
            pcId: playWindow.pcId
            onCloseRequested: rosterDrawer.drawerOpen = false
        }

        PlayVirtualKeyboard {
            id: virtualKeyboard
            objectName: "playVirtualKeyboard"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Tokens.s24 + Tokens.s8
            width: Math.min(Tokens.contentMaxReading, parent.width - Tokens.s12)
            height: Tokens.s24 * 7
            onTextSubmitted: function (text) { App.sendVirtualKeyboardText(text); }
            onSpecialKeyPressed: function (keyToken) { App.sendSpecialKey(keyToken); }
            onCloseRequested: virtualKeyboard.keyboardOpen = false
        }
    }

    PlayDestinationSheet {
        id: destinationSheet
        objectName: "playDestinationSheet"
        onDestinationSelected: function (kind, targetId, label) {
            if (playWindow.pcId.length > 0)
                App.moveScreenToDestination(playWindow.pcId, kind, targetId);
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(playWindow.displayAppName)
        bodyText: qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
                  + "\n\n"
                  + qsTr("The picture stops on every device when it has closed.")
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (playWindow.pcId.length > 0 && playWindow.appId.length > 0)
                App.closeScreenApp(playWindow.pcId, playWindow.appId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseConfirm
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(playWindow.stillRunningAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(playWindow.stillRunningAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseConfirm.close();
            if (playWindow.pcId.length > 0 && playWindow.stillRunningAppId.length > 0)
                App.forceCloseScreenApp(playWindow.pcId, playWindow.stillRunningAppId);
        }
    }
}
