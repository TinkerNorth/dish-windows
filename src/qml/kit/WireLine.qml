// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The pad -> host wire. `live` is the only state that claims a working link;
// `transmitting` keeps the dashes and crawls them toward the host, because the
// wire must NOT read live until the bind has actually succeeded.
//
// GPU-accelerated pure Qt Quick scene-graph dashes (zero software Canvas paints)
// with all animations gated on visibility, window presence, and reducedMotion.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

Item {
    id: wire

    property bool live: false
    property string label: ""
    property bool showGlyph: true
    property bool transmitting: false

    readonly property color lineColor: (wire.live || wire.transmitting) ? Theme.primary
                                                                        : Theme.outline
    readonly property bool animating: wire.transmitting && !wire.live && wire.visible
                                      && Tokens.windowVisible && !Tokens.reducedMotion

    implicitWidth: 60
    implicitHeight: stack.implicitHeight

    component WireSegment: Item {
        id: seg

        height: 2
        clip: true

        Rectangle {
            visible: wire.live
            anchors.fill: parent
            color: wire.lineColor
        }

        Row {
            id: dashRow
            visible: !wire.live && seg.width > 0
            height: parent.height
            spacing: 4
            x: -8

            Repeater {
                model: !wire.live && seg.width > 0 ? Math.ceil(seg.width / 8) + 2 : 0
                delegate: Rectangle {
                    width: 4
                    height: 2
                    color: wire.lineColor
                }
            }

            XAnimator {
                id: dashAnim
                target: dashRow
                running: wire.animating && seg.width > 0
                loops: Animation.Infinite
                from: -8
                to: 0
                duration: Tokens.durBusy
                // Park on a phase boundary so a stopped wire never freezes mid-crawl.
                onRunningChanged: {
                    if (!dashAnim.running)
                        dashRow.x = -8;
                }
            }
        }
    }

    Column {
        id: stack
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: Tokens.s2

        Text {
            id: caption
            visible: wire.label.length > 0
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: wire.label
            elide: Text.ElideRight
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textCaption
            color: (wire.live || wire.transmitting) ? Theme.primary : Theme.mutedStrong
        }

        Item {
            id: line
            width: parent.width
            height: wire.showGlyph ? Tokens.glyphMd : 2

            readonly property real gap: wire.showGlyph ? Tokens.glyphMd / 2 + Tokens.s4 : 0
            readonly property real leftWidth: Math.max(0, line.width / 2 - line.gap)
            readonly property real rightX: Math.min(line.width, line.width / 2 + line.gap)
            readonly property real rightWidth: Math.max(0, line.width - line.rightX)

            WireSegment {
                x: 0
                y: (line.height - height) / 2
                width: line.leftWidth
            }

            WireSegment {
                x: line.rightX
                y: (line.height - height) / 2
                width: line.rightWidth
            }

            BrandGlyph {
                id: dish
                visible: wire.showGlyph
                anchors.centerIn: parent
                width: Tokens.glyphMd
                height: Tokens.glyphMd
                glyph: wire.live ? "dish-connected" : wire.transmitting ? "dish" : "dish-off"

                // The one sanctioned transient for a brand glyph: an opacity
                // pulse over the BASE asset, never a `*-animated` file (those
                // ship no <animate> and Qt runs no SMIL).
                SequentialAnimation on opacity {
                    running: wire.animating
                    loops: Animation.Infinite
                    alwaysRunToEnd: true
                    NumberAnimation { to: 0.45; duration: Tokens.durBusy / 2 }
                    NumberAnimation { to: 1.0; duration: Tokens.durBusy / 2 }
                }
            }
        }
    }
}
