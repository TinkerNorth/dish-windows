// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppTile — Dish 1.0 play-card app tile (D-91, app-tile.md). Pure kit element:
// fixed two-line caption slot at every text-size step, 24 px app glyph, top-corner
// running dot (never on Desktop), selected primary-fill with 16x3 foot bar, and
// Contrast Theme Highlight/HighlightText styling.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import Dish.Kit.Face as Face

AbstractButton {
    id: tile

    property string glyph: "app-generic"
    property string title: ""
    property string artUrl: ""
    property string artAspect: ""
    property int fallbackIndex: -1
    property string monogram: ""
    property bool running: false
    property bool closing: false
    property bool selected: false
    property bool isAllApps: false
    property string accessibleTitle: ""
    property string accessibleStatus: ""

    readonly property bool showingArt: tile.artUrl.length > 0
        && tileArtImage.status === Image.Ready
        && !Theme.contrastThemeActive
    readonly property bool portraitInWideTile: tile.showingArt
        && (tile.artAspect === "2:3" || tile.artAspect === "portrait"
            || (tile.artAspect.length === 0 && tileArtImage.implicitHeight > tileArtImage.implicitWidth))
        && tile.width > tile.height * 1.15
    readonly property bool showingFallbackGradient: !tile.showingArt
        && !tile.selected
        && !tile.isAllApps
        && !Theme.contrastThemeActive
        && tile.fallbackIndex >= 0

    implicitHeight: Tokens.playAppRowHeight
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    Accessible.role: Accessible.Button
    Accessible.checked: tile.selected
    Accessible.name: tile.accessibleTitle.length > 0 ? tile.accessibleTitle : tile.title
    Accessible.description: tile.closing ? qsTr("Closing…")
                          : tile.running ? qsTr("Running")
                          : tile.accessibleStatus

    readonly property color baseFill: !tile.enabled
        ? Theme.disabledFill
        : tile.selected ? Theme.primaryFill : Theme.surfaceDim

    readonly property color resolvedFill: !tile.enabled
        ? Theme.disabledFill
        : tile.down ? Qt.tint(tile.baseFill, Theme.pressWash)
        : tile.hovered ? Qt.tint(tile.baseFill, Theme.hoverWash)
        : tile.baseFill

    readonly property color inkColor: !tile.enabled
        ? Theme.disabledFg
        : tile.selected ? Theme.onPrimaryFill : Theme.onSurface

    readonly property color glyphTint: !tile.enabled
        ? Theme.disabledFg
        : tile.selected ? Theme.onPrimaryFill : Theme.glyph

    readonly property color barColor: !tile.enabled
        ? Theme.disabledFg
        : Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.primary

    readonly property color runningDotColor: !tile.enabled
        ? Theme.disabledFg
        : (tile.selected && Theme.contrastThemeActive) ? Theme.onPrimaryFill : Theme.success

    HoverHandler { cursorShape: Qt.ArrowCursor }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Tokens.radiusTile
            color: tile.resolvedFill
            border.width: Theme.contrastThemeActive ? 1 : 0
            border.color: tile.selected
                          ? Theme.onPrimaryFill
                          : (tile.enabled ? Theme.outlineStrong : Theme.disabledFg)
            clip: true

            Behavior on color {
                enabled: !Tokens.reducedMotion
                ColorAnimation { duration: Tokens.durFast }
            }

            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusTile
                visible: tile.showingFallbackGradient
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Theme.fallbackStart(tile.fallbackIndex) }
                    GradientStop { position: 1.0; color: Theme.fallbackEnd(tile.fallbackIndex) }
                }
                Accessible.ignored: true
            }

            Image {
                id: tileArtImage
                anchors.fill: parent
                source: tile.artUrl
                asynchronous: true
                cache: true
                fillMode: Image.PreserveAspectCrop
                sourceSize.width: Math.max(1, Math.ceil(tile.width * Math.max(1.0, Screen.devicePixelRatio)))
                sourceSize.height: Math.max(1, Math.ceil(tile.height * Math.max(1.0, Screen.devicePixelRatio)))
                opacity: tile.portraitInWideTile ? 0.35 : 1.0
                visible: tile.showingArt
                Accessible.ignored: true
            }

            Image {
                anchors.fill: parent
                anchors.margins: Tokens.s1
                source: tile.portraitInWideTile ? tile.artUrl : ""
                asynchronous: true
                cache: true
                fillMode: Image.PreserveAspectFit
                visible: tile.portraitInWideTile
                Accessible.ignored: true
            }

            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusTile
                color: Tokens.artScrim
                visible: tile.showingArt
                Accessible.ignored: true
            }

            // Running / closing indicator dot in top-right corner (never on Desktop).
            Rectangle {
                z: 2
                visible: tile.running || tile.closing
                width: Tokens.dotSize
                height: Tokens.dotSize
                radius: Tokens.dotSize / 2
                color: tile.runningDotColor
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.topMargin: Tokens.s3
                anchors.rightMargin: Tokens.s3
                Accessible.ignored: true
            }

            // Selected foot bar: 16 x 3 centered, 3 px inside bottom edge (D-91 / app-tile.md).
            Rectangle {
                z: 2
                visible: tile.selected
                width: Tokens.s8
                height: 3
                radius: Tokens.radiusBar
                color: tile.barColor
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 3
                Accessible.ignored: true
            }
        }

        Face.FocusFace {
            anchors.fill: parent
            active: tile.visualFocus
            cornerRadius: Tokens.radiusTile
            contrastThemeActive: Theme.contrastThemeActive
            ringColor: Theme.focusRing
            innerColor: Theme.surface
        }
    }

    contentItem: Item {
        BrandGlyph {
            id: tileGlyph
            visible: !tile.showingArt && (!tile.showingFallbackGradient || tile.monogram.length === 0)
            glyph: tile.glyph
            useCustomTint: !tile.enabled || tile.selected || Theme.contrastThemeActive
            tintColor: tile.glyphTint
            width: Tokens.glyphLg
            height: Tokens.glyphLg
            anchors.top: parent.top
            anchors.topMargin: Tokens.s4
            anchors.horizontalCenter: parent.horizontalCenter
        }

        Text {
            visible: !tile.showingArt && tile.showingFallbackGradient && tile.monogram.length > 0
            text: tile.monogram
            color: Tokens.artOnScrim
            font.pixelSize: Tokens.textHeading
            font.weight: Font.Bold
            anchors.top: parent.top
            anchors.topMargin: Tokens.s4
            anchors.horizontalCenter: parent.horizontalCenter
            Accessible.ignored: true
        }

        Text {
            id: tileLabel
            text: tile.title
            color: (tile.showingArt || tile.showingFallbackGradient) ? Tokens.artOnScrim : tile.inkColor
            font.pixelSize: Tokens.textDetail
            font.weight: (tile.selected || tile.showingArt || tile.showingFallbackGradient) ? Font.DemiBold : Font.Normal
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: tile.showingArt ? Text.AlignBottom : Text.AlignTop
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            anchors.top: tile.showingArt ? parent.top : tileGlyph.bottom
            anchors.topMargin: tile.showingArt ? Tokens.s3 : Tokens.s2
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Tokens.playTileSidePadding
            anchors.rightMargin: Tokens.playTileSidePadding
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Tokens.s4
        }
    }
}
