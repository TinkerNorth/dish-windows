// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared Moonlight PIN pairing dialog — displays a freshly generated 4-digit
// PIN for the user to enter in the Sunshine / Apollo / Wolf web UI.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: pairSheet

    property string hostId: ""
    property string hostName: ""
    property string vendorName: ""
    property string webUiUrl: ""
    property bool supportsOtp: false
    property bool useOtpMode: false
    property string pin: ""
    property bool rejected: false
    // Set once the pairing attempt settles on its own so closing does not
    // cancel an already finished exchange.
    property bool settled: false

    eyebrow: qsTr("Pairing")
    heading: qsTr("Pair with %1").arg(pairSheet.hostName)
    preferredWidth: Tokens.sheetMaxWidth
    rejectText: qsTr("Cancel")
    acceptText: pairSheet.useOtpMode ? qsTr("Pair") : ""
    acceptEnabled: pairSheet.useOtpMode && otpPinField.text.trim().length >= 4

    onOpened: pairSheet.settled = false

    Connections {
        target: App.connections
        function onMoonlightPairingFinished(id, ok) {
            if (!pairSheet.visible || id !== pairSheet.hostId)
                return;
            pairSheet.settled = true;
            if (ok)
                pairSheet.close();
            else
                pairSheet.rejected = true;
        }
    }

    onAccepted: {
        if (!pairSheet.useOtpMode || pairSheet.hostId.length === 0)
            return;
        pairSheet.rejected = false;
        pairSheet.settled = false;
        App.connections.pairMoonlightHostWithOtp(pairSheet.hostId, otpPinField.text.trim(),
                                     otpPassField.text.trim());
    }

    onClosed: {
        if (!pairSheet.settled && pairSheet.hostId.length > 0)
            App.connections.cancelMoonlightPairing(pairSheet.hostId);
    }

    function openFor(id, name) {
        pairSheet.hostId = id;
        pairSheet.hostName = name;
        const d = App.connections.pcDetail(id);
        pairSheet.vendorName = String(d.vendorDisplayName || qsTr("Sunshine"));
        pairSheet.webUiUrl = String(d.webUiUrl || "");
        pairSheet.supportsOtp = Boolean(d.supportsOtpPairing);
        pairSheet.useOtpMode = false;
        pairSheet.rejected = false;
        pairSheet.settled = false;
        pairSheet.pin = App.connections.moonlightPairingPin();
        otpPinField.clear();
        otpPassField.clear();
        App.connections.pairMoonlightHost(id, pairSheet.pin);
        pairSheet.open();
    }

    body: [
        Kit.SegmentedControl {
            visible: pairSheet.supportsOtp
            options: [qsTr("PIN"), qsTr("One-time passcode")]
            value: pairSheet.useOtpMode ? qsTr("One-time passcode") : qsTr("PIN")
            onPicked: function (opt) {
                const nextOtp = opt === qsTr("One-time passcode");
                if (nextOtp === pairSheet.useOtpMode)
                    return;
                pairSheet.useOtpMode = nextOtp;
                pairSheet.rejected = false;
                if (nextOtp) {
                    App.connections.cancelMoonlightPairing(pairSheet.hostId);
                } else {
                    pairSheet.pin = App.connections.moonlightPairingPin();
                    App.connections.pairMoonlightHost(pairSheet.hostId, pairSheet.pin);
                }
            }
        },
        Label {
            visible: !pairSheet.useOtpMode
            textFormat: Text.StyledText
            text: qsTr("Enter this PIN in <b>%1</b> on <b>%2</b> to approve the pairing.")
                      .arg(pairSheet.vendorName).arg(pairSheet.hostName)
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },
        RowLayout {
            visible: !pairSheet.useOtpMode
            spacing: Tokens.s4
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s3
            Layout.bottomMargin: Tokens.s3

            Repeater {
                model: 4
                delegate: Rectangle {
                    id: pinCell
                    required property int index

                    implicitWidth: Math.max(Tokens.minTouch, Math.round(Tokens.textHero * 1.6))
                    implicitHeight: Math.max(Tokens.s12, Math.round(Tokens.textHero * 2.0))
                    radius: Tokens.radiusButton
                    color: Theme.surfaceDim
                    border.width: 1
                    border.color: pairSheet.rejected ? Theme.error : Theme.outline

                    Label {
                        anchors.centerIn: parent
                        text: pinCell.index < pairSheet.pin.length
                              ? pairSheet.pin.charAt(pinCell.index) : ""
                        color: Theme.primary
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textHero
                    }
                }
            }
        },
        ColumnLayout {
            visible: pairSheet.useOtpMode
            Layout.fillWidth: true
            spacing: Tokens.s3

            Label {
                text: qsTr("Enter the one-time passcode and passphrase from %1 on %2.")
                          .arg(pairSheet.vendorName).arg(pairSheet.hostName)
                color: Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.KitTextField {
                id: otpPinField
                Layout.fillWidth: true
                placeholderText: qsTr("One-time passcode")
                Accessible.name: qsTr("One-time passcode")
            }
            Kit.KitTextField {
                id: otpPassField
                Layout.fillWidth: true
                placeholderText: qsTr("Passphrase")
                echoMode: TextInput.Password
                Accessible.name: qsTr("Passphrase")
            }
        },
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.DishButton {
                visible: pairSheet.webUiUrl.length > 0
                text: qsTr("Open web UI")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                onClicked: { if (pairSheet.webUiUrl.length > 0) App.openExternalUrl(pairSheet.webUiUrl); }
            }

            Item { Layout.fillWidth: true }
        },
        RowLayout {
            spacing: Tokens.s5
            Layout.fillWidth: true

            Kit.DishProgressBar {
                visible: !pairSheet.rejected && !pairSheet.useOtpMode
                indeterminate: true
                Layout.preferredWidth: Tokens.s16
            }
            Label {
                text: pairSheet.rejected
                      ? qsTr("The PC did not accept the pairing. Try again.")
                      : (pairSheet.useOtpMode
                         ? qsTr("Submit the passcode to pair immediately.")
                         : qsTr("Waiting for approval on the PC…"))
                color: pairSheet.rejected ? Theme.error : Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.DishButton {
                visible: pairSheet.rejected && !pairSheet.useOtpMode
                text: qsTr("New code")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                onClicked: pairSheet.openFor(pairSheet.hostId, pairSheet.hostName)
            }
        }
    ]
}
