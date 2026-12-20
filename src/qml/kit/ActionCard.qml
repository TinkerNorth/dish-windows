// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The dashed invitation control ("+ Add a controller"), plus `placeholder`: the
// same dashed shape with no action in it, which is information rather than a
// dead control and so never dims.

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import Dish.Kit.Face as Face

AbstractButton {
    id: card

    property string title: ""
    property string subtitle: ""
    property bool showPlus: false
    property bool placeholder: false

    readonly property color borderColor: card.placeholder ? Theme.outline
                                       : card.enabled ? Theme.primary : Theme.disabledFg

    function colorHex(c) {
        function b(v) {
            const n = Math.max(0, Math.min(255, Math.round(v * 255)));
            return (n < 16 ? "0" : "") + n.toString(16);
        }
        return b(c.a) + b(c.r) + b(c.g) + b(c.b);
    }

    focusPolicy: card.placeholder ? Qt.NoFocus : Qt.StrongFocus
    hoverEnabled: !card.placeholder

    topPadding: Tokens.s5
    bottomPadding: Tokens.s5
    leftPadding: Tokens.s6
    rightPadding: Tokens.s6

    opacity: (card.placeholder || card.enabled) ? 1.0 : Tokens.disabledOpacity

    Accessible.role: card.placeholder ? Accessible.StaticText : Accessible.Button
    Accessible.name: card.title
    Accessible.description: card.subtitle

    HoverHandler {
        enabled: !card.placeholder
        cursorShape: Qt.ArrowCursor
    }

    background: Item {
        Face.FocusFace {
            anchors.fill: parent
            active: card.visualFocus && !card.placeholder
            cornerRadius: Tokens.radiusCard
            contrastThemeActive: Theme.contrastThemeActive
            ringColor: Theme.focusRing
            innerColor: Theme.surface
        }

        Rectangle {
            anchors.fill: parent
            radius: Tokens.radiusCard
            color: card.placeholder ? "transparent"
                 : card.down ? Theme.accentWash24
                 : card.hovered ? Theme.primaryPress
                 : Theme.primaryFill
            border.width: card.visualFocus ? 1 : 0
            border.color: card.borderColor

            Behavior on color {
                enabled: !Tokens.reducedMotion
                ColorAnimation { duration: Tokens.durFast }
            }
        }

        Image {
            id: dashedBorder
            anchors.fill: parent
            visible: !card.visualFocus
            asynchronous: true
            smooth: false
            readonly property real dpr: Math.max(1.0, Screen.devicePixelRatio)
            readonly property int physW: Math.round(dashedBorder.width * dashedBorder.dpr)
            readonly property int physH: Math.round(dashedBorder.height * dashedBorder.dpr)
            sourceSize.width: Math.max(2, dashedBorder.physW)
            sourceSize.height: Math.max(2, dashedBorder.physH)
            source: dashedBorder.visible && dashedBorder.physW >= 2 && dashedBorder.physH >= 2
                    ? "image://ui/dashed-rect/" + Tokens.radiusCard + "/"
                      + Math.round(dashedBorder.dpr * 100) + "/" + card.colorHex(card.borderColor)
                    : ""
        }
    }

    contentItem: Row {
        spacing: Tokens.s5

        Text {
            visible: card.showPlus
            text: "+"
            color: card.placeholder ? Theme.mutedStrong
                 : card.enabled ? Theme.primary : Theme.disabledFg
            font.pixelSize: Tokens.textHeading
            anchors.verticalCenter: parent.verticalCenter
        }
        Column {
            spacing: Tokens.s1
            anchors.verticalCenter: parent.verticalCenter

            Text {
                text: card.title
                color: card.placeholder ? Theme.mutedStrong
                     : card.enabled ? Theme.primary : Theme.disabledFg
                font.pixelSize: Tokens.textBase
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                width: Math.min(implicitWidth,
                                card.availableWidth
                                - (card.showPlus ? Tokens.textHeading + Tokens.s5 : 0))
            }
            Text {
                visible: card.subtitle.length > 0
                text: card.subtitle
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                elide: Text.ElideRight
                width: Math.min(implicitWidth,
                                card.availableWidth
                                - (card.showPlus ? Tokens.textHeading + Tokens.s5 : 0))
            }
        }
    }
}
