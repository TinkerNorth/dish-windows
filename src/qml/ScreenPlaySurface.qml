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

    Component.onCompleted: ChromeBridge.attachScreenVideoItem(video)
    Component.onDestruction: ChromeBridge.attachScreenVideoItem(null)

    ScreenVideoItem {
        id: video
        anchors.fill: parent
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
        acceptedButtons: Qt.LeftButton
        cursorShape: surface.hideCursor ? Qt.BlankCursor : Qt.ArrowCursor
        onPositionChanged: surface.cursorActivity()
        onPressed: {
            surface.pointerPressed();
            surface.cursorActivity();
        }
        onClicked: {
            if (surface.singleClickDebounceMs <= 0)
                surface.pictureSingleClicked();
            else
                singleClickTimer.restart();
        }
        onDoubleClicked: {
            singleClickTimer.stop();
            surface.toggleFullscreenRequested();
        }
    }
}
