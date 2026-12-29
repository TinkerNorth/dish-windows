// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The drop-down trigger. It emits `picked` and never holds its own truth — the
// caller streams the selection back through `value`. A real AbstractButton, not
// a Rectangle with a MouseArea, so it is keyboard-reachable and Narrator calls
// it a combo box.

// Bound: the Repeater delegate references the outer `control` id alongside its
// `required` model props — static resolution needs bound component behavior.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import Dish.Kit.Face as Face

AbstractButton {
    id: control

    property var options: []
    property string value: ""
    property bool darkCinema: false
    // Hosts that own window-level Esc need to stand down while the menu has
    // the keyboard.
    readonly property alias menuOpen: menu.visible

    signal picked(string option)

    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    topPadding: Tokens.s3
    bottomPadding: Tokens.s3
    leftPadding: Tokens.s6
    rightPadding: Tokens.s6

    implicitHeight: Math.max(Tokens.minTouch,
                             control.implicitContentHeight
                             + control.topPadding + control.bottomPadding)

    opacity: control.enabled ? 1.0 : Tokens.disabledOpacity

    Accessible.role: Accessible.ComboBox
    Accessible.name: control.value

    onClicked: menu.open()
    Keys.onDownPressed: menu.open()

    HoverHandler { cursorShape: Qt.ArrowCursor }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Tokens.radiusButton
            // A filled recess, so the interaction wash tints into it rather
            // than laying over a transparent ground.
            color: control.darkCinema
                 ? (control.down ? Theme.playPillActiveFill
                    : control.hovered ? Theme.playPillHover
                    : Theme.playPillKeySurface)
                 : (control.down ? Qt.tint(Theme.surfaceDim, Theme.primaryPress)
                    : control.hovered ? Qt.tint(Theme.surfaceDim, Theme.primaryHover)
                    : Theme.surfaceDim)
            border.width: 1
            border.color: control.darkCinema
                        ? Theme.playPillBorder
                        : (control.enabled ? Theme.outline : Theme.disabledFg)

            Behavior on color {
                enabled: !Tokens.reducedMotion
                ColorAnimation { duration: Tokens.durFast }
            }
        }

        Face.FocusFace {
            anchors.fill: parent
            active: control.visualFocus
            cornerRadius: Tokens.radiusButton
            contrastThemeActive: Theme.contrastThemeActive
            ringColor: control.darkCinema ? Theme.playPillText : Theme.focusRing
            innerColor: control.darkCinema ? Theme.playPillSurface : Theme.surface
        }
    }

    contentItem: Row {
        spacing: Tokens.s5

        Text {
            text: control.value
            font.pixelSize: Tokens.textSummary
            color: control.darkCinema
                 ? (control.enabled ? Theme.playPillText : Theme.playPillDisabled)
                 : (control.enabled ? Theme.onSurface : Theme.disabledFg)
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: "▾"
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textCaption
            color: control.darkCinema
                 ? (control.enabled ? Theme.playPillMuted : Theme.playPillDisabled)
                 : (control.enabled ? Theme.muted : Theme.disabledFg)
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    TextMetrics {
        id: longestOptionMetrics
        font.family: Tokens.sansFamily
        font.pixelSize: Tokens.textSummary
        text: {
            let best = control.value || "";
            const opts = control.options || [];
            for (let i = 0; i < opts.length; ++i) {
                const s = String(opts[i] || "");
                if (s.length > best.length)
                    best = s;
            }
            return best;
        }
    }

    Menu {
        id: menu
        y: control.height + Tokens.s1
        margins: Tokens.s4

        readonly property real maxMenuWidth: Overlay.overlay && Overlay.overlay.width > 0
            ? Math.max(180, Overlay.overlay.width - Tokens.s8)
            : Tokens.sheetMaxWidth

        background: Rectangle {
            implicitWidth: Math.min(
                Math.max(control.width,
                         Math.round(140 * Tokens.textScale),
                         Math.ceil(longestOptionMetrics.advanceWidth) + Tokens.s12
                         + menu.leftPadding + menu.rightPadding),
                menu.maxMenuWidth)
            color: control.darkCinema ? Theme.playPillSurface : Theme.surface
            border.width: 1
            border.color: control.darkCinema ? Theme.playPillBorder : Theme.outline
            radius: Tokens.radiusButton
        }

        Repeater {
            model: control.options
            delegate: MenuItem {
                id: item
                required property string modelData
                text: item.modelData

                Accessible.role: Accessible.MenuItem
                Accessible.name: item.modelData

                contentItem: Text {
                    text: item.modelData
                    font.pixelSize: Tokens.textSummary
                    color: control.darkCinema
                         ? (item.modelData === control.value ? Theme.playPillPrimary : Theme.playPillText)
                         : (item.modelData === control.value ? Theme.primary : Theme.onSurface)
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: item.highlighted
                         ? (control.darkCinema ? Theme.playPillHover : Theme.primaryHover)
                         : "transparent"
                    radius: Tokens.radiusChip
                }
                onTriggered: control.picked(item.modelData)
            }
        }
    }
}
