// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The 4-page first-run welcome pager: centered hero, step dots, and a
// Back / Skip / Next bar, over the bare window surface with no rail.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Item {
    id: screen

    // Both exits are completions: Skip emits this too, and the host marks
    // onboarding complete either way — a Skip that did not persist the flag
    // re-showed the whole welcome on every launch. runSetup=true (Finish) also
    // asks the host to open the setup wizard.
    signal finished(bool runSetup)

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"

    ListModel {
        id: pages
        ListElement {
            eyebrow: QT_TR_NOOP("Welcome")
            title: QT_TR_NOOP("Play your PC anywhere on your network")
            body: QT_TR_NOOP("Dish streams your PC screen, sound, and controllers over your local network with Dish Satellite, Sunshine, Apollo, Vibepollo, Wolf, or Punktfunk.")
            ctaLabel: QT_TR_NOOP("Download Dish Satellite")
            showMark: true
        }
        ListElement {
            eyebrow: QT_TR_NOOP("Ready")
            title: QT_TR_NOOP("Plug in a controller or pick a PC")
            body: QT_TR_NOOP("Dish discovers nearby PCs automatically. Start setup now, or skip straight to Home and add PCs anytime.")
            ctaLabel: ""
            showMark: false
        }
    }

    property int currentIndex: 0
    readonly property int pageCount: pages.count
    readonly property bool onFinalPage: currentIndex === pageCount - 1
    readonly property var currentPage: pages.get(currentIndex)

    // Esc exits like Skip; the flow is never a trap.
    focus: true
    Keys.onEscapePressed: function (event) {
        screen.finished(false);
        event.accepted = true;
    }

    // TabFocusReason so the button shows its visual focus ring, not bare focus.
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
                        visible: screen.currentPage.showMark
                    }
                    Kit.Eyebrow {
                        text: qsTr(screen.currentPage.eyebrow)
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Label {
                        text: qsTr(screen.currentPage.title)
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textHero
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr(screen.currentPage.body)
                        color: Theme.muted
                        font.pixelSize: Tokens.textBase
                        lineHeight: 1.55
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Kit.DishButton {
                        text: screen.currentPage.ctaLabel.length > 0
                              ? qsTr(screen.currentPage.ctaLabel) : ""
                        visible: screen.currentPage.ctaLabel.length > 0
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: Tokens.s2
                        onClicked: App.openExternalUrl(screen.satelliteUrl)
                    }
                }
            }
        }

        Row {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s4
            Layout.bottomMargin: Tokens.s4
            spacing: Tokens.s4

            Repeater {
                model: screen.pageCount
                delegate: Rectangle {
                    required property int index
                    width: Tokens.dotSize
                    height: Tokens.dotSize
                    radius: Tokens.dotSize / 2
                    color: index === screen.currentIndex ? Theme.primary : Theme.surfaceDim
                    border.width: index === screen.currentIndex ? 0 : 1
                    border.color: Theme.outline
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.pagePadding
            Layout.rightMargin: Tokens.pagePadding
            Layout.bottomMargin: Tokens.s8
            spacing: Tokens.s4

            Kit.DishButton {
                text: qsTr("Back")
                visible: screen.currentIndex > 0
                onClicked: screen.currentIndex -= 1
            }
            Item { Layout.fillWidth: true }
            Kit.DishButton {
                text: qsTr("Skip")
                onClicked: screen.finished(false)
            }
            Kit.DishButton {
                id: primaryButton
                variant: Kit.DishButton.Primary
                text: screen.onFinalPage ? qsTr("Finish") : qsTr("Next")
                onClicked: {
                    if (screen.onFinalPage)
                        screen.finished(true);
                    else
                        screen.currentIndex += 1;
                }
            }
        }
    }
}
