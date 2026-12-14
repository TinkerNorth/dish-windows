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
    property string primaryActionLabel: qsTr("Open")
    property bool primaryEmphasized: false
    property string secondaryActionLabel: ""

    signal openRequested()
    signal primaryActionRequested()
    signal secondaryActionRequested()

    implicitWidth: Tokens.cardWidth
    implicitHeight: Math.max(Tokens.pcCardHeight,
                             card.implicitContentHeight + card.topPadding + card.bottomPadding)

    cornerRadius: Tokens.radiusCard
    fillColor: Theme.surface
    borderColor: Theme.outline
    band: false
    contrastThemeActive: Theme.contrastThemeActive
    showFocusRing: card.visualFocus
    focusRingColor: Theme.focusRing
    focusInnerColor: Theme.background

    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    topPadding: Tokens.cardInset
    bottomPadding: Tokens.cardInset
    leftPadding: Tokens.cardInset
    rightPadding: Tokens.cardInset

    Accessible.role: Accessible.Pane
    Accessible.name: card.label
    Accessible.description: card.statusLabel

    Keys.onReturnPressed: card.openRequested()
    Keys.onEnterPressed: card.openRequested()

    contentItem: ColumnLayout {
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

        // Footer bar: key action leading (D-16)
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            DishButton {
                text: card.primaryActionLabel
                variant: card.primaryEmphasized ? DishButton.Primary : DishButton.Outline
                size: DishButton.Small
                onClicked: card.primaryActionRequested()
            }

            DishButton {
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
