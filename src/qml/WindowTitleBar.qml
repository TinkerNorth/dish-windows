// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The custom title bar. NOT a separate surface: it has no background of its
// own, so the app bleeds into it. The hamburger cell is exactly the collapsed
// rail width, so the icon column reads as one continuous strip. Its rects go to
// the C++ chrome filter, which drives the native hit-test (drag, Snap Layouts).

// Bound: the inline CaptionButton component binds `bar.height`, an outer id.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import "kit" as Kit

Item {
    id: bar
    height: Tokens.titleBarHeight

    required property var window
    property bool railAutoCollapsed: false
    readonly property bool inactiveDimmed:
        Boolean(bar.window) && !bar.window.active && !Theme.contrastThemeActive
    readonly property color inkColor: bar.inactiveDimmed ? Theme.muted : Theme.onSurface

    // Rects are window-local logical px; C++ scales by DPR. The hamburger,
    // minimize and close rects are CLIENT CARVE-OUTS: without them the whole
    // strip native-resolves to HTCAPTION and a press starts a system drag, so
    // those buttons never receive a click.
    function publishRects() {
        ChromeBridge.setCaptionRect(Qt.rect(bar.x, bar.y, bar.width, bar.height));
        const p = maximizeButton.mapToItem(null, 0, 0);
        ChromeBridge.setMaximizeButtonRect(
            Qt.rect(p.x, p.y, maximizeButton.width, maximizeButton.height));
        const m = minimizeButton.mapToItem(null, 0, 0);
        ChromeBridge.setMinimizeButtonRect(
            Qt.rect(m.x, m.y, minimizeButton.width, minimizeButton.height));
        const c = closeButton.mapToItem(null, 0, 0);
        ChromeBridge.setCloseButtonRect(Qt.rect(c.x, c.y, closeButton.width, closeButton.height));
        if (hamburger.visible) {
            const g = hamburger.mapToItem(null, 0, 0);
            ChromeBridge.setLeftClientRect(Qt.rect(g.x, g.y, hamburger.width, hamburger.height));
        } else {
            ChromeBridge.setLeftClientRect(Qt.rect(0, 0, 0, 0));
        }
        // An EMPTY rect while the pill is hidden, which is most of the app's
        // life: no update means no carve-out at all.
        if (updatePill.visible) {
            const u = updatePill.mapToItem(null, 0, 0);
            ChromeBridge.setUpdatePillRect(
                Qt.rect(u.x, u.y, updatePill.width, updatePill.height));
        } else {
            ChromeBridge.setUpdatePillRect(Qt.rect(0, 0, 0, 0));
        }
    }

    onWidthChanged: publishRects()
    onHeightChanged: publishRects()
    Component.onCompleted: publishRects()

    // The hamburger and caption buttons sit above this in z and consume their
    // own presses, so clicking one doesn't start a window move.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onPressed: bar.window.startSystemMove()
        onDoubleClicked: bar.toggleMaximize()
    }

    function toggleMaximize() {
        if (bar.window.visibility === Window.Maximized)
            bar.window.showNormal();
        else
            bar.window.showMaximized();
    }

    Row {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        z: 1

        AbstractButton {
            id: hamburger
            visible: !App.handheldMode
            width: visible ? Tokens.railCompact : 0
            height: bar.height
            readonly property bool effectiveCollapsed: bar.railAutoCollapsed || App.railCollapsed
            enabled: visible && !bar.railAutoCollapsed
            hoverEnabled: true
            opacity: hamburger.enabled ? 1.0 : Tokens.disabledOpacity
            onVisibleChanged: bar.publishRects()

            Accessible.role: Accessible.Button
            Accessible.name: hamburger.effectiveCollapsed ? qsTr("Expand navigation")
                                                          : qsTr("Collapse navigation")

            onClicked: App.setRailCollapsed(!App.railCollapsed)

            background: Rectangle {
                color: hamburger.hovered && hamburger.enabled ? Theme.primaryHover : "transparent"
            }
            contentItem: Item {
                Item {
                    anchors.centerIn: parent
                    width: 11
                    height: 10
                    Rectangle {
                        y: 0
                        width: 11
                        height: 1.6
                        radius: height / 2
                        color: bar.inkColor
                    }
                    Rectangle {
                        y: 4.2
                        width: 11
                        height: 1.6
                        radius: height / 2
                        color: bar.inkColor
                    }
                    Rectangle {
                        y: 8.4
                        width: 11
                        height: 1.6
                        radius: height / 2
                        color: bar.inkColor
                    }
                }
            }

            // Declared, never attached — see DishToolTip in QML_UI_KIT.md.
            Kit.DishToolTip {
                id: hamburgerTip
                visible: hamburger.hovered
                delay: 800
                text: hamburger.effectiveCollapsed ? qsTr("Expand navigation")
                                                   : qsTr("Collapse navigation")
                y: hamburger.height + Tokens.s2
            }
        }

        Item { width: 0; height: 1 }

        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: Tokens.s4

            Kit.AppMark {
                width: Tokens.glyphSm
                height: Tokens.glyphSm
                opacity: bar.inactiveDimmed ? 0.65 : 1.0
                anchors.verticalCenter: parent.verticalCenter
            }
            Label {
                text: qsTr("Dish")
                color: bar.inkColor
                font.pixelSize: Tokens.textSummary
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    Row {
        id: captionButtons
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        z: 1

        component CaptionButton: AbstractButton {
            id: cb
            width: Tokens.captionButtonWidth
            height: bar.height
            property color hoverColor: Theme.primaryHover
            // Hover this button cannot feel for itself. Only maximize needs it
            // (it is non-client, see below), but the fill has to be ONE
            // expression or the three buttons would light differently.
            property bool nativeHovered: false
            readonly property color glyphColor: bar.inkColor
            background: Rectangle {
                color: (cb.hovered || cb.nativeHovered) ? cb.hoverColor : "transparent"
            }
        }

        // FIRST in the row, left of minimize: the pill is app state, not a
        // window command, so it must not sit inside the min/max/close cluster.
        // It collapses to zero width whenever there is no update, and every
        // geometry move re-publishes the carve-out (the Row shifts the caption
        // buttons along with it).
        UpdatePill {
            id: updatePill
            width: Tokens.captionButtonWidth * 0.75
            height: bar.height
            onVisibleChanged: bar.publishRects()
            onXChanged: bar.publishRects()
            onWidthChanged: bar.publishRects()
        }

        CaptionButton {
            id: minimizeButton
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Minimize")
            contentItem: Item {
                Rectangle {
                    anchors.centerIn: parent
                    width: 10
                    height: 1
                    color: minimizeButton.glyphColor
                }
            }
            Kit.DishToolTip {
                visible: minimizeButton.hovered
                delay: 500
                text: qsTr("Minimize")
                y: minimizeButton.height + Tokens.s2
            }
            onClicked: bar.window.showMinimized()
        }

        CaptionButton {
            id: maximizeButton
            onXChanged: bar.publishRects()
            onWidthChanged: bar.publishRects()

            // NON-CLIENT: the chrome filter answers HTMAXBUTTON over it so Win11
            // opens the Snap Layouts flyout, and Quick is never told about a
            // non-client pointer. Its own `hovered` is therefore always false —
            // without the native tracker this button would never light.
            nativeHovered: ChromeBridge.maximizeHovered

            readonly property bool zoomed: bar.window.visibility === Window.Maximized

            Accessible.role: Accessible.Button
            Accessible.name: maximizeButton.zoomed ? qsTr("Restore") : qsTr("Maximize")

            contentItem: Item {
                Rectangle {
                    visible: !maximizeButton.zoomed
                    anchors.centerIn: parent
                    width: 10
                    height: 10
                    color: "transparent"
                    border.width: 1
                    border.color: maximizeButton.glyphColor
                }
                Item {
                    visible: maximizeButton.zoomed
                    anchors.centerIn: parent
                    width: 10
                    height: 10
                    // Front pane, then the two exposed edges of the one behind.
                    Rectangle {
                        x: 0
                        y: 2
                        width: 8
                        height: 8
                        color: "transparent"
                        border.width: 1
                        border.color: maximizeButton.glyphColor
                    }
                    Rectangle {
                        x: 2
                        y: 0
                        width: 8
                        height: 1
                        color: maximizeButton.glyphColor
                    }
                    Rectangle {
                        x: 9
                        y: 0
                        width: 1
                        height: 8
                        color: maximizeButton.glyphColor
                    }
                }
            }
            Kit.DishToolTip {
                visible: maximizeButton.hovered || maximizeButton.nativeHovered
                delay: 500
                text: maximizeButton.zoomed ? qsTr("Restore") : qsTr("Maximize")
                y: maximizeButton.height + Tokens.s2
            }
            // The real press runs in C++: FramelessWindowChrome takes the
            // WM_NCLBUTTONDOWN/UP pair and posts SC_MAXIMIZE / SC_RESTORE
            // itself, because DefWindowProc only tracks caption buttons on a
            // window that HAS a caption. Nothing reaches this handler today; it
            // is the client-path fallback and what keyboard activation uses.
            onClicked: bar.toggleMaximize()
        }

        CaptionButton {
            id: closeButton
            hoverColor: Theme.error
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Close")
            contentItem: Item {
                id: closeGlyph
                // On-accent ink over the red hover fill; themed otherwise.
                readonly property color strokeColor: closeButton.hovered
                                                     ? Theme.onPrimary
                                                     : closeButton.glyphColor
                Rectangle {
                    anchors.centerIn: parent
                    width: 13
                    height: 1
                    rotation: 45
                    antialiasing: true
                    color: closeGlyph.strokeColor
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: 13
                    height: 1
                    rotation: -45
                    antialiasing: true
                    color: closeGlyph.strokeColor
                }
            }
            Kit.DishToolTip {
                visible: closeButton.hovered
                delay: 500
                text: qsTr("Close")
                y: closeButton.height + Tokens.s2
            }
            onClicked: bar.window.close()
        }
    }
}
