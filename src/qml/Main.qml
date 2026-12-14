// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The entry window: frameless, with the C++ chrome filter supplying
// snap/resize and WindowTitleBar bleeding into the body so bar and content
// share one surface. It owns the close policies the shell cannot see —
// hide-to-background, the keep-awake confirm and the wizard leave guard — and
// all of them run before the window may go.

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
    visible: true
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

    function approveClose() {
        root.closeApproved = true;
        // Qt.quit(), not close(): quitOnLastWindowClosed is false so the process
        // outlives its window, and closing one would only hide it.
        Qt.callLater(function () { Qt.quit(); });
    }

    // The tray item and continuous foreground discovery follow true foreground visibility
    // (neither closed-to-tray nor minimized to taskbar).
    readonly property bool foregroundVisible: root.visible && root.visibility !== Window.Minimized
    onForegroundVisibleChanged: App.setWindowVisible(root.foregroundVisible)
    Component.onCompleted: App.setWindowVisible(root.foregroundVisible)

    Connections {
        target: App

        function onShowWindowRequested() {
            if (root.visibility === Window.Minimized)
                root.showNormal();
            root.show();
            root.raise();
            root.requestActivate();
        }

        function onQuitRequested() {
            root.approveClose();
        }
    }

    // Windows sends no broadcast a Quick app can bind to for the "animate
    // controls inside windows" preference; re-sample whenever we regain focus,
    // and re-probe the Bluetooth radio so returning from ms-settings:bluetooth
    // immediately updates Setup Wizard and Settings.
    onActiveChanged: {
        if (root.active) {
            Tokens.refreshSystemPreferences();
            App.refreshBluetoothState();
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
            root.hide();
            return;
        }
        shell.requestNavigation(function () {
            // Gated on the stream, not on the keep-awake hold: turning keep-awake
            // off must not also remove the confirm before a live stream dies.
            if (App.streamingSlotCount > 0)
                quitConfirm.open();
            else
                root.approveClose();
        });
    }

    WindowTitleBar {
        id: titleBar
        window: root
        railAutoCollapsed: shell.autoCollapsed
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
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

        initialItem: AppShell { id: shell }
    }

    Kit.ConfirmDialog {
        id: quitConfirm
        eyebrow: qsTr("Streaming")
        heading: qsTr("Stop streaming and quit?")
        bodyText: App.keepAwakeReach === "display"
                  ? qsTr("A controller is still streaming, and the display is being kept awake.")
                  : App.keepAwakeReach === "system"
                    ? qsTr("A controller is still streaming, and the computer is being kept awake.")
                    : qsTr("A controller is still streaming.")
        acceptText: qsTr("Quit")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            quitConfirm.close();
            root.approveClose();
        }
    }

    // Clamp launch window size to available screen work area minus inset (D-080)
    // and launch first-run onboarding if needed. Skip is a completion too, or the
    // welcome loops forever.
    Component.onCompleted: {
        if (Screen.desktopAvailableWidth > 0) {
            root.width = Math.max(Tokens.windowMinWidth,
                                  Math.min(Tokens.windowDefaultWidth,
                                           Screen.desktopAvailableWidth - Tokens.pageInset));
        }
        if (Screen.desktopAvailableHeight > 0) {
            root.height = Math.max(Tokens.windowMinHeight,
                                   Math.min(Tokens.windowDefaultHeight,
                                            Screen.desktopAvailableHeight - Tokens.pageInset));
        }
        if (App.onboardingNeeded) {
            const flow = appRoot.push(Qt.resolvedUrl("onboarding/OnboardingFlow.qml"));
            flow.completed.connect(function (runSetup) {
                appRoot.pop();
                App.markOnboardingComplete();
                if (runSetup)
                    shell.openSetupWizard("");
            });
        }
    }
}
