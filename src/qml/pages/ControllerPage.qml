// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ControllerPage — Dish 1.0 immediate M-2 controller settings surface (D-4, D-70, D-71).
// Every controller-owned control applies immediately with zero Save button and zero
// leave guard. Binding changes live separately in BindingEditorPage.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: page.controllerName

    property string slotId: ""
    property int revision: 0

    readonly property var detail: page.revision >= 0 ? App.slotDetail(page.slotId) : ({})
    readonly property string controllerName: String(page.detail.name || qsTr("Controller"))
    readonly property bool isBound: Boolean(page.detail.bound)
    readonly property bool isLive: Boolean(page.detail.boundLive)
    readonly property string steamTrackpads: String(page.detail.steamTrackpads || "none")

    readonly property string headerTitle: page.controllerName
    readonly property string headerSub: {
        const transport = page.detail.bluetooth ? qsTr("Bluetooth") : qsTr("USB");
        if (page.detail.pathSupported && !page.detail.bluetooth) {
            const pathWord = page.detail.usbDirect ? qsTr("Direct") : qsTr("Standard");
            return qsTr("%1 · %2").arg(transport).arg(pathWord);
        }
        return transport;
    }
    readonly property string headerDot: page.isLive ? "success" : page.isBound ? "warning" : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    // Family-accurate trackpad/touchpad options (D-70):
    // Steam 2015 -> 4 picks (Right stick, Touchpad, Mouse, Off)
    // Steam 2026 -> 3 picks (Touchpad, Mouse, Off)
    // PlayStation -> Touchpad, Mouse, Off ("Touchpad" replacing "Pad")
    readonly property var steamPickTokens: page.detail.trackpadPickChoices || []
    readonly property var steamPickLabels: {
        const out = [];
        for (let i = 0; i < page.steamPickTokens.length; ++i)
            out.push(page.trackpadLabel(page.steamPickTokens[i]));
        return out;
    }
    readonly property var psTouchpadTokens: ["off", "pad", "mouse"]
    readonly property var psTouchpadLabels: [qsTr("Off"), qsTr("Touchpad"), qsTr("Mouse")]

    Connections {
        target: App
        function onStateChanged() { page.revision += 1; }
        function onForwardedFeaturesChanged() { page.revision += 1; }
        function onTelemetryChanged() { page.revision += 1; }
    }

    function trackpadLabel(token) {
        if (token === "stick")
            return qsTr("Right stick");
        if (token === "pad")
            return qsTr("Touchpad");
        if (token === "mouse")
            return qsTr("Mouse");
        return qsTr("Off");
    }

    function doUnbindNow() {
        const previousHost = String(page.detail.boundConnectionId || "");
        const previousKind = String(page.detail.boundHostKind || "satellite");
        App.unbindSlot(page.slotId);
        if (page.shellApi && previousHost.length > 0) {
            page.shellApi.toast(qsTr("Unbound %1 from %2.")
                                .arg(page.controllerName)
                                .arg(String(page.detail.boundLabel || qsTr("PC"))), "info");
        }
        page.revision += 1;
        void previousKind;
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : Tokens.contentMaxReading)
        spacing: Tokens.sectionGap

        // ── Hardware & Input Path ───────────────────────────────────────────
        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s4

                GridLayout {
                    Layout.fillWidth: true
                    columns: bodyColumn.width < Math.round(520 * Tokens.textScale) ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.BrandGlyph {
                            glyph: "pad"
                            Layout.preferredWidth: Tokens.glyphLg
                            Layout.preferredHeight: Tokens.glyphLg
                        }

                        ColumnLayout {
                            spacing: Tokens.s1
                            Layout.fillWidth: true

                            Label {
                                text: page.controllerName
                                font.pixelSize: Tokens.textHeading
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s3
                                Label {
                                    text: page.headerSub
                                    font.pixelSize: Tokens.textDetail
                                    color: Theme.mutedStrong
                                }
                                Kit.BatteryIndicator {
                                    level: Number(page.detail.batteryLevel !== undefined ? page.detail.batteryLevel : 255)
                                    status: Number(page.detail.batteryStatus || 0)
                                }
                            }
                        }
                    }

                    Kit.SegmentedControl {
                        visible: Boolean(page.detail.pathSupported) && !Boolean(page.detail.bluetooth)
                        small: true
                        Layout.alignment: Qt.AlignVCenter
                        options: [qsTr("Standard"), qsTr("Direct")]
                        value: String(page.detail.desiredPath) === "direct" ? qsTr("Direct") : qsTr("Standard")
                        onPicked: function (option) {
                            App.setSlotPath(page.slotId, option === qsTr("Direct") ? "direct" : "standard");
                            page.revision += 1;
                        }
                    }
                }
            }
        }

        // ── Binding Summary (opens BindingEditorPage or Unbind) ─────────────
        ColumnLayout {
            visible: Boolean(page.detail.bindable)
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Binding") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: GridLayout {
                    columns: bodyColumn.width < Math.round(540 * Tokens.textScale) ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    ColumnLayout {
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: page.isBound
                                  ? qsTr("Bound to %1").arg(String(page.detail.boundLabel || qsTr("PC")))
                                  : qsTr("Not bound to a PC")
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Label {
                            text: page.isBound && String(page.detail.emulateName || "").length > 0
                                  ? qsTr("Emulated as %1").arg(String(page.detail.emulateName))
                                  : qsTr("Choose a PC and emulated controller type.")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    Flow {
                        Layout.fillWidth: bodyColumn.width < Math.round(540 * Tokens.textScale)
                        Layout.alignment: Qt.AlignVCenter
                        spacing: Tokens.s3

                        Kit.DishButton {
                            text: page.isBound ? qsTr("Configure binding") : qsTr("Bind…")
                            variant: Kit.DishButton.Primary
                            size: Kit.DishButton.Small
                            onClicked: {
                                if (page.shellApi) {
                                    page.shellApi.openBindingEditor(page.slotId,
                                                                    String(page.detail.boundConnectionId || ""));
                                }
                            }
                        }

                        Kit.DishButton {
                            visible: page.isBound
                            text: qsTr("Unbind")
                            variant: Kit.DishButton.Destructive
                            size: Kit.DishButton.Small
                            onClicked: {
                                if (page.isLive)
                                    unbindConfirm.open();
                                else
                                    page.doUnbindNow();
                            }
                        }
                    }
                }
            }
        }

        // ── Family-Accurate Trackpad / Touchpad Routing ─────────────────────
        ColumnLayout {
            visible: page.steamTrackpads !== "none" || Boolean(page.detail.hasTouchpad)
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                label: page.steamTrackpads !== "none" ? qsTr("Trackpads") : qsTr("Touchpad")
            }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    Label {
                        text: page.steamTrackpads === "2015"
                              ? qsTr("Choose how the right trackpad behaves (Steam Controller 2015).")
                              : page.steamTrackpads === "2026"
                                ? qsTr("Choose how the trackpads behave (Steam Controller 2026).")
                                : qsTr("Choose how this controller’s touchpad is routed to the PC.")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.mutedStrong
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Kit.SegmentedControl {
                        visible: page.steamTrackpads !== "none" && page.steamPickLabels.length > 0
                        options: page.steamPickLabels
                        value: page.trackpadLabel(String(page.detail.trackpadPick || "off"))
                        enabled: App.touchpadForwardingEnabled
                        onPicked: function (option) {
                            const idx = page.steamPickLabels.indexOf(option);
                            if (idx >= 0 && idx < page.steamPickTokens.length) {
                                App.setTrackpadPick(page.slotId, page.steamPickTokens[idx]);
                                page.revision += 1;
                            }
                        }
                    }

                    Kit.SegmentedControl {
                        visible: page.steamTrackpads === "none" && Boolean(page.detail.hasTouchpad)
                        options: page.psTouchpadLabels
                        value: {
                            const idx = page.psTouchpadTokens.indexOf(String(page.detail.touchpadMode || "pad"));
                            return page.psTouchpadLabels[idx >= 0 ? idx : 1];
                        }
                        enabled: App.touchpadForwardingEnabled && page.isBound
                        onPicked: function (option) {
                            const idx = page.psTouchpadLabels.indexOf(option);
                            if (idx >= 0 && page.isBound) {
                                App.setTouchpadMode(String(page.detail.boundConnectionId || ""),
                                                    page.psTouchpadTokens[idx]);
                                page.revision += 1;
                            }
                        }
                    }

                    Kit.Callout {
                        visible: !App.touchpadForwardingEnabled
                        tone: Kit.Callout.Info
                        text: qsTr("Touchpad forwarding is turned off globally in Settings › Forwarded features.")
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ── Immediate Per-Controller Feature Switches (D-4: global AND own) ─
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Controller features") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s5

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasMotion)
                        label: qsTr("Motion (gyro & accelerometer)")
                        description: App.motionForwardingEnabled
                            ? qsTr("Forward gyro and accelerometer samples from this controller.")
                            : qsTr("Turned off globally in Settings › Forwarded features.")
                        enabled: App.motionForwardingEnabled
                        checked: Boolean(page.detail.motionOn)
                        onToggled: function (checked) {
                            App.setMotionEnabled(page.slotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasRumble)
                        label: qsTr("Rumble")
                        description: App.rumbleForwardingEnabled
                            ? qsTr("Drive vibration motors on this controller from game feedback.")
                            : qsTr("Turned off globally in Settings › Forwarded features.")
                        enabled: App.rumbleForwardingEnabled
                        checked: Boolean(page.detail.rumbleOn)
                        onToggled: function (checked) {
                            App.setRumbleEnabled(page.slotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasMic)
                        label: qsTr("Controller microphone")
                        description: qsTr("Stream this controller’s built-in or headset microphone to the PC.")
                        checked: Boolean(page.detail.micOn)
                        onToggled: function (checked) {
                            App.setMicEnabled(page.slotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasSpeaker)
                        label: qsTr("Controller speaker & haptics")
                        description: qsTr("Play game audio and HD haptics through this controller’s speaker or headset jack.")
                        checked: Boolean(page.detail.speakerOn)
                        onToggled: function (checked) {
                            App.setSpeakerEnabled(page.slotId, checked);
                            page.revision += 1;
                        }
                    }
                }
            }
        }

        // ── Tuning & Diagnostics ────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Tuning & diagnostics") }

            Kit.RowButton {
                Layout.fillWidth: true
                title: qsTr("Dead zones")
                subtitle: qsTr("Adjust stick and trigger dead zones for this controller.")
                onClicked: {
                    if (page.shellApi)
                        page.shellApi.pushDetail("pages/DeadzoneSettingsPage.qml", qsTr("Dead zones"), {});
                }
            }

            Kit.RowButton {
                Layout.fillWidth: true
                visible: Boolean(page.detail.remappable)
                title: qsTr("Configure controls")
                subtitle: qsTr("Remap buttons, sticks, and triggers.")
                onClicked: {
                    if (page.shellApi) {
                        page.shellApi.pushDetail("pages/ControlsRemapPage.qml", qsTr("Configure controls"),
                                                 { slotId: page.slotId, slotName: page.controllerName });
                    }
                }
            }

            Kit.RowButton {
                Layout.fillWidth: true
                title: qsTr("Input inspector & bench")
                subtitle: qsTr("Inspect live inputs and test rumble, light bar, triggers, and audio.")
                onClicked: {
                    if (page.shellApi) {
                        page.shellApi.pushDetail("pages/InputInspectorPage.qml", qsTr("Input inspector"),
                                                 { slotId: page.slotId, slotName: page.controllerName });
                    }
                }
            }
        }
    }

    Kit.ConfirmDialog {
        id: unbindConfirm
        eyebrow: qsTr("Unbind")
        heading: qsTr("Unbind %1 while streaming?").arg(page.controllerName)
        bodyText: qsTr("The controller will stop sending input to %1 immediately.")
            .arg(String(page.detail.boundLabel || qsTr("this PC")))
        acceptText: qsTr("Unbind")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            unbindConfirm.close();
            page.doUnbindNow();
        }
    }
}
