// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-96 desktop play surface hosting ScreenVideoItem over Theme.pictureGround
// (#000000), attached to ScreenSessionCoordinator's ScreenVideoSink via
// ChromeBridge. Passive pointer movement NEVER reveals the command overlay (it
// only unhides an idle fullscreen cursor); single-click on the picture toggles
// the command overlay (debounced cleanly against double-click fullscreen).

import QtQuick
import Dish.Chrome

Rectangle {
    id: surface

    color: Theme.pictureGround

    property bool hideCursor: false
    property bool overlayActive: false
    property bool desktopModeActive: false
    property string framePacingMode: "auto"
    property int singleClickDebounceMs: 220

    readonly property ScreenVideoItem videoItem: video
    readonly property bool hasFrame: video.hasFrame
    readonly property int videoWidth: video.videoWidth
    readonly property int videoHeight: video.videoHeight
    readonly property bool zeroCopyActive: video.zeroCopyActive

    signal cursorActivity()
    signal pointerPressed()
    signal pictureSingleClicked()
    signal toggleFullscreenRequested()
    signal desktopPointerAbs(real normX, real normY, int buttons, int wheelV, int wheelH,
                             bool hasMove, bool hasButtons, bool hasScroll)

    function buttonMask(qtButtons) {
        let mask = 0;
        if (qtButtons & Qt.LeftButton) mask |= 1;
        if (qtButtons & Qt.RightButton) mask |= 2;
        if (qtButtons & Qt.MiddleButton) mask |= 4;
        if (qtButtons & Qt.BackButton) mask |= 8;
        if (qtButtons & Qt.ForwardButton) mask |= 16;
        return mask;
    }

    function resolvedStandardCursorShape() {
        if (surface.hideCursor)
            return Qt.BlankCursor;
        if (video.cursorVisible) {
            const s = video.cursorStandardShape;
            if (s === 2) return Qt.IBeamCursor;
            if (s === 3) return Qt.PointingHandCursor;
            if (s === 4) return Qt.CrossCursor;
            if (s === 5) return Qt.WaitCursor;
            if (s === 6) return Qt.SizeHorCursor;
            if (s === 7) return Qt.SizeVerCursor;
            if (s === 8) return Qt.SizeFDiagCursor;
            if (s === 9) return Qt.SizeBDiagCursor;
            if (s === 10) return Qt.SizeAllCursor;
            if (s === 11) return Qt.ForbiddenCursor;
            if (s === 12) return Qt.BusyCursor;
        }
        return Qt.ArrowCursor;
    }

    Component.onCompleted: ChromeBridge.attachScreenVideoItem(video)
    Component.onDestruction: ChromeBridge.attachScreenVideoItem(null)

    ScreenVideoItem {
        id: video
        anchors.fill: parent
        overlayActive: surface.overlayActive
        framePacingMode: surface.framePacingMode
    }

    Timer {
        id: singleClickTimer
        interval: Math.max(0, surface.singleClickDebounceMs)
        repeat: false
        onTriggered: surface.pictureSingleClicked()
    }

    MouseArea {
        id: surfaceMouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: surface.desktopModeActive
            ? (Qt.LeftButton | Qt.RightButton | Qt.MiddleButton | Qt.BackButton | Qt.ForwardButton)
            : Qt.LeftButton
        cursorShape: surface.resolvedStandardCursorShape()

        onPositionChanged: function (mouse) {
            surface.cursorActivity();
            if (surface.desktopModeActive && !surface.overlayActive
                && surfaceMouse.width > 0 && surfaceMouse.height > 0) {
                surface.desktopPointerAbs(mouse.x / surfaceMouse.width,
                                          mouse.y / surfaceMouse.height,
                                          surface.buttonMask(mouse.buttons), 0, 0,
                                          true, false, false);
            }
        }
        onPressed: function (mouse) {
            surface.pointerPressed();
            surface.cursorActivity();
            if (surface.desktopModeActive && !surface.overlayActive
                && surfaceMouse.width > 0 && surfaceMouse.height > 0) {
                surface.desktopPointerAbs(mouse.x / surfaceMouse.width,
                                          mouse.y / surfaceMouse.height,
                                          surface.buttonMask(mouse.buttons), 0, 0,
                                          true, true, false);
            }
        }
        onReleased: function (mouse) {
            if (surface.desktopModeActive && !surface.overlayActive
                && surfaceMouse.width > 0 && surfaceMouse.height > 0) {
                surface.desktopPointerAbs(mouse.x / surfaceMouse.width,
                                          mouse.y / surfaceMouse.height,
                                          surface.buttonMask(mouse.buttons), 0, 0,
                                          false, true, false);
            }
        }
        onWheel: function (wheel) {
            if (surface.desktopModeActive && !surface.overlayActive
                && surfaceMouse.width > 0 && surfaceMouse.height > 0) {
                surface.desktopPointerAbs(wheel.x / surfaceMouse.width,
                                          wheel.y / surfaceMouse.height,
                                          surface.buttonMask(wheel.buttons),
                                          Math.round(wheel.angleDelta.y),
                                          Math.round(wheel.angleDelta.x),
                                          false, false, true);
                wheel.accepted = true;
            }
        }
        onClicked: {
            if (surface.desktopModeActive && !surface.overlayActive)
                return;
            if (surface.singleClickDebounceMs <= 0)
                surface.pictureSingleClicked();
            else
                singleClickTimer.restart();
        }
        onDoubleClicked: {
            if (surface.desktopModeActive && !surface.overlayActive)
                return;
            singleClickTimer.stop();
            surface.toggleFullscreenRequested();
        }
    }
}
