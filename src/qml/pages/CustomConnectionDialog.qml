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

    property string transport: "auto"
    property string addressError: ""
    property string udpPortError: ""
    property bool advancedOpen: false
    property bool probing: false

    signal submitted(string transport, string address, string name)
    signal moonlightPairingRequested(string hostId, string hostName)

    readonly property var protocolOptions: [
        qsTr("Auto"),
        qsTr("Satellite"),
        qsTr("Sunshine / Apollo"),
        qsTr("Punktfunk")
    ]
    readonly property var protocolTokens: ["auto", "satellite", "moonlight", "punktfunk"]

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
        App.connections.cancelCustomConnection();
        dialog.probing = false;
        const t = String(defaultTransport || "auto");
        dialog.transport = dialog.protocolTokens.indexOf(t) >= 0 ? t : "auto";
        dialog.addressError = "";
        dialog.udpPortError = "";
        addressField.text = prefillAddress ? String(prefillAddress) : "";
        nameField.text = prefillName ? String(prefillName) : "";
        const udpNum = prefillUdpPort !== undefined ? Number(prefillUdpPort) : 0;
        const hasCustomUdp = Math.floor(udpNum) === udpNum && udpNum >= 1 && udpNum <= 65535;
        udpPortField.text = hasCustomUdp ? String(udpNum) : "";
        dialog.advancedOpen = hasCustomUdp || dialog.transport !== "auto";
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
            App.connections.cancelCustomConnection();
        dialog.probing = false;
    }

    onClosed: {
        if (dialog.probing)
            App.connections.cancelCustomConnection();
        dialog.probing = false;
        dialog.addressError = "";
        dialog.udpPortError = "";
        dialog.advancedOpen = false;
        dialog.transport = "auto";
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
        if (dialog.transport === "auto" || dialog.transport === "satellite") {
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
        const started = App.connections.addCustomConnectionAuto(addr, hostName, dialog.transport, udpPort);
        if (!started && dialog.probing) {
            dialog.probing = false;
            if (dialog.addressError.length === 0) {
                dialog.addressError = qsTr("Could not connect to that address. Check the PC address and port and try again.");
            }
        }
    }

    Connections {
        target: App.connections
        enabled: dialog.visible

        function onCustomConnectionChanged() {
            if (dialog.probing && !App.connections.customConnectionBusy)
                dialog.probing = false;
        }

        function onCustomConnectionFinished(ok, usedTransport, targetId, targetLabel, needsPairing, errorMessage) {
            dialog.probing = false;
            if (!ok) {
                dialog.addressError = errorMessage.length > 0
                    ? errorMessage
                    : qsTr("Could not connect to that address. Check the PC address and port and try again.");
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
        Label {
            text: qsTr("Enter a PC IP address or hostname, with an optional :port. Dish automatically detects Satellite, Sunshine, Apollo, Vibepollo, Wolf, and Punktfunk.")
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
            placeholderText: qsTr("192.168.1.50 or gaming-pc.local")
            hasError: dialog.addressError.length > 0
            errorText: dialog.addressError
            Accessible.name: qsTr("PC address")
            onTextChanged: if (!dialog.probing) dialog.addressError = ""
            onAccepted: if (dialog.acceptEnabled) dialog.accepted()
        },
        Kit.KitTextField {
            id: nameField
            Layout.fillWidth: true
            enabled: !dialog.probing
            placeholderText: qsTr("Name (optional)")
            Accessible.name: qsTr("PC name (optional)")
            onAccepted: if (dialog.acceptEnabled) dialog.accepted()
        },
        AbstractButton {
            id: advancedToggle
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
                    dialog.transport = "auto";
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
            visible: dialog.advancedOpen
            Layout.fillWidth: true
            spacing: Tokens.s3

            Label {
                text: qsTr("Protocol")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                Layout.fillWidth: true
            }
            Kit.SegmentedControl {
                id: protocolSegment
                enabled: !dialog.probing
                options: dialog.protocolOptions
                value: dialog.protocolOptions[Math.max(0, dialog.protocolTokens.indexOf(dialog.transport))]
                Accessible.name: qsTr("Protocol override")
                onPicked: function (option) {
                    const idx = dialog.protocolOptions.indexOf(option);
                    dialog.transport = idx >= 0 ? dialog.protocolTokens[idx] : "auto";
                    dialog.addressError = "";
                    dialog.udpPortError = "";
                }
            }

            Label {
                visible: dialog.transport === "auto" || dialog.transport === "satellite"
                text: qsTr("Satellite UDP streaming port (optional, default 9876)")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.KitTextField {
                id: udpPortField
                visible: dialog.transport === "auto" || dialog.transport === "satellite"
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
