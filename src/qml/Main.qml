// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The entry window: frameless, with the C++ chrome filter supplying
// snap/resize and WindowTitleBar bleeding into the body so bar and content
// share one surface. It owns the close policies the shell cannot see —
// hide-to-background, the keep-awake confirm and the wizard leave guard — and
// all of them run before the window may go.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import "kit" as Kit

ApplicationWindow {
    id: root
    width: Tokens.windowDefaultWidth
    height: Tokens.windowDefaultHeight
    minimumWidth: Tokens.windowMinWidth
    minimumHeight: Tokens.windowMinHeight
    readonly property bool hideAtLaunch:
        App.startInBackground && !App.onboardingNeeded && App.settings.runInBackground && App.settings.trayAvailable
    visible: !hideAtLaunch
    title: qsTr("Dish")

    // The C++ FramelessWindowChrome filter restores the native snap/resize/
    // shadow this flag strips. The button HINTS are load-bearing, not
    // decoration: Qt maps them onto Win32 style bits, and FramelessWindowHint
    // alone leaves a bare WS_POPUP with no WS_MAXIMIZEBOX — without that bit
    // Windows treats the window as unmaximizable at all (caption double-click
    // dead, no system-menu Maximize, no Snap Layouts over the HTMAXBUTTON
    // region). They draw nothing; WM_NCCALCSIZE still zeroes the non-client
    // area. Necessary but not sufficient for the maximize BUTTON: that region
    // is non-client, so FramelessWindowChrome runs the press itself.
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowSystemMenuHint
           | Qt.WindowMinimizeButtonHint | Qt.WindowMaximizeButtonHint
           | Qt.WindowCloseButtonHint

    // ALWAYS the themed solid, never a transparent Mica body: the backdrop
    // composed to near-black and drifted with the wallpaper. The chrome filter
    // still extends the frame for the native shadow and snap.
    color: Theme.background

    // Set once both guards have cleared, so the re-entrant close() the guard
    // callback issues passes straight through.
    property bool closeApproved: false
    property bool quitFinalized: false
    property bool geometryReady: false
    property var queuedDeepLink: null
    property int normalX: 0
    property int normalY: 0
    property int normalWidth: Tokens.windowDefaultWidth
    property int normalHeight: Tokens.windowDefaultHeight

    function recordNormalBounds() {
        if (!root.geometryReady || root.visibility !== Window.Windowed)
            return;
        if (root.width <= 0 || root.height <= 0)
            return;
        root.normalX = Math.round(root.x);
        root.normalY = Math.round(root.y);
        root.normalWidth = Math.round(root.width);
        root.normalHeight = Math.round(root.height);
    }

    function persistWindowGeometry() {
        if (!root.geometryReady)
            return;
        if (root.visibility === Window.Windowed)
            root.recordNormalBounds();
        if (root.normalWidth <= 0 || root.normalHeight <= 0)
            return;
        const isMaximized = root.visibility === Window.Maximized;
        App.saveWindowGeometry(root.normalX, root.normalY, root.normalWidth,
                               root.normalHeight, isMaximized);
    }

    function scheduleGeometrySave() {
        if (!root.geometryReady)
            return;
        if (root.visibility === Window.Windowed)
            root.recordNormalBounds();
        if (root.visibility === Window.Windowed || root.visibility === Window.Maximized)
            geometrySaveTimer.restart();
    }

    Timer {
        id: geometrySaveTimer
        interval: 400
        repeat: false
        onTriggered: root.persistWindowGeometry()
    }

    onXChanged: root.scheduleGeometrySave()
    onYChanged: root.scheduleGeometrySave()
    onWidthChanged: root.scheduleGeometrySave()
    onHeightChanged: root.scheduleGeometrySave()
    onVisibilityChanged: root.scheduleGeometrySave()

    function restoreAndActivate() {
        if (root.visibility === Window.Minimized)
            root.showNormal();
        root.show();
        root.raise();
        root.requestActivate();
    }

    Timer {
        id: quitFlushFallbackTimer
        interval: 500
        repeat: false
        onTriggered: root.finishApproveClose()
    }

    function finishApproveClose() {
        if (root.quitFinalized)
            return;
        root.quitFinalized = true;
        // Qt.quit(), not close(): quitOnLastWindowClosed is false so the process
        // outlives its window, and closing one would only hide it.
        Qt.callLater(function () { Qt.quit(); });
    }

    function approveClose() {
        if (root.closeApproved)
            return;
        geometrySaveTimer.stop();
        root.persistWindowGeometry();
        root.closeApproved = true;
        if (App.play.hasActiveScreenOrSound) {
            quitFlushFallbackTimer.start();
            App.prepareQuitStopScreen();
        } else {
            App.prepareQuitStopScreen();
            root.finishApproveClose();
        }
    }

    function requestQuit() {
        const hasActiveMedia = shell.hasActiveStream || App.play.hasActiveScreenOrSound;
        const needsPrompt = hasActiveMedia || shell.hasPendingDraft;
        if (needsPrompt)
            root.restoreAndActivate();
        shell.requestNavigation(function () {
            if (shell.hasActiveStream || App.play.hasActiveScreenOrSound) {
                root.restoreAndActivate();
                quitConfirm.open();
            } else {
                root.approveClose();
            }
        });
    }

    function dispatchPendingDeepLink() {
        if (appRoot.depth > 1)
            return;
        const queued = root.queuedDeepLink;
        root.queuedDeepLink = null;
        const initial = App.takePendingDeepLink();
        const route = (queued && queued.target) ? queued : initial;
        if (route && route.target)
            shell.openDeepLink(route);
    }

    // The tray item and continuous foreground discovery follow true foreground visibility
    // (neither closed-to-tray nor minimized to taskbar).
    readonly property bool foregroundVisible: root.visible && root.visibility !== Window.Minimized
    onForegroundVisibleChanged: {
        App.setWindowVisible(root.foregroundVisible);
        Tokens.setWindowVisible(root.foregroundVisible);
    }

    Connections {
        target: App

        function onShowWindowRequested() {
            root.restoreAndActivate();
        }

        function onOpenDiagnosticsRequested() {
            root.restoreAndActivate();
            if (appRoot.depth <= 1)
                shell.openDiagnostics();
        }

        function onOpenSettingsRequested() {
            root.restoreAndActivate();
            if (appRoot.depth <= 1)
                shell.requestNavigation(function () { shell.selectDestination(3); });
        }

        function onDeepLinkRequested(route) {
            root.restoreAndActivate();
            if (appRoot.depth > 1)
                root.queuedDeepLink = route;
            else
                shell.openDeepLink(route);
        }

        function onQuitRequested() {
            root.requestQuit();
        }

        function onQuitScreenStopFinished() {
            if (root.closeApproved) {
                quitFlushFallbackTimer.stop();
                root.finishApproveClose();
            }
        }
    }

    // Windows sends no broadcast a Quick app can bind to for the "animate
    // controls inside windows" preference; re-sample whenever we regain focus,
    // and re-probe Bluetooth + Windows Startup Apps approval on return.
    onActiveChanged: {
        if (root.active) {
            Tokens.refreshSystemPreferences();
            App.setup.refreshBluetoothState();
            App.settings.refreshStartWithWindows();
        }
    }

    // Closing is an intent, not a fact: a page holding an unsaved draft gets
    // first refusal, and an active stream is confirmed rather than dropped.
    onClosing: function (close) {
        if (root.closeApproved)
            return;
        close.accepted = false;
        // A hide discards nothing, so it skips the leave guard and the
        // keep-awake confirm: the stream is meant to survive it.
        if (App.requestWindowClose()) {
            root.persistWindowGeometry();
            root.hide();
            return;
        }
        root.requestQuit();
    }

    WindowTitleBar {
        id: titleBar
        window: root
        visible: !App.handheldMode
        height: App.handheldMode ? 0 : Tokens.titleBarHeight
        railAutoCollapsed: shell.autoCollapsed
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
    }

    readonly property var activeRootItem: appRoot.currentItem

    Connections {
        target: ChromeBridge
        function onNavigateBackRequested() {
            if (appRoot.depth > 1) {
                const top = root.activeRootItem;
                if (top && typeof top.handleBack === "function" && top.handleBack())
                    return;
                appRoot.pop();
            } else {
                shell.handleBack();
            }
        }
    }

    // Transparent, so the window's themed body shows through. A first-run flow
    // is pushed here full-screen — over, not inside, the nav shell.
    StackView {
        id: appRoot
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: titleBar.bottom
        anchors.bottom: parent.bottom
        background: null

        pushEnter: Transition {
            NumberAnimation {
                property: "opacity"
                from: 0
                to: 1
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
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
            NumberAnimation {
                property: "opacity"
                from: 0
                to: 1
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }
        popExit: Transition {
            NumberAnimation {
                property: "opacity"
                from: 1
                to: 0
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }

        initialItem: AppShell {
            id: shell
            shellInteractive: appRoot.depth <= 1 && !App.play.playWindowOpen
        }

        onDepthChanged: {
            if (appRoot.depth <= 1)
                Qt.callLater(root.dispatchPendingDeepLink);
        }
    }

    Loader {
        id: playWindowLoader
        active: App.play.playWindowOpen
        sourceComponent: Component {
            ScreenPlayWindow {
                hostWindowX: Math.round(root.x)
                hostWindowY: Math.round(root.y)
                hostWindowWidth: Math.round(root.width)
                hostWindowHeight: Math.round(root.height)
            }
        }
    }

    Kit.ConfirmDialog {
        id: quitConfirm
        eyebrow: qsTr("Streaming")
        heading: qsTr("Stop streaming and quit?")
        bodyText: {
            if (!shell.hasActiveStream && App.play.hasActiveScreenOrSound) {
                if (App.play.playWindowOpen) {
                    if (App.keepAwakeReach === "display")
                        return qsTr("The screen stream will stop, and the display will no longer be kept awake.");
                    return qsTr("The screen stream will stop.");
                }
                return qsTr("PC sound playback will stop.");
            }
            if (shell.sessionLiveCount === 1 && shell.activeLivePcName.length > 0) {
                if (App.keepAwakeReach === "display")
                    return qsTr("Streaming to %1 will stop, and the display will no longer be kept awake.")
                        .arg(shell.activeLivePcName);
                if (App.keepAwakeReach === "system")
                    return qsTr("Streaming to %1 will stop, and the computer will no longer be kept awake.")
                        .arg(shell.activeLivePcName);
                return qsTr("Streaming to %1 will stop.").arg(shell.activeLivePcName);
            }
            if (shell.sessionLiveCount > 1) {
                if (App.keepAwakeReach === "display")
                    return qsTr("Streaming to %n PCs will stop, and the display will no longer be kept awake.",
                                "", shell.sessionLiveCount);
                if (App.keepAwakeReach === "system")
                    return qsTr("Streaming to %n PCs will stop, and the computer will no longer be kept awake.",
                                "", shell.sessionLiveCount);
                return qsTr("Streaming to %n PCs will stop.", "", shell.sessionLiveCount);
            }
            if (App.keepAwakeReach === "display")
                return qsTr("A controller is still streaming, and the display is being kept awake.");
            if (App.keepAwakeReach === "system")
                return qsTr("A controller is still streaming, and the computer is being kept awake.");
            return qsTr("A controller is still streaming.");
        }
        acceptText: qsTr("Quit")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            quitConfirm.close();
            root.approveClose();
        }
    }

    // Restore persisted window geometry clamped to connected screens (D-65 / D-80)
    // and launch first-run onboarding or any pending dish:// deep link.
    Component.onCompleted: {
        App.setWindowVisible(root.foregroundVisible);
        Tokens.setWindowVisible(root.foregroundVisible);
        const restored = App.restoredWindowGeometry();
        if (restored && restored.width > 0 && restored.height > 0) {
            root.x = restored.x;
            root.y = restored.y;
            root.width = restored.width;
            root.height = restored.height;
            root.normalX = restored.x;
            root.normalY = restored.y;
            root.normalWidth = restored.width;
            root.normalHeight = restored.height;
        }
        root.geometryReady = true;
        if (restored && restored.maximized && !root.hideAtLaunch)
            Qt.callLater(function () { root.showMaximized(); });

        if (App.onboardingNeeded) {
            const flow = appRoot.push(Qt.resolvedUrl("onboarding/OnboardingFlow.qml"));
            flow.completed.connect(function (runSetup) {
                appRoot.pop();
                App.markOnboardingComplete();
                if (runSetup)
                    shell.openSetupWizard("");
                else
                    Qt.callLater(root.dispatchPendingDeepLink);
            });
        } else {
            root.dispatchPendingDeepLink();
        }
    }
}
