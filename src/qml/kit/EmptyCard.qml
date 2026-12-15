// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// EmptyCard — fixed-width Dish 1.0 invitation card for empty Home grids.
// Pure kit component: consumes immutable props and emits actionRequested().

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

    contentItem: ColumnLayout {
        spacing: Tokens.s3

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            BrandGlyph {
                glyph: emptyCard.glyph
                Layout.preferredWidth: Tokens.glyphMd
                Layout.preferredHeight: Tokens.glyphMd
            }

            Text {
                text: emptyCard.title
                font.pixelSize: Tokens.textHeading
                font.weight: Font.DemiBold
                color: Theme.onSurface
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        Text {
            text: emptyCard.body
            font.pixelSize: Tokens.textDetail
            color: Theme.mutedStrong
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            DishButton {
                visible: emptyCard.actionLabel.length > 0
                text: emptyCard.actionLabel
                variant: DishButton.Primary
                size: DishButton.Small
                onClicked: emptyCard.actionRequested()
            }
            Item { Layout.fillWidth: true }
        }
    }
}
