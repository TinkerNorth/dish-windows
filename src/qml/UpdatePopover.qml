// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The panel behind the update pill. It NEVER opens by itself and never takes
// focus: an update is an offer, not an interruption, and the app must stay
// usable with it on screen. Every action here is also reachable from Settings,
// so dismissing it costs the user nothing.

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Popup {
    id: popover

    readonly property real maxPopoverWidth: Overlay.overlay && Overlay.overlay.width > 0
        ? Math.min(Tokens.sheetMaxWidth, Math.max(240, Overlay.overlay.width - Tokens.s8))
        : Tokens.sheetMaxWidth
    readonly property real maxPopoverHeight: Overlay.overlay && Overlay.overlay.height > 0
        ? Math.max(180, Overlay.overlay.height - Tokens.s16)
        : 480

    width: Math.min(Math.round(Tokens.desktopCardWidth * Math.min(Tokens.textScale, 1.5)),
                    popover.maxPopoverWidth)
    height: Math.min(popoverLayout.implicitHeight + popover.topPadding + popover.bottomPadding,
                     popover.maxPopoverHeight)
    margins: Tokens.s4
    padding: Tokens.s7

    modal: false
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    readonly property bool busy: App.updates.updatePhase === "downloading"
                                 || App.updates.updatePhase === "verifying"
    readonly property bool ready: App.updates.updatePhase === "ready"

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: Theme.bandBorderWidth
        border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outlineStrong
        layer.enabled: !Theme.contrastThemeActive
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.contrastThemeActive ? 0.0 : Math.min(1.0, Theme.shadowOverlayBlur / 64.0)
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }
    }

    contentItem: ColumnLayout {
        id: popoverLayout
        spacing: Tokens.s4

        Label {
            Layout.fillWidth: true
            text: popover.ready ? qsTr("Restart to update")
                 : popover.busy ? qsTr("Downloading Dish %1").arg(App.updates.updateVersion)
                 : qsTr("Update available")
            color: Theme.onSurface
            font.pixelSize: Tokens.textHeading
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
        }

        ScrollView {
            id: bodyScroll
            clip: true
            contentWidth: availableWidth
            focusPolicy: Qt.NoFocus
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical.policy: ScrollBar.AsNeeded
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: bodyColumn.implicitHeight

            ColumnLayout {
                id: bodyColumn
                width: bodyScroll.availableWidth
                spacing: Tokens.s4

                // The offer's facts: version and weight, in the mono voice the app uses
                // for every machine reading.
                Label {
                    Layout.fillWidth: true
                    visible: !popover.ready && !popover.busy
                    text: qsTr("Dish %1 · %2").arg(App.updates.updateVersion).arg(App.updates.updateTotalText)
                    color: Theme.muted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: popover.ready
                    text: qsTr("Dish %1 is ready. Restart now, or it will be installed the next time Dish starts.")
                          .arg(App.updates.updateVersion)
                    color: Theme.muted
                    font.pixelSize: Tokens.textSummary
                    wrapMode: Text.WordWrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: !popover.ready && !popover.busy && App.updates.updatePortable
                    text: qsTr("You're running the portable version. Get the new zip from the releases page.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textSummary
                    wrapMode: Text.WordWrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: !popover.ready && !popover.busy && !App.updates.updatePortable
                             && App.updates.updateMeteredDeferred
                    text: qsTr("Waiting for an unmetered connection.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textSummary
                    wrapMode: Text.WordWrap
                }

                // D-79: show the unsupported-version warning during BOTH `available`
                // (e.g. portable zip or auto-download off) AND `ready`.
                Kit.Callout {
                    Layout.fillWidth: true
                    visible: (App.updates.updatePhase === "available" || popover.ready) && App.updates.updateRequired
                    tone: Kit.Callout.Warning
                    text: qsTr("This version is no longer supported.")
                }

                Kit.DishProgressBar {
                    Layout.fillWidth: true
                    visible: popover.busy
                    indeterminate: App.updates.updateProgress < 0
                    value: App.updates.updateProgress
                }

                Label {
                    Layout.fillWidth: true
                    visible: popover.busy
                    text: qsTr("%1 of %2").arg(App.updates.updateReceivedText).arg(App.updates.updateTotalText)
                    color: Theme.muted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Flow {
                    Layout.fillWidth: true
                    Layout.topMargin: Tokens.s2
                    spacing: Tokens.s4

                    Kit.KitButton {
                        visible: popover.ready
                        text: qsTr("Restart now")
                        onClicked: {
                            popover.close();
                            App.updates.restartToApplyUpdate();
                        }
                    }
                    Kit.OutlineButton {
                        visible: popover.ready
                        text: qsTr("Later")
                        onClicked: popover.close()
                    }

                    // Portable copies never download: the releases page is the whole
                    // update path for them.
                    Kit.KitButton {
                        visible: !popover.ready && !popover.busy && App.updates.updatePortable
                        text: qsTr("Open download page")
                        onClicked: {
                            popover.close();
                            App.updates.openReleaseNotes();
                        }
                    }
                    Kit.KitButton {
                        visible: !popover.ready && !popover.busy && !App.updates.updatePortable
                        text: qsTr("Download")
                        onClicked: App.updates.downloadUpdateNow()
                    }

                    Kit.OutlineButton {
                        visible: !popover.busy
                        text: qsTr("Release notes")
                        onClicked: App.updates.openReleaseNotes()
                    }
                }

                // Hidden while the update is required: there is nothing to skip to.
                Kit.OutlineButton {
                    Layout.alignment: Qt.AlignLeft
                    visible: !popover.ready && !popover.busy && !App.updates.updateRequired
                    size: Kit.DishButton.Small
                    text: qsTr("Skip this version")
                    onClicked: {
                        popover.close();
                        App.updates.skipUpdate();
                    }
                }
            }
        }
    }
}
