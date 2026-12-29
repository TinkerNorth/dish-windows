// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Controllers — Dish 1.0 D-88 hardware & capabilities inventory: responsive
// CardGrid of fixed-box ControllerCards (340 x 218 at 1.0x), DirectOfferCards
// for eligible USB HID pads/receivers, and the C0 EmptyCard when none.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: qsTr("Controllers")
    readonly property bool needsLiveTelemetry: true

    readonly property string headerTitle: qsTr("Controllers")
    readonly property string headerSub: qsTr("%n connected", "", App.controllers.slotCount)
                                        + " · " + qsTr("%n bound", "", App.controllers.boundSlotCount)
    readonly property string headerDot: App.controllers.slotCount > 0 ? "success" : "muted"

    property var hostShellApi: null
    readonly property var shellStack: StackView.view
    readonly property var shellApi: hostShellApi ? hostShellApi : (shellStack ? shellStack.shellApi : null)

    function pathNoteText(pathPhase, directFailure, waitingForController) {
        if (waitingForController)
            return qsTr("Waiting for controller");
        if (pathPhase === "needsReplug")
            return qsTr("Unplug and plug this controller back in to finish switching.");
        if (pathPhase === "restoreStuck")
            return qsTr("Windows hasn’t taken the controller back yet. Unplug and plug it back in.");
        if (directFailure === "permissionDenied")
            return qsTr("Direct access denied by another app.");
        if (directFailure === "busy")
            return qsTr("Device is held by another app or driver.");
        if (directFailure === "initFailed")
            return qsTr("Direct mode could not read this pad.");
        if (directFailure === "dropped")
            return qsTr("Device dropped during switch. Replug it.");
        return "";
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxGrid, parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        // C0 empty state when 0 controllers connected
        ColumnLayout {
            visible: App.controllers.slotCount === 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Controllers") }

            Kit.EmptyCard {
                glyph: "pad"
                title: qsTr("No controllers yet")
                body: qsTr("Wired or Bluetooth.")
                actionLabel: qsTr("Add a controller")
                cardHeight: Tokens.controllerCardHeight
                Layout.fillWidth: true
                Layout.maximumWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
                onActionRequested: {
                    if (page.shellApi)
                        page.shellApi.openSetupWizard("");
                }
            }
        }

        // Eligible USB Direct HID pads and wireless receivers (D-67, D-70)
        ColumnLayout {
            visible: App.controllers.slotCount > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            Repeater {
                id: directOffers
                model: App.controllers.slotModel
                delegate: Kit.DirectOfferCard {
                    id: directCard
                    required property string slotId
                    required property string name
                    required property bool registering
                    required property bool pathSupported
                    required property string pathPhase
                    required property string desiredPath
                    required property bool claimInProgress
                    required property string directFailure
                    required property bool waitingForController

                    visible: directCard.pathSupported && !directCard.registering
                    Layout.fillWidth: true
                    Layout.maximumWidth: Math.min(Tokens.contentMaxReading, bodyColumn.width)
                    title: directCard.name
                    subtitle: directCard.desiredPath === "direct"
                              ? (directCard.waitingForController
                                 ? qsTr("Reading this receiver directly over USB HID. Turn on a controller paired with it.")
                                 : qsTr("Dish is reading this controller directly over USB HID for full gyro, touchpad, and haptics."))
                              : qsTr("USB Direct HID is available for full gyro, touchpad, and haptic support.")
                    activeDirect: directCard.desiredPath === "direct"
                    busy: directCard.claimInProgress
                    failureText: page.pathNoteText(directCard.pathPhase, directCard.directFailure,
                                                   directCard.waitingForController)
                    onUseDirectRequested: App.controllers.setSlotPath(directCard.slotId, "direct")
                    onStopReadingRequested: App.controllers.setSlotPath(directCard.slotId, "standard")
                }
            }
        }

        // Hardware & capabilities ControllerCard grid (340 x 218 px at 1.0x)
        ColumnLayout {
            visible: App.controllers.slotCount > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Connected") }
                Item { Layout.fillWidth: true }
                Kit.LiveStat { text: qsTr("%n connected", "", App.controllers.slotCount) }
            }

            ControllerGrid {
                Layout.fillWidth: true
                shellApi: page.shellApi
            }
        }
    }

}
