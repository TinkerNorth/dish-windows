// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ScreenPlayWindow — D-94 dedicated desktop Play window separate from the main
// four-place shell window. Renders the PC's picture aspect-fitted onto solid
// Theme.pictureGround (#000000), requests dark Win11 chrome even in Light mode,
// restores clamped windowed bounds (1280x720 default, 480x270 minimum), hosts
// the floating PlayPill, toggles native borderless fullscreen (F11 / double-click
// / pill menu), keeps Escape strictly for closing menus or exiting fullscreen,
// stops picture on window close (Alt+F4 / Close), and suspends display-sleep
// inhibition when minimized while keeping picture and sound live.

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
    readonly property bool isFullScreen: playWindow.visibility === Window.FullScreen

    property int priorVisibility: Window.Windowed
    property bool geometryReady: false
    property int normalX: 0
    property int normalY: 0
    property int normalWidth: Tokens.playWindowDefaultWidth
    property int normalHeight: Tokens.playWindowDefaultHeight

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
        ChromeBridge.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        playWindow.showNormal();
        playWindow.raise();
        playWindow.requestActivate();
        ChromeBridge.applyPlayWindowChrome(playWindow);
        playWindow.geometryReady = true;
        pill.reveal();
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
        pill.reveal();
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
        pill.reveal();
    }

    function syncPlayOpenState() {
        if (App.playWindowOpen) {
            if (!playWindow.visible)
                playWindow.openWindowed();
        } else if (playWindow.visible) {
            saveTimer.stop();
            playWindow.persistGeometry();
            pill.closeMenu();
            if (closeAppConfirm.visible)
                closeAppConfirm.close();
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

    onXChanged: playWindow.scheduleGeometrySave()
    onYChanged: playWindow.scheduleGeometrySave()
    onWidthChanged: playWindow.scheduleGeometrySave()
    onHeightChanged: playWindow.scheduleGeometrySave()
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

    // Closing the Play window (Close button or Alt+F4) stops the picture and its
    // attached sound via POST /api/screen {"video":"none"} and leaves the main
    // shell window intact.
    onClosing: function (close) {
        saveTimer.stop();
        playWindow.persistGeometry();
        close.accepted = false;
        App.closePlayWindow();
    }

    Connections {
        target: App
        function onScreenStateChanged() { playWindow.syncPlayOpenState(); }
        function onRaisePlayWindowRequested() { playWindow.bringToFront(); }
    }

    Component.onCompleted: playWindow.syncPlayOpenState()
    Component.onDestruction: {
        saveTimer.stop();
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
                if (closeAppConfirm.visible) {
                    closeAppConfirm.close();
                    event.accepted = true;
                } else if (pill.menuOpen) {
                    pill.closeMenu();
                    event.accepted = true;
                } else if (playWindow.isFullScreen) {
                    playWindow.toggleFullscreen();
                    event.accepted = true;
                }
                // Windowed Escape never closes the Play window or stops the picture (D-94).
            } else if (event.key === Qt.Key_Tab) {
                pill.reveal();
            } else if (event.key === Qt.Key_Menu
                       || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                pill.openMenu();
                event.accepted = true;
            }
        }

        ScreenPlaySurface {
            id: surface
            anchors.fill: parent
            hideCursor: playWindow.isFullScreen && !pill.pillVisible && !closeAppConfirm.visible
            onPointerActivity: pill.reveal()
            onPointerPressed: rootItem.forceActiveFocus(Qt.MouseFocusReason)
            onToggleFullscreenRequested: playWindow.toggleFullscreen()
        }

        PlayPill {
            id: pill
            anchors.top: parent.top
            anchors.topMargin: Tokens.s8
            anchors.horizontalCenter: parent.horizontalCenter
            pcLabel: playWindow.pcLabel
            appStarting: Boolean(playWindow.stateMap.appStarting)
            hasFirstFrame: Boolean(playWindow.stateMap.hasFirstFrame) || surface.hasFrame
            viewerStalled: Boolean(playWindow.stateMap.viewerStalled)
            cannotCapture: Boolean(playWindow.stateMap.cannotCapture)
            closingApp: Boolean(playWindow.stateMap.closingApp)
            stillRunningTransient: Boolean(playWindow.stateMap.stillRunningTransient)
            soundFailedTransient: Boolean(playWindow.stateMap.soundFailedTransient)
            soundOffTransient: Boolean(playWindow.stateMap.soundOffTransient)
            soundAction: String(playWindow.stateMap.pillSoundAction || "none")
            pictureFigures: String(playWindow.stateMap.pictureFigures || "")
            isFullScreen: playWindow.isFullScreen
            showCloseApp: Boolean(playWindow.stateMap.showCloseApp)
            screenReaderActive: ChromeBridge.screenReaderActive

            onSoundWithScreenRequested: {
                if (playWindow.pcId.length > 0)
                    App.setScreenSoundWithScreen(playWindow.pcId);
            }
            onSoundHereRequested: {
                if (playWindow.pcId.length > 0)
                    App.setScreenSoundHere(playWindow.pcId, true);
            }
            onToggleFullscreenRequested: playWindow.toggleFullscreen()
            onCloseAppRequested: closeAppConfirm.open()
            onStopRequested: App.closePlayWindow()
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
}
