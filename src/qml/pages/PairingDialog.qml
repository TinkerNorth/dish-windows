// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The single shell-owned pairing dialog (D-68 + D-96 pairing continuity):
// mounted once on AppShell so navigating between Home, Connections, and
// PcDetailPage never destroys, hides, or cancels an active 4-digit pairing key.
//
// Both pairing paths run at once and no tap gates either:
// - Path A: 4 discrete PIN cells for typing Satellite's PIN. Wrong PIN clears
//   the cells and shows an inline error WITHOUT affecting Path B's countdown or
//   approval poll.
// - Path B: 4-digit clientPin displayed immediately with live 1 Hz m:ss
//   countdown, inline "Rename this PC" control, and "Try again" that always
//   mints a fresh 4-digit code.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: pairDialog

    property string serverId: ""
    property string serverName: ""
    property bool submitting: false   // forward submit in flight
    property bool pairingSucceeded: false
    property bool renameOpen: false
    property bool _clearingOnReject: false

    readonly property bool reverseLive:
        pairDialog.serverId.length > 0
        && App.connections.reversePairingPhase !== "idle"
        && (App.connections.reversePairingServerId.length === 0
            || App.connections.reversePairingServerId === pairDialog.serverId)
    readonly property bool reverseEndedInError:
        App.connections.reversePairingPhase === "declined"
        || App.connections.reversePairingPhase === "windowclosed"
        || App.connections.reversePairingPhase === "ratelimited"
        || App.connections.reversePairingPhase === "identitychanged"
        || App.connections.reversePairingPhase === "versionmismatch"
    readonly property bool showReversePinCells:
        pairDialog.reverseLive
        && App.connections.reversePairingPhase !== "windowclosed"
        && App.connections.reversePairingPhase !== "ratelimited"

    property bool pinRejected: false
    property string pinReason: ""
    property int rejections: 0

    readonly property int pinLength: Math.max(4, Math.min(6, Number(App.connections.satellitePinDigits || 4)))
    readonly property int reversePinLength: Math.max(4, Math.min(6, App.connections.reversePairingPin.length > 0
                                                                     ? App.connections.reversePairingPin.length
                                                                     : pairDialog.pinLength))

    readonly property string countdownText: {
        const total = Math.max(0, Number(App.connections.reversePairingRemainingSec || 0));
        const mins = Math.floor(total / 60);
        const secs = total % 60;
        return mins + ":" + (secs < 10 ? "0" : "") + secs;
    }

    readonly property string pinErrorText: {
        if (!pairDialog.pinRejected)
            return "";
        let message;
        if (pairDialog.pinReason === "versionMismatch") {
            message = qsTr("%1 is running a different Satellite version. Update both, then pair again.")
                        .arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "unreachable") {
            message = qsTr("Couldn’t reach %1. Make sure it’s on and on your network.")
                        .arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "pending") {
            message = qsTr("%1 hasn’t approved the pairing yet.").arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "pinBurned") {
            message = qsTr("Too many failed attempts. Wait a moment or check the new PIN on %1.")
                        .arg(pairDialog.serverName);
        } else {
            message = qsTr("That PIN wasn’t accepted. Check the code on %1 and try again.")
                        .arg(pairDialog.serverName);
        }
        if (pairDialog.rejections >= 3) {
            message += " " + qsTr("The code changes if the Satellite screen was refreshed.");
        }
        return message;
    }

    eyebrow: qsTr("Pairing")
    heading: qsTr("Pair with %1").arg(pairDialog.serverName)
    preferredWidth: 430
    rejectText: qsTr("Cancel")
    acceptText: pairDialog.submitting ? qsTr("Pairing…") : qsTr("Pair")
    acceptEnabled: (pinInput.text.length === 4 || pinInput.text.length === 6)
                   && !pairDialog.submitting

    focus: true

    function openFor(id, name) {
        const sameActiveAttempt = id.length > 0
            && App.connections.reversePairingPhase === "awaiting"
            && App.connections.reversePairingServerId === id
            && App.connections.reversePairingPin.length === pairDialog.pinLength;
        pairDialog.serverId = id;
        pairDialog.serverName = name;
        pairDialog.pairingSucceeded = false;
        if (!sameActiveAttempt) {
            pairDialog.submitting = false;
            pairDialog.pinRejected = false;
            pairDialog.pinReason = "";
            pairDialog.rejections = 0;
            pairDialog.renameOpen = false;
            pinInput.clear();
            App.connections.cancelReversePairing();
            if (id.length > 0)
                App.connections.requestReversePairing(id);
        }
        if (!pairDialog.visible)
            pairDialog.open();
    }

    onOpened: pinInput.forceActiveFocus()

    body: [
        Label {
            text: qsTr("Enter the 4- or 6-digit PIN shown on the Satellite’s screen.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },

        Item {
            id: pinBlock
            implicitHeight: cellRow.implicitHeight
            Layout.fillWidth: true

            Row {
                id: cellRow
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Tokens.s4

                Repeater {
                    model: pinInput.text.length > 4 ? 6 : pairDialog.pinLength

                    delegate: Rectangle {
                        id: cell
                        required property int index

                        readonly property int cellCount: pinInput.text.length > 4 ? 6 : pairDialog.pinLength
                        readonly property bool armed: pinInput.activeFocus
                                                      && cell.index === Math.min(
                                                          pinInput.text.length,
                                                          cell.cellCount - 1)

                        implicitWidth: Math.max(40, Math.round(Tokens.textHero * 1.6))
                        implicitHeight: Math.max(48, Math.round(Tokens.textHero * 2.0))
                        radius: Tokens.radiusButton
                        color: Theme.surfaceDim
                        border.width: 1
                        border.color: pairDialog.pinRejected ? Theme.error
                                    : cell.armed ? Theme.primary
                                    : Theme.outline

                        Label {
                            anchors.centerIn: parent
                            text: cell.index < pinInput.text.length
                                  ? pinInput.text.charAt(cell.index) : ""
                            color: Theme.onSurface
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textHero
                        }
                    }
                }
            }

            TextInput {
                id: pinInput
                objectName: "pairingPinInput"
                anchors.fill: cellRow
                opacity: 0
                enabled: !pairDialog.submitting
                inputMethodHints: Qt.ImhDigitsOnly
                maximumLength: 24
                activeFocusOnTab: true

                Accessible.role: Accessible.EditableText
                Accessible.name: qsTr("Pairing PIN, 4 or 6 digits")
                Accessible.description: pairDialog.pinErrorText

                onTextChanged: {
                    const cleaned = pinInput.text.replace(/[^0-9]/g, "").substring(0, 6);
                    if (cleaned !== pinInput.text)
                        pinInput.text = cleaned;
                    if (!pairDialog._clearingOnReject && pairDialog.pinRejected && cleaned.length > 0)
                        pairDialog.pinRejected = false;
                }

                onAccepted: {
                    if (pairDialog.acceptEnabled)
                        pairDialog.accepted();
                }
            }
        },

        Label {
            id: pinErrorLabel
            objectName: "pairingPinErrorLabel"
            visible: pairDialog.pinErrorText.length > 0
            text: pairDialog.pinErrorText
            color: Theme.error
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
            Layout.fillWidth: true

            Accessible.role: Accessible.AlertMessage
            Accessible.name: pinErrorLabel.text
        },

        RowLayout {
            visible: pairDialog.reverseLive
            spacing: Tokens.s4
            Layout.fillWidth: true
            Layout.topMargin: Tokens.s2

            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outline }
            Label {
                text: qsTr("or")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outline }
        },

        Label {
            visible: pairDialog.showReversePinCells
            textFormat: Text.StyledText
            text: qsTr("Type this PIN on <b>%1</b> to approve the pairing.")
                      .arg(pairDialog.serverName)
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },
        RowLayout {
            visible: pairDialog.showReversePinCells
            spacing: Tokens.s4
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s3
            Layout.bottomMargin: Tokens.s3

            Repeater {
                model: pairDialog.reversePinLength
                delegate: Rectangle {
                    id: reverseCell
                    required property int index

                    implicitWidth: Math.max(40, Math.round(Tokens.textHero * 1.6))
                    implicitHeight: Math.max(48, Math.round(Tokens.textHero * 2.0))
                    radius: Tokens.radiusButton
                    color: Theme.surfaceDim
                    border.width: 1
                    border.color: Theme.outline

                    Label {
                        anchors.centerIn: parent
                        text: reverseCell.index < App.connections.reversePairingPin.length
                              ? App.connections.reversePairingPin.charAt(reverseCell.index) : ""
                        color: Theme.primary
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textHero
                    }
                }
            }
        },
        RowLayout {
            visible: pairDialog.reverseLive
            spacing: Tokens.s5
            Layout.fillWidth: true

            Kit.DishProgressBar {
                visible: App.connections.reversePairingPhase === "awaiting"
                indeterminate: true
                Layout.preferredWidth: 60
            }
            Label {
                objectName: "pairingReverseStatusLabel"
                text: App.connections.reversePairingPhase === "awaiting"
                          ? qsTr("Waiting for approval on the satellite…")
                      : App.connections.reversePairingPhase === "approved"
                          ? qsTr("Approved. Connecting…")
                      : App.connections.reversePairingPhase === "declined"
                          ? qsTr("The operator declined the pairing.")
                      : App.connections.reversePairingPhase === "timedout"
                          ? qsTr("No approval. The code expired.")
                      : App.connections.reversePairingPhase === "windowclosed"
                          ? qsTr("Click Open pairing window in Satellite on %1 first, or enter its PIN above.")
                                .arg(pairDialog.serverName)
                      : App.connections.reversePairingPhase === "ratelimited"
                          ? (App.connections.reversePairingRetryAfterSec > 0
                                 ? qsTr("Too many pairing attempts. Wait %1 seconds, then try again.")
                                       .arg(App.connections.reversePairingRetryAfterSec)
                                 : qsTr("Too many pairing attempts. Wait a moment, then try again."))
                      : App.connections.reversePairingPhase === "identitychanged"
                          ? qsTr("This satellite's security identity changed. If it was reinstalled, forget it here and pair again.")
                      : App.connections.reversePairingPhase === "versionmismatch"
                          ? qsTr("%1 is running a different Satellite version. Update both, then pair again.")
                                .arg(pairDialog.serverName)
                      : ""
                color: pairDialog.reverseEndedInError ? Theme.error
                     : App.connections.reversePairingPhase === "approved" ? Theme.success
                     : Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.DishButton {
                id: tryAgainBtn
                objectName: "pairingTryAgainButton"
                text: qsTr("Try again")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                visible: App.connections.reversePairingPhase === "declined"
                         || App.connections.reversePairingPhase === "timedout"
                         || App.connections.reversePairingPhase === "windowclosed"
                         || App.connections.reversePairingPhase === "ratelimited"
                onClicked: App.connections.requestReversePairing(pairDialog.serverId)
            }
            Label {
                id: countdownLabel
                objectName: "pairingCountdownLabel"
                visible: App.connections.reversePairingPhase === "awaiting"
                text: pairDialog.countdownText
                color: Theme.muted
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textCaption
            }
        },
        // Inline "Rename this PC" row so the operator can identify this Windows PC
        // on the Satellite approval screen without leaving pairing.
        ColumnLayout {
            visible: pairDialog.reverseLive
            Layout.fillWidth: true
            Layout.topMargin: Tokens.s2
            spacing: Tokens.s2

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Label {
                    text: qsTr("Device name: %1").arg(App.settings.deviceName)
                    color: Theme.mutedStrong
                    font.pixelSize: Tokens.textDetail
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Kit.DishButton {
                    objectName: "pairingRenamePcButton"
                    visible: !pairDialog.renameOpen
                    text: qsTr("Rename this PC")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: {
                        renameInput.text = App.settings.deviceName;
                        pairDialog.renameOpen = true;
                        renameInput.forceActiveFocus();
                        renameInput.selectAll();
                    }
                }
            }

            RowLayout {
                visible: pairDialog.renameOpen
                Layout.fillWidth: true
                spacing: Tokens.s2

                Kit.KitTextField {
                    id: renameInput
                    objectName: "pairingRenameInput"
                    Layout.fillWidth: true
                    placeholderText: qsTr("This PC’s name")
                    Accessible.name: qsTr("Rename this PC")
                    onAccepted: {
                        const trimmed = renameInput.text.trim();
                        if (trimmed.length > 0)
                            App.settings.setDeviceName(trimmed);
                        pairDialog.renameOpen = false;
                        pinInput.forceActiveFocus();
                    }
                }

                Kit.DishButton {
                    text: qsTr("Save")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    enabled: renameInput.text.trim().length > 0
                    onClicked: {
                        App.settings.setDeviceName(renameInput.text.trim());
                        pairDialog.renameOpen = false;
                        pinInput.forceActiveFocus();
                    }
                }
            }
        }
    ]

    onAccepted: {
        pairDialog.submitting = true;
        pairDialog.pinRejected = false;
        App.connections.pairByServerId(pairDialog.serverId, pinInput.text);
    }
    onRejected: {
        App.connections.cancelReversePairing();
        if (pairDialog.serverId.length > 0)
            App.connections.abandonPairing(pairDialog.serverId);
    }

    Connections { target: App; enabled: pairDialog.visible; function onErrorMessage(message) { pairDialog.submitting = false; } }
    Connections {
        target: App.connections
        enabled: pairDialog.visible

        function onPairingSucceeded() {
            pairDialog.pairingSucceeded = true;
            pairDialog.close();
        }
        function onReversePairingChanged() {
            if (App.connections.reversePairingPhase === "approved") {
                pairDialog.pairingSucceeded = true;
                pairDialog.close();
            }
        }
        // Keyed by the STABLE server id: clears PinCells and shows the inline
        // error WITHOUT disrupting Path B's live m:ss countdown or poll.
        function onPairingFailed(failedServerId, reasonToken) {
            if (failedServerId !== pairDialog.serverId)
                return;
            pairDialog.submitting = false;
            pairDialog.rejections += 1;
            pairDialog.pinReason = reasonToken;
            pairDialog._clearingOnReject = true;
            pinInput.clear();
            pairDialog._clearingOnReject = false;
            pairDialog.pinRejected = true;
            pinInput.forceActiveFocus();
        }
    }

    onClosed: {
        if (!pairDialog.pairingSucceeded && App.connections.reversePairingPhase !== "approved") {
            App.connections.cancelReversePairing();
            if (pairDialog.serverId.length > 0)
                App.connections.abandonPairing(pairDialog.serverId);
        }
        pairDialog._clearingOnReject = true;
        pinInput.clear();
        pairDialog._clearingOnReject = false;
        pairDialog.submitting = false;
        pairDialog.pinRejected = false;
        pairDialog.rejections = 0;
        pairDialog.renameOpen = false;
    }
}
