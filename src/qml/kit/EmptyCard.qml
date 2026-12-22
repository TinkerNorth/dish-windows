// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// EmptyCard — fixed-width Dish 1.0 invitation card matching the empty box of
// BindingCard, ControllerCard, and PcCard (28 px centered glyph, heading,
// muted hint, and full-width filled action button). Pure kit component.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: emptyCard

    property string glyph: "dish"
    property string title: ""
    property string body: ""
    property string actionLabel: ""
    property int cardHeight: Tokens.pcCardHeight

    signal actionRequested()

    readonly property int controlHeight: Math.max(Tokens.minTouch, Math.round(Tokens.minTouch * Tokens.textScale))

    implicitWidth: Tokens.cardWidth
    implicitHeight: Math.max(emptyCard.cardHeight,
                             emptyCard.implicitContentHeight + emptyCard.topPadding + emptyCard.bottomPadding)

    cornerRadius: Tokens.radiusCard
    fillColor: Theme.surface
    borderColor: Theme.outline
    contrastThemeActive: Theme.contrastThemeActive

    topPadding: Tokens.cardInset
    bottomPadding: Tokens.cardInset
    leftPadding: Tokens.cardInset
    rightPadding: Tokens.cardInset

    Accessible.role: Accessible.StaticText
    Accessible.name: emptyCard.title
    Accessible.description: emptyCard.body

    contentItem: ColumnLayout {
        spacing: Tokens.s0

        Item { Layout.fillHeight: true }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s0

            BrandGlyph {
                glyph: emptyCard.glyph
                Layout.preferredWidth: Tokens.glyphLg
                Layout.preferredHeight: Tokens.glyphLg
                Layout.alignment: Qt.AlignHCenter
            }

            Item { Layout.preferredHeight: Tokens.s4 }

            Text {
                text: emptyCard.title
                font.pixelSize: Tokens.textHeading
                font.weight: Font.DemiBold
                color: Theme.onSurface
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                Layout.fillWidth: true
            }

            Item { Layout.preferredHeight: Tokens.s1 }

            Text {
                text: emptyCard.body
                font.pixelSize: Tokens.textDetail
                color: Theme.muted
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        Item { Layout.fillHeight: true; Layout.minimumHeight: Tokens.s8 }

        DishButton {
            visible: emptyCard.actionLabel.length > 0
            Layout.fillWidth: true
            text: emptyCard.actionLabel
            variant: DishButton.Primary
            size: DishButton.Small
            minButtonHeight: emptyCard.controlHeight
            onClicked: emptyCard.actionRequested()
        }
    }
}
