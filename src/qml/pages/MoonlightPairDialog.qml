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
    property string pin: ""
    property bool rejected: false
    // Set once the pairing attempt settles on its own so closing does not
    // cancel an already finished exchange.
    property bool settled: false

    eyebrow: qsTr("Pairing")
    heading: qsTr("Pair with %1").arg(pairSheet.hostName)
    preferredWidth: 430
    rejectText: qsTr("Cancel")
    acceptText: qsTr("Done")
    acceptEnabled: false

    Connections {
        target: App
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

    onClosed: {
        if (!pairSheet.settled && pairSheet.hostId.length > 0)
            App.cancelMoonlightPairing(pairSheet.hostId);
    }

    function openFor(id, name) {
        pairSheet.hostId = id;
        pairSheet.hostName = name;
        pairSheet.rejected = false;
        pairSheet.settled = false;
        pairSheet.pin = App.moonlightPairingPin();
        App.pairMoonlightHost(id, pairSheet.pin);
        pairSheet.open();
    }

    body: [
        Label {
            textFormat: Text.StyledText
            text: qsTr("Type this PIN into the <b>%1</b> web interface to approve the pairing.")
                      .arg(pairSheet.hostName)
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },
        RowLayout {
            spacing: Tokens.s4
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s3
            Layout.bottomMargin: Tokens.s3

            Repeater {
                model: 4
                delegate: Rectangle {
                    id: pinCell
                    required property int index

                    implicitWidth: Math.max(40, Math.round(Tokens.textHero * 1.6))
                    implicitHeight: Math.max(48, Math.round(Tokens.textHero * 2.0))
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
        RowLayout {
            spacing: Tokens.s5
            Layout.fillWidth: true

            Kit.DishProgressBar {
                visible: !pairSheet.rejected
                indeterminate: true
                Layout.preferredWidth: 60
            }
            Label {
                text: pairSheet.rejected
                      ? qsTr("The host did not accept the pairing. Try again.")
                      : qsTr("Waiting for approval on the host…")
                color: pairSheet.rejected ? Theme.error : Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.DishButton {
                visible: pairSheet.rejected
                text: qsTr("New code")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                onClicked: pairSheet.openFor(pairSheet.hostId, pairSheet.hostName)
            }
        }
    ]
}
