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
import Dish.Kit.Face as Face

Kit.ContentDialog {
    id: dialog

    property string transport: "satellite"
    property string addressError: ""
    property string udpPortError: ""
    property bool advancedOpen: false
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
        dialog.openPrefilled(defaultTransport, "", "", 0);
    }

    // Pre-fills fields from a dish://custom-connection deep link without ever
    // auto-connecting (N-12 zero-auto-mutation law).
    function openPrefilled(defaultTransport, prefillAddress, prefillName, prefillUdpPort) {
        App.cancelCustomConnection();
        dialog.probing = false;
        dialog.transport = defaultTransport === "moonlight" ? "moonlight" : "satellite";
        dialog.addressError = "";
        dialog.udpPortError = "";
        addressField.text = prefillAddress ? String(prefillAddress) : "";
        nameField.text = prefillName ? String(prefillName) : "";
        const udpNum = prefillUdpPort !== undefined ? Number(prefillUdpPort) : 0;
        const hasCustomUdp = dialog.transport === "satellite"
                             && Math.floor(udpNum) === udpNum
                             && udpNum >= 1 && udpNum <= 65535;
        udpPortField.text = hasCustomUdp ? String(udpNum) : "";
        dialog.advancedOpen = hasCustomUdp;
        dialog.open();
    }

    function parsedSatelliteUdpPort() {
        if (!dialog.advancedOpen)
            return 9876;
        const raw = udpPortField.text.trim();
        if (raw.length === 0)
            return 9876;
        if (!/^[0-9]{1,5}$/.test(raw))
            return -1;
        const value = Number(raw);
        if (Math.floor(value) !== value || value < 1 || value > 65535)
            return -1;
        return value;
    }

    onOpened: {
        dialog.probing = false;
        dialog.addressError = "";
        dialog.udpPortError = "";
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
        dialog.udpPortError = "";
        dialog.advancedOpen = false;
        addressField.clear();
        nameField.clear();
        udpPortField.clear();
    }

    onAccepted: {
        const addr = addressField.text.trim();
        if (addr.length === 0) {
            dialog.addressError = qsTr("Enter an IP address or hostname.");
            return;
        }
        if (dialog.probing)
            return;
        let udpPort = 9876;
        if (dialog.transport === "satellite") {
            udpPort = dialog.parsedSatelliteUdpPort();
            if (udpPort < 1) {
                dialog.udpPortError = qsTr("Enter a port between 1 and 65535.");
                return;
            }
        }
        const hostName = nameField.text.trim();
        dialog.addressError = "";
        dialog.udpPortError = "";
        dialog.probing = true;
        const started = dialog.transport === "satellite"
                        ? App.addCustomConnection(dialog.transport, addr, hostName, udpPort)
                        : App.addCustomConnection(dialog.transport, addr, hostName);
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
                dialog.udpPortError = "";
                if (dialog.transport === "moonlight") {
                    dialog.advancedOpen = false;
                    udpPortField.clear();
                }
            }
        },
        Label {
            text: dialog.transport === "moonlight"
                  ? qsTr("Enter the host’s IP address or hostname, with an optional port for Moonlight.")
                  : qsTr("Enter the IP address or hostname of a PC running Dish Satellite. Add :port to override the default HTTPS/pairing port (9443).")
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
        AbstractButton {
            id: advancedToggle
            visible: dialog.transport === "satellite"
            enabled: !dialog.probing
            Layout.alignment: Qt.AlignLeft
            implicitHeight: Math.max(Tokens.minTouch,
                                     advancedToggle.implicitContentHeight
                                     + advancedToggle.topPadding + advancedToggle.bottomPadding)
            leftPadding: Tokens.s2
            rightPadding: Tokens.s3
            topPadding: Tokens.s1
            bottomPadding: Tokens.s1
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus

            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Advanced")
            Accessible.checked: dialog.advancedOpen

            onClicked: {
                dialog.advancedOpen = !dialog.advancedOpen;
                if (!dialog.advancedOpen) {
                    udpPortField.clear();
                    dialog.udpPortError = "";
                }
            }

            background: Item {
                Rectangle {
                    anchors.fill: parent
                    radius: Tokens.radiusChip
                    color: advancedToggle.down ? Theme.pressWash
                         : advancedToggle.hovered ? Theme.hoverWash
                         : "transparent"
                }
                Face.FocusFace {
                    anchors.fill: parent
                    active: advancedToggle.visualFocus
                    cornerRadius: Tokens.radiusChip
                    contrastThemeActive: Theme.contrastThemeActive
                    ringColor: Theme.focusRing
                    innerColor: Theme.surface
                }
            }

            contentItem: RowLayout {
                spacing: Tokens.s2

                Label {
                    text: dialog.advancedOpen ? "▾" : "▸"
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    Layout.alignment: Qt.AlignVCenter
                    Accessible.ignored: true
                }
                Label {
                    text: qsTr("Advanced")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        },
        ColumnLayout {
            visible: dialog.transport === "satellite" && dialog.advancedOpen
            Layout.fillWidth: true
            spacing: Tokens.s2

            Label {
                text: qsTr("UDP streaming port (optional, default 9876)")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.KitTextField {
                id: udpPortField
                Layout.fillWidth: true
                enabled: !dialog.probing
                placeholderText: "9876"
                inputMethodHints: Qt.ImhDigitsOnly
                maximumLength: 5
                hasError: dialog.udpPortError.length > 0
                errorText: dialog.udpPortError
                Accessible.name: qsTr("UDP streaming port (optional)")
                onTextChanged: if (!dialog.probing) dialog.udpPortError = ""
                onAccepted: if (dialog.acceptEnabled) dialog.accepted()
            }
        },
        Kit.DishProgressBar {
            visible: dialog.probing
            indeterminate: true
            Layout.fillWidth: true
        }
    ]
}
