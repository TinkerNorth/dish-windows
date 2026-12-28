// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-102 fast-track 1-screen first-run welcome: centered brand mark, clear value
// summary, optional Dish Satellite download link, Skip, and primary Get started
// action (which opens the setup wizard).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Item {
    id: screen

    // Both exits are completions: Skip emits this too, and the host marks
    // onboarding complete either way. runSetup=true asks the host to open Setup.
    signal finished(bool runSetup)

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"

    // Esc exits like Skip; the flow is never a trap.
    focus: true
    Keys.onEscapePressed: function (event) {
        screen.finished(false);
        event.accepted = true;
    }

    // TabFocusReason so the primary button shows its visual focus ring.
    Component.onCompleted: primaryButton.forceActiveFocus(Qt.TabFocusReason)

    ColumnLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        ScrollView {
            id: welcomeScroll
            clip: true
            contentWidth: availableWidth
            focusPolicy: Qt.NoFocus
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical.policy: ScrollBar.AsNeeded
            Layout.fillWidth: true
            Layout.fillHeight: true

            Item {
                width: welcomeScroll.availableWidth
                height: Math.max(welcomeScroll.availableHeight,
                                 heroColumn.implicitHeight + Tokens.s16)

                ColumnLayout {
                    id: heroColumn
                    anchors.centerIn: parent
                    width: Math.min(Math.round(460 * Tokens.textScale),
                                    Tokens.setupColumn,
                                    Math.max(240, welcomeScroll.availableWidth - Tokens.s24))
                    spacing: Tokens.s6

                    Kit.BrandGlyph {
                        glyph: "dish-master"
                        Layout.preferredWidth: Tokens.glyphHero
                        Layout.preferredHeight: Tokens.glyphHero
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Kit.Eyebrow {
                        text: qsTr("Welcome")
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Label {
                        text: qsTr("Play your PC anywhere on your network")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textHero
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr("Dish streams your PC screen, sound, and controllers over your local network with Dish Satellite, Sunshine, Apollo, Vibepollo, Wolf, or Punktfunk. Nearby PCs are discovered automatically.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textBase
                        lineHeight: 1.55
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Kit.DishButton {
                        text: qsTr("Download Dish Satellite")
                        variant: Kit.DishButton.Outline
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: Tokens.s2
                        onClicked: App.openExternalUrl(screen.satelliteUrl)
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.pagePadding
            Layout.rightMargin: Tokens.pagePadding
            Layout.bottomMargin: Tokens.s8
            spacing: Tokens.s4

            Item { Layout.fillWidth: true }
            Kit.DishButton {
                id: skipButton
                text: qsTr("Skip")
                KeyNavigation.right: primaryButton
                onClicked: screen.finished(false)
            }
            Kit.DishButton {
                id: primaryButton
                variant: Kit.DishButton.Primary
                text: qsTr("Get started")
                KeyNavigation.left: skipButton
                onClicked: screen.finished(true)
            }
        }
    }
}
