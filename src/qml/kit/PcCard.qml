// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PcCard — Dish 1.0 fixed-height desktop PC card (340 x 174 at 1.0x, scaled via
// Tokens.cardWidth / Tokens.pcCardHeight). Unified for Satellite and Moonlight PCs.
// Pure kit component: consumes immutable props and emits explicit intents only.

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: card

    property string label: ""
    property string kindBadge: qsTr("Satellite")
    property string metaText: ""             // e.g. "~2.1 ms" or IP address
    property string statusToken: "ready"     // streaming | live | ready | connecting | warning | error | muted
    property string statusLabel: ""
    property string noteText: ""             // mouse control off / not supported / close reason / UIPI warning
    property bool noteIsWarning: false
    property int ownSlots: 0
    property int otherSlots: 0
    property int maxControllers: 16
    property bool showSlotMeter: true
    property string primaryActionLabel: ""
    property bool primaryEmphasized: false
    property string secondaryActionLabel: ""
    property var contextMenuItems: []
    property var contextMenuItemsProvider: null

    signal openRequested()
    signal primaryActionRequested()
    signal secondaryActionRequested()
    signal contextActionTriggered(string actionId)

    function openContextMenuAt(xPos, yPos) {
        return contextMenu.popup(xPos, yPos);
    }

    implicitWidth: Tokens.cardWidth
    implicitHeight: Math.max(Tokens.pcCardHeight,
                             card.implicitContentHeight + card.topPadding + card.bottomPadding)

    cornerRadius: Tokens.radiusCard
    fillColor: cardMouse.pressed ? Qt.tint(Theme.surface, Theme.pressWash)
             : cardHover.hovered ? Qt.tint(Theme.surface, Theme.hoverWash)
             : Theme.surface
    borderColor: cardHover.hovered ? Theme.outlineStrong : Theme.outline
    band: false
    contrastThemeActive: Theme.contrastThemeActive
    showFocusRing: card.visualFocus
    focusRingColor: Theme.focusRing
    focusInnerColor: Theme.surface

    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    topPadding: Tokens.cardInset
    bottomPadding: Tokens.cardInset
    leftPadding: Tokens.cardInset
    rightPadding: Tokens.cardInset

    Accessible.role: Accessible.ListItem
    Accessible.name: card.label
    Accessible.description: card.statusLabel

    Keys.onReturnPressed: card.openRequested()
    Keys.onEnterPressed: card.openRequested()
    Keys.onSpacePressed: card.openRequested()
    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_Menu
                || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
            if (card.openContextMenuAt(Tokens.s6, card.height - Tokens.s6))
                event.accepted = true;
        }
    }

    HoverHandler {
        id: cardHover
        cursorShape: Qt.ArrowCursor
    }

    MouseArea {
        id: cardMouse
        anchors.fill: parent
        z: 0
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: function (mouse) {
            if (mouse.button === Qt.RightButton) {
                card.openContextMenuAt(mouse.x, mouse.y);
                return;
            }
            if (footerBar.visible) {
                const pt = footerBar.mapFromItem(cardMouse, mouse.x, mouse.y);
                if (pt.x >= 0 && pt.x <= footerBar.width && pt.y >= 0 && pt.y <= footerBar.height)
                    return;
            }
            card.openRequested();
        }
    }

    DishContextMenu {
        id: contextMenu
        items: card.contextMenuItems
        itemsProvider: card.contextMenuItemsProvider
        onActionTriggered: function (actionId) { card.contextActionTriggered(actionId); }
    }

    contentItem: ColumnLayout {
        z: 1
        spacing: Tokens.s3

        // Header: PC name + kind/latency badge
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            BrandGlyph {
                glyph: card.statusToken === "streaming" || card.statusToken === "live"
                       ? "satellite-connected"
                       : "satellite"
                Layout.preferredWidth: Tokens.glyphMd
                Layout.preferredHeight: Tokens.glyphMd
            }

            Text {
                text: card.label
                font.pixelSize: Tokens.textHeading
                font.weight: Font.DemiBold
                color: Theme.onSurface
                elide: Text.ElideRight
                Layout.fillWidth: true
            }

            Text {
                text: card.metaText.length > 0
                      ? qsTr("%1 · %2").arg(card.kindBadge).arg(card.metaText)
                      : card.kindBadge
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                color: Theme.mutedStrong
                elide: Text.ElideRight
                Layout.maximumWidth: Math.max(Tokens.s24 * 2, Math.floor(card.availableWidth * 0.5))
            }

            Text {
                text: "›"
                font.pixelSize: Tokens.textHeading
                color: Theme.muted
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true
            }
        }

        // Status line
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            StatusMark {
                stateToken: card.statusToken
            }

            Text {
                text: card.statusLabel
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: Theme.contrastThemeActive ? Theme.onSurface
                     : card.statusToken === "streaming" || card.statusToken === "live" ? Theme.success
                     : card.statusToken === "warning" ? Theme.warning
                     : card.statusToken === "error" ? Theme.error
                     : card.statusToken === "connecting" ? Theme.primary
                     : Theme.mutedStrong
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        // Adaptive SlotMeter (pips <= 4, proportional bar 5..16)
        SlotMeter {
            visible: card.showSlotMeter
            yours: card.ownSlots
            elsewhere: card.otherSlots
            capacity: card.maxControllers
            Layout.fillWidth: true
        }

        // Optional status note (mouse control off/not supported, UIPI, close reason)
        Text {
            visible: card.noteText.length > 0
            text: card.noteText
            font.pixelSize: Tokens.textDetail
            color: Theme.contrastThemeActive ? Theme.onSurface
                 : card.noteIsWarning ? Theme.warning : Theme.mutedStrong
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        Item { Layout.fillHeight: true }

        // Footer bar: key action leading (D-16), hidden when no buttons apply
        RowLayout {
            id: footerBar
            visible: card.primaryActionLabel.length > 0 || card.secondaryActionLabel.length > 0
            Layout.fillWidth: true
            spacing: Tokens.s3

            DishButton {
                id: primaryBtn
                objectName: "pcCardPrimaryButton"
                visible: card.primaryActionLabel.length > 0
                text: card.primaryActionLabel
                variant: card.primaryEmphasized ? DishButton.Primary : DishButton.Outline
                size: DishButton.Small
                onClicked: card.primaryActionRequested()
            }

            DishButton {
                id: secondaryBtn
                objectName: "pcCardSecondaryButton"
                visible: card.secondaryActionLabel.length > 0
                text: card.secondaryActionLabel
                variant: DishButton.Outline
                size: DishButton.Small
                onClicked: card.secondaryActionRequested()
            }

            Item { Layout.fillWidth: true }
        }
    }
}
