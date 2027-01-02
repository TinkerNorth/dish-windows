// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ScreenPlayWindow — Thin desktop Play window shell hosting PlaySurfaceHost
// (driven by App.play PlayOverlayStack) plus a dedicated transparent
// click-through QWindow for PlayTelemetryHud so showing Compact or Full HUD
// NEVER disables DirectDxgiPresenter or native HDR10 output.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome

ApplicationWindow {
    id: playWindow

    // Main window geometry used to center the first opening on the same display.
    property int hostWindowX: 0
    property int hostWindowY: 0
    property int hostWindowWidth: Tokens.windowDefaultWidth
    property int hostWindowHeight: Tokens.windowDefaultHeight

    readonly property var stateMap: App.play.playWindowState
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
    readonly property bool overlayVisible: App.play.overlay.commandOverlayOpen
    readonly property bool anyConfirmOpen: App.play.overlay.hasConfirm
    readonly property bool interactiveOverlayOpen: surfaceHostItem.interactiveOverlayOpen
    readonly property bool directPresenterBlocked: surfaceHostItem.directPresenterBlocked
    readonly property alias surfaceHost: surfaceHostItem
    readonly property alias telemetryHud: telemetryHud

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
        App.play.overlay.clearAll();
        ChromeBridge.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        if (App.handheldMode)
            playWindow.showFullScreen();
        else
            playWindow.showNormal();
        playWindow.raise();
        playWindow.requestActivate();
        ChromeBridge.applyPlayWindowChrome(playWindow);
        ChromeBridge.attachDesktopInputWindow(playWindow);
        ChromeBridge.setDesktopInputMode(App.play.sessionInputMode);
        ChromeBridge.setDesktopInteractiveOverlayOpen(playWindow.interactiveOverlayOpen);
        App.play.playChromeInteractive = playWindow.interactiveOverlayOpen;
        App.streamSettings.refreshDisplayProbe();
        playWindow.geometryReady = true;
        App.play.setPlayWindowState(playWindow.visible, playWindow.visibility === Window.Minimized);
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
        surfaceHostItem.handlePlayBack("escape");
    }

    function syncPlayOpenState() {
        if (App.play.playWindowOpen) {
            if (!playWindow.visible)
                playWindow.openWindowed();
        } else if (playWindow.visible) {
            saveTimer.stop();
            cursorHideTimer.stop();
            playWindow.persistGeometry();
            App.play.overlay.clearAll();
            ChromeBridge.setDesktopInteractiveOverlayOpen(false);
            App.play.playChromeInteractive = false;
            ChromeBridge.releaseDesktopKeys();
            ChromeBridge.attachDesktopInputWindow(null);
            playWindow.hide();
            App.play.setPlayWindowState(false, false);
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
        App.play.playChromeInteractive = playWindow.interactiveOverlayOpen;
    }
    onVisibleChanged: {
        if (playWindow.visible)
            ChromeBridge.applyPlayWindowChrome(playWindow);
        App.play.setPlayWindowState(playWindow.visible, playWindow.visibility === Window.Minimized);
    }
    onVisibilityChanged: {
        if (playWindow.visible)
            ChromeBridge.applyPlayWindowChrome(playWindow);
        playWindow.scheduleGeometrySave();
        App.play.setPlayWindowState(playWindow.visible, playWindow.visibility === Window.Minimized);
    }
    onActiveChanged: {
        if (playWindow.active)
            ChromeBridge.refreshScreenReaderState();
    }
    onScreenChanged: {
        if (playWindow.visible) {
            ChromeBridge.applyPlayWindowChrome(playWindow);
            App.streamSettings.refreshDisplayProbe();
        }
    }

    // Closing the Play window (Close button or Alt+F4) performs Leave stream,
    // keeping the app running on the PC.
    onClosing: function (close) {
        saveTimer.stop();
        cursorHideTimer.stop();
        playWindow.persistGeometry();
        close.accepted = false;
        App.play.overlay.clearAll();
        if (Boolean(playWindow.stateMap.multiStream) && playWindow.pcId.length > 0)
            App.play.leaveOwnStream(playWindow.pcId);
        else
            App.play.closePlayWindow();
    }

    Connections {
        target: App.play
        function onScreenStateChanged() { playWindow.syncPlayOpenState(); }
        function onRaisePlayWindowRequested() { playWindow.bringToFront(); }
        function onSessionInputModeChanged() {
            ChromeBridge.setDesktopInputMode(App.play.sessionInputMode);
        }
        function onPointerLockedChanged() {
            ChromeBridge.setDesktopPointerLocked(App.play.pointerLocked);
        }
    }

    Component.onCompleted: playWindow.syncPlayOpenState()
    Component.onDestruction: {
        saveTimer.stop();
        cursorHideTimer.stop();
        playWindow.persistGeometry();
        App.play.setPlayWindowState(false, false);
    }

    PlaySurfaceHost {
        id: surfaceHostItem
        anchors.fill: parent
        pcId: playWindow.pcId
        pcLabel: playWindow.pcLabel
        appId: playWindow.appId
        appKind: playWindow.appKind
        displayAppName: playWindow.displayAppName
        stillRunningAppId: playWindow.stillRunningAppId
        stillRunningAppName: playWindow.stillRunningAppName
        stateMap: playWindow.stateMap
        isFullScreen: playWindow.isFullScreen
        cursorIdle: playWindow.cursorIdle
        windowVisible: playWindow.visible
        onCursorActivity: playWindow.noteCursorActivity()
        onToggleFullscreenRequested: playWindow.toggleFullscreen()
    }

    // Dedicated click-through transparent child Window for PlayTelemetryHud so
    // DirectDxgiPresenter & native HDR10 stay unblocked whenever HUD is visible.
    Window {
        id: hudWindow
        objectName: "playTelemetryHudWindow"
        transientParent: playWindow
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowTransparentForInput
               | Qt.WindowDoesNotAcceptFocus
        color: "transparent"
        visible: playWindow.visible && playWindow.visibility !== Window.Minimized
                 && telemetryHud.activeVisible && telemetryHud.hasContent
        x: Math.round(playWindow.x) + Tokens.s8
        y: Math.round(playWindow.y) + (App.play.overlay.commandOverlayOpen ? (Tokens.s8 + Tokens.s24) : Tokens.s8)
        width: Math.max(1, Math.ceil(telemetryHud.implicitWidth))
        height: Math.max(1, Math.ceil(telemetryHud.implicitHeight))

        onVisibleChanged: {
            if (hudWindow.visible)
                ChromeBridge.applyClickThroughHudWindow(hudWindow);
        }

        PlayTelemetryHud {
            id: telemetryHud
            objectName: "playTelemetryHud"
            pcId: playWindow.pcId
            hudEnabled: App.settings.playTelemetryHudEnabled
            hudMode: App.settings.telemetryHudMode
            overlayVisible: App.play.overlay.commandOverlayOpen
            stateMap: playWindow.stateMap
        }
    }
}
