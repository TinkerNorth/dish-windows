// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-94 desktop play surface hosting ScreenVideoItem over Theme.pictureGround
// (#000000), attached to ScreenSessionCoordinator's ScreenVideoSink via
// ChromeBridge. Pointer movement reveals the PlayPill; double-click toggles
// native fullscreen; idle cursor hides in fullscreen alongside the pill.

import QtQuick
import Dish.Chrome

Rectangle {
    id: surface

    color: Theme.pictureGround

    property bool hideCursor: false

    readonly property ScreenVideoItem videoItem: video
    readonly property bool hasFrame: video.hasFrame
    readonly property int videoWidth: video.videoWidth
    readonly property int videoHeight: video.videoHeight
    readonly property bool zeroCopyActive: video.zeroCopyActive

    signal pointerActivity()
    signal pointerPressed()
    signal toggleFullscreenRequested()

    Component.onCompleted: ChromeBridge.attachScreenVideoItem(video)
    Component.onDestruction: ChromeBridge.attachScreenVideoItem(null)

    ScreenVideoItem {
        id: video
        anchors.fill: parent
    }

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: surface.hideCursor ? Qt.BlankCursor : Qt.ArrowCursor
        onPositionChanged: surface.pointerActivity()
        onPressed: {
            surface.pointerPressed();
            surface.pointerActivity();
        }
        onDoubleClicked: surface.toggleFullscreenRequested()
    }
}
