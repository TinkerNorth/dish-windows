// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Advice attached to the step the user is on; ErrorBanner is for something that
// failed and can be retried. Backed by Dish.Kit.Face.ControlFace with band:true
// so Windows Contrast Themes draw the 2 px WindowText edge (D-46).

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: callout

    enum Tone { Info, Warning, Error }

    property int tone: Callout.Info
    property string text: ""
    property string glyph: ""

    default property alias actions: actionRow.data

    readonly property color toneColor: callout.tone === Callout.Warning ? Theme.warning
                                     : callout.tone === Callout.Error ? Theme.error
                                     : Theme.primary

    cornerRadius: Tokens.radiusButton
    fillColor: callout.tone === Callout.Warning ? Theme.warningFill
             : callout.tone === Callout.Error ? Theme.errorFill
             : Theme.primaryFill
    borderColor: Theme.contrastThemeActive ? Theme.onSurface : Theme.alpha(callout.toneColor, 0.25)
    band: true
    contrastThemeActive: Theme.contrastThemeActive

    topPadding: Tokens.s5
    bottomPadding: Tokens.s5
    leftPadding: Tokens.s6
    rightPadding: Tokens.s6

    Accessible.role: Accessible.StaticText
    Accessible.name: callout.text

    contentItem: ColumnLayout {
        spacing: Tokens.s3

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s5

            BrandGlyph {
                glyph: callout.glyph
                visible: callout.glyph.length > 0
                Layout.preferredWidth: Tokens.glyphSm
                Layout.preferredHeight: Tokens.glyphSm
                Layout.alignment: Qt.AlignTop
            }

            Text {
                text: callout.text
                color: Theme.contrastThemeActive ? Theme.onSurface : callout.toneColor
                font.pixelSize: Tokens.textDetail
                lineHeight: 1.5
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }
        }

        Flow {
            id: actionRow
            Layout.fillWidth: true
            spacing: Tokens.s4
            visible: actionRow.implicitHeight > 0
        }
    }
}
