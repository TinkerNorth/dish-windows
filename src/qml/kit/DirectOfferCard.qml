// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DirectOfferCard — pure kit card rendered on ControllersPage for eligible
// USB Direct HID controllers or wireless receivers (D-67, D-70). Zero App.* imports.

import QtQuick
import QtQuick.Layouts
import Dish.Chrome

Card {
    id: offer

    property string title: ""
    property string subtitle: ""
    property bool activeDirect: false
    property bool busy: false
    property string failureText: ""

    signal useDirectRequested()
    signal stopReadingRequested()

    filled: true

    contentItem: ColumnLayout {
        spacing: Tokens.s4

        GridLayout {
            Layout.fillWidth: true
            columns: offer.availableWidth < Math.round(480 * Tokens.textScale) ? 1 : 2
            columnSpacing: Tokens.s4
            rowSpacing: Tokens.s3

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                BrandGlyph {
                    glyph: "pad"
                    Layout.preferredWidth: Tokens.glyphMd
                    Layout.preferredHeight: Tokens.glyphMd
                }

                ColumnLayout {
                    spacing: Tokens.s1
                    Layout.fillWidth: true

                    Text {
                        text: offer.title
                        font.pixelSize: Tokens.textBody
                        font.weight: Font.DemiBold
                        color: Theme.onSurface
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        text: offer.subtitle
                        font.pixelSize: Tokens.textDetail
                        color: Theme.mutedStrong
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }

            DishButton {
                text: offer.activeDirect ? qsTr("Stop reading") : qsTr("Use Direct")
                variant: offer.activeDirect ? DishButton.Outline : DishButton.Primary
                size: DishButton.Small
                enabled: !offer.busy
                Layout.alignment: Qt.AlignVCenter
                onClicked: offer.activeDirect ? offer.stopReadingRequested() : offer.useDirectRequested()
            }
        }

        ErrorBanner {
            visible: offer.failureText.length > 0
            text: offer.failureText
            tone: ErrorBanner.Warning
            Layout.fillWidth: true
        }
    }
}
