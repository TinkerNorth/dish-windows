// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unified Custom connection dialog supporting both Satellite and Moonlight host
// transports with host[:port] parsing.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: dialog

    property string transport: "satellite"
    property string addressError: ""
    property bool probing: false

    signal submitted(string transport, string address, string name)
    signal moonlightPairingRequested(string hostId, string hostName)

    readonly property string satOptionLabel: qsTr("Satellite")
    readonly property string moonOptionLabel: qsTr("Moonlight host")

    eyebrow: qsTr("Connection")
    heading: qsTr("Custom connection")
    acceptText: dialog.probing ? qsTr("Connecting…") : qsTr("Connect")
    rejectText: qsTr("Cancel")
    preferredWidth: Tokens.sheetMaxWidth
    acceptEnabled: addressField.text.trim().length > 0 && !dialog.probing

    function openFor(defaultTransport) {
        dialog.openPrefilled(defaultTransport, "", "");
    }

    // Pre-fills fields from a dish://custom-connection deep link without ever
    // auto-connecting (N-12 zero-auto-mutation law).
    function openPrefilled(defaultTransport, prefillAddress, prefillName) {
        App.cancelCustomConnection();
        dialog.probing = false;
        dialog.transport = defaultTransport === "moonlight" ? "moonlight" : "satellite";
        dialog.addressError = "";
        addressField.text = prefillAddress ? String(prefillAddress) : "";
        nameField.text = prefillName ? String(prefillName) : "";
        dialog.open();
    }

    onOpened: {
        dialog.probing = false;
        dialog.addressError = "";
        addressField.forceActiveFocus();
    }

    onRejected: {
        if (dialog.probing)
            App.cancelCustomConnection();
        dialog.probing = false;
    }

    onClosed: {
        if (dialog.probing)
            App.cancelCustomConnection();
        dialog.probing = false;
        dialog.addressError = "";
        addressField.clear();
        nameField.clear();
    }

    onAccepted: {
        const addr = addressField.text.trim();
        if (addr.length === 0) {
            dialog.addressError = qsTr("Enter an IP address or hostname.");
            return;
        }
        if (dialog.probing)
            return;
        const hostName = nameField.text.trim();
        dialog.addressError = "";
        dialog.probing = true;
        const started = App.addCustomConnection(dialog.transport, addr, hostName);
        if (!started && dialog.probing) {
            dialog.probing = false;
            if (dialog.addressError.length === 0) {
                dialog.addressError = qsTr("Could not connect to that address. Check the host and port and try again.");
            }
        }
    }

    Connections {
        target: App
        enabled: dialog.visible

        function onCustomConnectionFinished(ok, usedTransport, targetId, targetLabel, needsPairing, errorMessage) {
            dialog.probing = false;
            if (!ok) {
                dialog.addressError = errorMessage.length > 0
                    ? errorMessage
                    : qsTr("Could not connect to that address. Check the host and port and try again.");
                return;
            }
            const submittedAddr = addressField.text.trim();
            const submittedName = nameField.text.trim();
            dialog.close();
            dialog.submitted(usedTransport, submittedAddr, submittedName);
            if (usedTransport === "moonlight" && needsPairing && targetId.length > 0)
                dialog.moonlightPairingRequested(targetId, targetLabel);
        }
    }

    body: [
        Kit.SegmentedControl {
            id: transportSegment
            enabled: !dialog.probing
            options: [dialog.satOptionLabel, dialog.moonOptionLabel]
            value: dialog.transport === "moonlight" ? dialog.moonOptionLabel : dialog.satOptionLabel
            Accessible.name: qsTr("Connection type")
            onPicked: function (option) {
                dialog.transport = option === dialog.moonOptionLabel ? "moonlight" : "satellite";
                dialog.addressError = "";
            }
        },
        Label {
            text: dialog.transport === "moonlight"
                  ? qsTr("Enter the host’s IP address or hostname, with an optional port for Moonlight.")
                  : qsTr("Enter the IP address or hostname of a PC running Dish Satellite, with an optional port.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },
        Kit.KitTextField {
            id: addressField
            Layout.fillWidth: true
            enabled: !dialog.probing
            placeholderText: dialog.transport === "moonlight"
                             ? qsTr("192.168.1.20")
                             : qsTr("192.168.1.50")
            hasError: dialog.addressError.length > 0
            errorText: dialog.addressError
            Accessible.name: qsTr("Host address")
            onTextChanged: if (!dialog.probing) dialog.addressError = ""
            onAccepted: if (dialog.acceptEnabled) dialog.accepted()
        },
        Kit.KitTextField {
            id: nameField
            Layout.fillWidth: true
            enabled: !dialog.probing
            placeholderText: qsTr("Name (optional)")
            Accessible.name: qsTr("Host name (optional)")
            onAccepted: if (dialog.acceptEnabled) dialog.accepted()
        },
        Kit.DishProgressBar {
            visible: dialog.probing
            indeterminate: true
            Layout.fillWidth: true
        }
    ]
}
