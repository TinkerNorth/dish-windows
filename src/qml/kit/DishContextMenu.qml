// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DishContextMenu — Fluent 2 card context menu (D-49). Pure kit component:
// renders ordered 3-group items with hairline group dividers, shadow.overlay
// elevation (disabled in Contrast Themes), destructive Theme.error styling,
// arrow cursor, and Contrast Theme Highlight/HighlightText selection.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import Dish.Chrome

Menu {
    id: menu

    // Array of { id: string, label: string, group: int, destructive: bool }
    property var items: []

    signal actionTriggered(string actionId)

    padding: Tokens.s1
    topPadding: Tokens.s1
    bottomPadding: Tokens.s1
    leftPadding: Tokens.s1
    rightPadding: Tokens.s1
    margins: Tokens.s4

    readonly property real maxMenuWidth: Overlay.overlay && Overlay.overlay.width > 0
        ? Math.max(Tokens.menuMinWidth, Overlay.overlay.width - Tokens.s8)
        : Tokens.sheetMaxWidth

    TextMetrics {
        id: widestLabelMetrics
        font.family: Tokens.sansFamily
        font.pixelSize: Tokens.textBody
        text: {
            let longest = "";
            const list = menu.items || [];
            for (let i = 0; i < list.length; ++i) {
                const candidate = String(list[i].label || "");
                if (candidate.length > longest.length)
                    longest = candidate;
            }
            return longest;
        }
    }

    background: Rectangle {
        implicitWidth: Math.min(
            Math.max(Tokens.menuMinWidth,
                     Math.ceil(widestLabelMetrics.advanceWidth) + Tokens.s12
                     + menu.leftPadding + menu.rightPadding),
            menu.maxMenuWidth)
        color: Theme.surface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outlineStrong
        radius: Tokens.radiusButton

        layer.enabled: !Theme.contrastThemeActive
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.contrastThemeActive ? 0.0 : Math.min(1.0, Theme.shadowOverlayBlur / 64.0)
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }
    }

    Repeater {
        model: menu.items

        delegate: MenuItem {
            id: menuItem
            required property int index
            required property var modelData

            readonly property string actionId: String(menuItem.modelData.id || "")
            readonly property string actionLabel: String(menuItem.modelData.label || "")
            readonly property int itemGroup: Number(menuItem.modelData.group || 0)
            readonly property bool isDestructive: Boolean(menuItem.modelData.destructive)
            readonly property bool separatorBefore: menuItem.index > 0
                && menu.items
                && menu.items.length > menuItem.index
                && menuItem.itemGroup !== Number(menu.items[menuItem.index - 1].group || 0)
            readonly property int sepOffset: menuItem.separatorBefore ? (Tokens.s2 + 1) : 0

            text: menuItem.actionLabel
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2 + menuItem.sepOffset
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch, labelText.implicitHeight + Tokens.s4)
                            + menuItem.sepOffset

            Accessible.role: Accessible.MenuItem
            Accessible.name: menuItem.actionLabel

            HoverHandler { cursorShape: Qt.ArrowCursor }

            background: Item {
                Rectangle {
                    visible: menuItem.separatorBefore
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: Tokens.s2
                    anchors.rightMargin: Tokens.s2
                    y: Tokens.s1
                    height: 1
                    color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outline
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.topMargin: menuItem.sepOffset
                    anchors.bottom: parent.bottom
                    radius: Tokens.radiusChip
                    color: !menuItem.highlighted
                           ? "transparent"
                           : Theme.contrastThemeActive
                             ? Theme.primaryFill
                             : menuItem.isDestructive
                               ? Theme.errorFill
                               : Theme.hoverWash
                }
            }

            contentItem: Text {
                id: labelText
                text: menuItem.actionLabel
                font.pixelSize: Tokens.textBody
                color: Theme.contrastThemeActive
                       ? (menuItem.highlighted ? Theme.onPrimaryFill : Theme.onSurface)
                       : menuItem.isDestructive
                         ? Theme.error
                         : Theme.onSurface
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            onTriggered: menu.actionTriggered(menuItem.actionId)
        }
    }
}
