// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Play-surface seam ready for D-94 desktop window chrome. Renders the incoming
// Protocol 6 video stream aspect-fitted onto Theme.pictureGround (#000000).

import QtQuick
import Dish.Chrome

Rectangle {
    id: surface

    color: Theme.pictureGround

    readonly property ScreenVideoItem videoItem: video
    readonly property bool hasFrame: video.hasFrame
    readonly property int videoWidth: video.videoWidth
    readonly property int videoHeight: video.videoHeight
    readonly property bool zeroCopyActive: video.zeroCopyActive

    ScreenVideoItem {
        id: video
        anchors.fill: parent
    }
}
