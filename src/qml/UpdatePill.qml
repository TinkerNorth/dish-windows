// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The updater's one piece of chrome: a caption-strip control that exists only
// while there is something to say. Disabled, idle, up-to-date, checking and
// failed render NOTHING — a check is silent by requirement and a failure is a
// Settings matter — so a build that never sees an update is visually identical
// to one with no updater at all.
//
// It is a CLIENT CARVE-OUT: WindowTitleBar publishes its rect (empty while
// hidden) to ChromeBridge, or the native resolver would answer HTCAPTION over
// it and a press would start a window drag instead of opening the popover.

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import "kit" as Kit

AbstractButton {
    id: pill

    // The four phases with something to show. Everything else collapses the
    // item, which also collapses the Row cell it sits in.
    visible: App.updates.updatePhase === "available" || App.updates.updatePhase === "downloading"
             || App.updates.updatePhase === "verifying" || App.updates.updatePhase === "ready"

    readonly property bool busy: App.updates.updatePhase === "downloading"
                                 || App.updates.updatePhase === "verifying"
    readonly property bool ready: App.updates.updatePhase === "ready"

    readonly property color glyphColor: App.updates.updateRequired && !pill.busy ? Theme.warning
                                      : pill.ready ? Theme.onSurface
                                      : pill.busy ? Theme.primary
                                      : Theme.muted

    readonly property string stateText: pill.ready
        ? qsTr("Dish %1 is ready to install.").arg(App.updates.updateVersion)
        : pill.busy ? qsTr("%1 of %2").arg(App.updates.updateReceivedText).arg(App.updates.updateTotalText)
        : qsTr("Update available: Dish %1").arg(App.updates.updateVersion)

    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    Accessible.role: Accessible.Button
    Accessible.name: pill.stateText

    onClicked: popover.opened ? popover.close() : popover.open()

    background: Rectangle {
        color: pill.hovered ? Theme.primaryHover : "transparent"
    }

    contentItem: Item {
        id: glyphCell

        // The arrow-into-tray mark: a shaft with a head, over an open tray.
        Item {
            anchors.centerIn: parent
            width: 12
            height: 12

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 0
                width: 1.5
                height: 7.5
                radius: width / 2
                color: pill.glyphColor
            }
            Rectangle {
                x: 2.3
                y: 4.5
                width: 4.8
                height: 1.5
                radius: height / 2
                rotation: 45
                antialiasing: true
                color: pill.glyphColor
            }
            Rectangle {
                x: 4.9
                y: 4.5
                width: 4.8
                height: 1.5
                radius: height / 2
                rotation: -45
                antialiasing: true
                color: pill.glyphColor
            }
            Rectangle {
                x: 0.5
                y: 10
                width: 11
                height: 1.5
                radius: height / 2
                color: pill.glyphColor
            }
            Rectangle {
                x: 0.5
                y: 7.5
                width: 1.5
                height: 4
                radius: width / 2
                color: pill.glyphColor
            }
            Rectangle {
                x: 10
                y: 7.5
                width: 1.5
                height: 4
                radius: width / 2
                color: pill.glyphColor
            }
        }

        // The one arrival moment: a single rise plus one scale pulse when the
        // staged build becomes ready, then static forever. Never loops.
        SequentialAnimation {
            id: arriveAnimation
            running: false
            NumberAnimation {
                target: glyphCell
                property: "y"
                from: Tokens.s2
                to: 0
                duration: Tokens.durFast
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                target: glyphCell
                property: "scale"
                from: 1.0
                to: 1.12
                duration: Tokens.durFast
                easing.type: Easing.OutQuad
            }
            NumberAnimation {
                target: glyphCell
                property: "scale"
                from: 1.12
                to: 1.0
                duration: Tokens.durNormal
                easing.type: Easing.OutBack
            }
        }
    }

    onReadyChanged: {
        if (pill.ready && !Tokens.reducedMotion)
            arriveAnimation.restart();
    }

    // Determinate while downloading, an indeterminate sweep while the finished
    // file is re-hashed: verifying has no progress to report and a bar frozen
    // at 100 percent would be a lie.
    Rectangle {
        id: underline
        visible: pill.busy
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 2
        color: Theme.surfaceDim
        clip: true

        Rectangle {
            visible: App.updates.updateProgress >= 0
            height: parent.height
            color: Theme.primary
            width: underline.width * Math.max(0, Math.min(1, App.updates.updateProgress))

            Behavior on width {
                enabled: !Tokens.reducedMotion
                NumberAnimation { duration: Tokens.durNormal; easing.type: Easing.OutQuad }
            }
        }

        // A separate item, not the same bar re-purposed: a determinate fill
        // whose x was left mid-sweep would render as a floating chunk.
        Rectangle {
            id: underlineSweep
            visible: App.updates.updateProgress < 0
            height: parent.height
            width: underline.width / 3
            color: Theme.primary

            SequentialAnimation on x {
                running: underlineSweep.visible && pill.visible && Tokens.windowVisible
                         && !Tokens.reducedMotion
                loops: Animation.Infinite
                NumberAnimation {
                    from: -underlineSweep.width
                    to: underline.width
                    duration: Tokens.durBusy
                    easing.type: Easing.InOutQuad
                }
            }
        }
    }

    // 7px, smaller than the 10px StatusDot default: this is a badge on a glyph,
    // not a status row's dot. Warning tone when the running build is no longer
    // supported.
    Kit.StatusDot {
        visible: pill.ready
        token: App.updates.updateRequired ? "warning" : "primary"
        width: 7
        height: 7
        x: pill.width / 2 + Tokens.s3
        y: pill.height / 2 - Tokens.s5
    }

    // Declared, never attached — see DishToolTip in QML_UI_KIT.md.
    Kit.DishToolTip {
        id: pillTip
        visible: pill.hovered && !popover.opened
        delay: 500
        text: pill.stateText
        y: pill.height + Tokens.s2
    }

    UpdatePopover {
        id: popover
        y: pill.height + Tokens.s1
        x: pill.width - width
    }
}
