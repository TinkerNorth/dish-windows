// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// StatusMark — Dish 1.0 status indicator pairing shape with colour so meaning
// never rests on hue alone (accessible under Windows Contrast Themes, D-46).

import QtQuick
import Dish.Chrome

Item {
    id: mark

    // "streaming" | "live" | "ready" | "connecting" | "warning" | "error" | "muted"
    property string stateToken: "muted"
    property int markSize: Tokens.dotSize

    implicitWidth: mark.markSize
    implicitHeight: mark.markSize

    readonly property color fillColor: Theme.contrastThemeActive
        ? (mark.stateToken === "connecting" ? Theme.primaryFill : Theme.onSurface)
        : (mark.stateToken === "streaming" || mark.stateToken === "live" ? Theme.success
           : mark.stateToken === "connecting" ? Theme.primary
           : mark.stateToken === "warning" ? Theme.warning
           : mark.stateToken === "error" ? Theme.error
           : Theme.muted)

    // Circle for live / ready / connecting / muted
    Rectangle {
        visible: mark.stateToken !== "warning" && mark.stateToken !== "error"
        anchors.centerIn: parent
        width: mark.markSize
        height: mark.markSize
        radius: mark.markSize / 2
        color: mark.stateToken === "ready" || mark.stateToken === "muted"
               ? "transparent" : mark.fillColor
        border.width: mark.stateToken === "ready" || mark.stateToken === "muted" ? 1.5 : 0
        border.color: mark.fillColor

        SequentialAnimation on opacity {
            running: mark.stateToken === "connecting" && mark.visible && Tokens.windowVisible
                     && !Tokens.reducedMotion
            loops: Animation.Infinite
            NumberAnimation { to: 0.35; duration: Tokens.durPulse }
            NumberAnimation { to: 1.0; duration: Tokens.durPulse }
        }
    }

    // Diamond for warning / error (distinct silhouette even in monochrome contrast)
    Rectangle {
        visible: mark.stateToken === "warning" || mark.stateToken === "error"
        anchors.centerIn: parent
        width: Math.max(6, Math.round(mark.markSize * 0.85))
        height: width
        rotation: 45
        radius: mark.stateToken === "warning" ? 1 : 0
        color: mark.stateToken === "error" ? mark.fillColor : "transparent"
        border.width: mark.stateToken === "warning" ? 1.5 : 0
        border.color: mark.fillColor
    }
}
