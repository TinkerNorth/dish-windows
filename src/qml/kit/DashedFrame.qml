// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DashedFrame — GPU-rendered rounded-rectangle dashed border using QtQuick.Shapes,
// replacing the per-size CPU rasterized image://ui/dashed-rect provider.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes

Shape {
    id: frame

    property real radius: 8
    property color strokeColor: "transparent"
    property real strokeWidth: 1
    property var dashPattern: [3, 3]

    antialiasing: true
    preferredRendererType: Shape.CurveRenderer

    ShapePath {
        fillColor: "transparent"
        strokeColor: frame.strokeColor
        strokeWidth: frame.strokeWidth
        strokeStyle: ShapePath.DashLine
        dashPattern: frame.dashPattern
        capStyle: ShapePath.FlatCap
        joinStyle: ShapePath.RoundJoin

        PathRectangle {
            x: 0
            y: 0
            width: Math.max(0, frame.width)
            height: Math.max(0, frame.height)
            radius: frame.radius
            strokeAdjustment: frame.strokeWidth
        }
    }
}
