// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ControllerPage — Dish 1.0 D-88 immediate-apply hardware detail page.
// Owns everything belonging to the physical controller: Binding hand-off card
// into EditBindingPage, immediate Input path (Standard | Direct), per-controller
// immediate feature switches (Trackpad/Touchpad, Motion, Rumble, Light bar,
// Microphone, Speaker & haptics), hardware capabilities summary, and hardware
// tuning/bench tools. Zero Draft footer and zero leave guard.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    objectName: "controllerPage"
    title: page.controllerName

    property string slotId: ""
    property int revision: 0

    readonly property string resolvedSlotId: {
        void page.revision;
        return App.controllers.resolveLiveSlotId(page.slotId);
    }
    readonly property string effectiveSlotId: page.resolvedSlotId.length > 0
                                            ? page.resolvedSlotId
                                            : page.slotId
    readonly property var detail: page.revision >= 0 ? App.controllers.slotDetail(page.effectiveSlotId) : ({})
    readonly property bool isGone: !page.detail || String(page.detail.slotId || "").length === 0
    readonly property bool isBindable: !page.isGone && Boolean(page.detail.bindable)
    readonly property bool isBound: !page.isGone && Boolean(page.detail.bound)
    readonly property bool isLive: !page.isGone && Boolean(page.detail.boundLive)
    readonly property string controllerName: String(page.detail.name || qsTr("Controller"))
    readonly property string steamTrackpads: String(page.detail.steamTrackpads || "none")

    readonly property string headerTitle: page.controllerName
    readonly property string headerSub: {
        if (page.isGone)
            return qsTr("Disconnected");
        const transport = page.detail.bluetooth ? qsTr("Bluetooth") : qsTr("USB");
        if (page.detail.pathSupported && !page.detail.bluetooth) {
            const pathWord = page.detail.usbDirect ? qsTr("Direct") : qsTr("Standard");
            return qsTr("%1 · %2").arg(transport).arg(pathWord);
        }
        return transport;
    }
    readonly property string headerDot: page.isGone ? "muted"
                                      : page.isLive ? "success"
                                      : page.isBound ? "warning"
                                      : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    // Family-accurate trackpad/touchpad options (D-70)
    readonly property var steamPickTokens: page.detail.trackpadPickChoices || []
    readonly property var steamPickLabels: {
        const out = [];
        for (let i = 0; i < page.steamPickTokens.length; ++i)
            out.push(page.trackpadLabel(page.steamPickTokens[i]));
        return out;
    }
    readonly property var psTouchpadTokens: ["off", "pad", "mouse"]
    readonly property var psTouchpadLabels: [qsTr("Off"), qsTr("Touchpad"), qsTr("Mouse")]
    readonly property var lightbarLabels: [qsTr("Follow game"), qsTr("Off")]

    readonly property var hardwareCapabilities: {
        void page.revision;
        if (page.isGone)
            return [];
        const items = [];
        if (Boolean(page.detail.hasMotion))
            items.push({ name: qsTr("Motion"), glyph: "cap-motion" });
        if (Boolean(page.detail.hasTouchpad))
            items.push({ name: qsTr("Touchpad"), glyph: "cap-touchpad" });
        if (Boolean(page.detail.hasRumble) || Boolean(page.detail.hasTriggerRumble)
                || Boolean(page.detail.hasHapticAudio))
            items.push({ name: qsTr("Rumble"), glyph: "cap-rumble" });
        if (Boolean(page.detail.hasTriggerEffects))
            items.push({ name: qsTr("Adaptive triggers"), glyph: "cap-trigger-effects" });
        if (Boolean(page.detail.hasLightbar))
            items.push({ name: qsTr("Light bar"), glyph: "cap-lightbar" });
        if (!Boolean(page.detail.bluetooth) && Boolean(page.detail.hasMic))
            items.push({ name: qsTr("Microphone"), glyph: "cap-mic" });
        if (!Boolean(page.detail.bluetooth) && Boolean(page.detail.hasSpeaker))
            items.push({ name: qsTr("Speaker"), glyph: "cap-speaker" });
        return items;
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

    function syncLiveSlotId() {
        const nextId = App.controllers.resolveLiveSlotId(page.slotId);
        if (nextId.length > 0 && nextId !== page.slotId)
            page.slotId = nextId;
        page.revision += 1;
    }

    Component.onCompleted: page.syncLiveSlotId()

    Connections {
        target: App.controllers
        function onStateChanged() { page.syncLiveSlotId(); }
        function onForwardedFeaturesChanged() { page.revision += 1; }
        function onLightbarChanged() { page.revision += 1; }
    }
    Connections { target: App.connections; function onMoonlightHostsChanged() { page.revision += 1; } }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : Tokens.contentMaxReading)
        spacing: Tokens.sectionGap

        // Gone / Disconnected State
        Kit.Card {
            visible: page.isGone
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.StatusDot { token: "muted" }

                    Label {
                        text: qsTr("This controller is not connected right now.")
                        font.pixelSize: Tokens.textBody
                        font.weight: Font.DemiBold
                        color: Theme.onSurface
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                Label {
                    text: qsTr("Plug it back in or reconnect over Bluetooth to adjust its hardware settings and tuning.")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.mutedStrong
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }

        // Identity + Top Binding Hand-off Card
        Kit.Card {
            visible: !page.isGone
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s5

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
                        Layout.minimumWidth: 0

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
                                level: Number(page.detail.batteryLevel !== undefined
                                              ? page.detail.batteryLevel : 255)
                                status: Number(page.detail.batteryStatus || 0)
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.bandBorderWidth
                    color: Theme.outlineSubtle
                }

                // Top Binding row: Streaming · <Destination> + Open binding ›, OR Not bound + Bind
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.StatusDot {
                        token: page.isLive ? "success"
                             : page.isBound ? "warning"
                             : "muted"
                        Layout.alignment: Qt.AlignVCenter
                    }

                    ColumnLayout {
                        spacing: Tokens.s1
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0

                        Label {
                            text: page.isBound
                                  ? (page.isLive ? qsTr("Streaming · %1") : qsTr("Waiting · %1"))
                                        .arg(String(page.detail.boundLabel || qsTr("PC")))
                                  : (Boolean(page.detail.waitingForController)
                                     ? qsTr("Receiver waiting for controller")
                                     : qsTr("Not bound"))
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: page.isLive ? Theme.success : Theme.onSurface
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        Label {
                            objectName: "bindingNote"
                            visible: page.isBound && text.length > 0
                            text: page.detail.savedForXboxController
                                  ? qsTr("Saved for Xbox controller %1, not for this controller").arg(page.detail.savedForXboxController)
                                  : String(page.detail.savedBindingNote || (page.detail.emulateName ? qsTr("Emulated as %1").arg(String(page.detail.emulateName)) : ""))
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    Kit.OutlineButton {
                        visible: page.isBound
                        text: qsTr("Open binding ›")
                        size: Kit.DishButton.Small
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: {
                            if (page.shellApi)
                                page.shellApi.openBindingEditor(page.effectiveSlotId, "");
                        }
                    }

                    Kit.KitButton {
                        visible: !page.isBound && page.isBindable && !Boolean(page.detail.waitingForController)
                        text: qsTr("Bind")
                        size: Kit.DishButton.Small
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: {
                            if (page.shellApi)
                                page.shellApi.openBindingEditor(page.effectiveSlotId, "");
                        }
                    }
                }
            }
        }

        // Input path (Standard | Direct — immediate apply)
        Kit.Card {
            visible: !page.isGone && Boolean(page.detail.pathSupported) && !Boolean(page.detail.bluetooth)
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s4

                GridLayout {
                    Layout.fillWidth: true
                    columns: bodyColumn.width < Tokens.floatingBarMaxWidth ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    ColumnLayout {
                        spacing: Tokens.s1
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Input path")
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                        }
                        Label {
                            text: page.isBindable
                                  ? qsTr("Standard uses Windows’ controller layer; Direct claims USB for full native features.")
                                  : qsTr("Switch the wireless receiver between Standard and Direct input paths.")
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    RowLayout {
                        spacing: Tokens.s3
                        Layout.alignment: Qt.AlignVCenter

                        Kit.SegmentedControl {
                            small: true
                            options: [qsTr("Standard"), qsTr("Direct")]
                            value: (Boolean(page.detail.usbDirect)
                                    || String(page.detail.desiredPath) === "direct")
                                   ? qsTr("Direct") : qsTr("Standard")
                            onPicked: function (option) {
                                const chosen = option === qsTr("Direct") ? "direct" : "standard";
                                App.controllers.setSlotPath(page.effectiveSlotId, chosen);
                                page.revision += 1;
                            }
                        }

                        Kit.DishButton {
                            visible: page.isBindable
                                     && (Boolean(page.detail.usbDirect)
                                         || String(page.detail.desiredPath) === "direct")
                            text: qsTr("Not responding?")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: {
                                if (page.shellApi) {
                                    page.shellApi.pushDetail("pages/InputInspectorPage.qml",
                                                             qsTr("Controller inspector"),
                                                             { slotId: page.effectiveSlotId,
                                                               slotName: page.controllerName });
                                }
                            }
                        }
                    }
                }

                Kit.Callout {
                    visible: !Boolean(page.detail.verifiedModel) && Boolean(page.detail.usbDirect)
                    tone: Kit.Callout.Warning
                    text: qsTr("Direct layout for this controller model is guessed rather than verified. Switch back to Standard if buttons or sticks look wrong.")
                    Layout.fillWidth: true
                }
            }
        }

        // Per-controller features (100% immediate apply)
        ColumnLayout {
            visible: !page.isGone
                     && (page.steamTrackpads !== "none"
                         || Boolean(page.detail.hasTouchpad)
                         || Boolean(page.detail.hasMotion)
                         || Boolean(page.detail.hasRumble)
                         || Boolean(page.detail.hasLightbar)
                         || Boolean(page.detail.hasMic)
                         || Boolean(page.detail.hasSpeaker))
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Controller features") }

            // Family-accurate Trackpad / Touchpad Routing
            Kit.Card {
                visible: page.steamTrackpads !== "none"
                         || (Boolean(page.detail.hasTouchpad) && page.isBound)
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    Label {
                        text: page.steamTrackpads === "2015"
                              ? qsTr("Right trackpad mode (Steam Controller 2015)")
                              : page.steamTrackpads === "2026"
                                ? qsTr("Trackpad mode (Steam Controller 2026)")
                                : qsTr("Touchpad routing")
                        font.pixelSize: Tokens.textBody
                        font.weight: Font.DemiBold
                        color: Theme.onSurface
                        Layout.fillWidth: true
                    }

                    Kit.SegmentedControl {
                        visible: page.steamTrackpads !== "none" && page.steamPickLabels.length > 0
                        options: page.steamPickLabels
                        value: page.trackpadLabel(String(page.detail.trackpadPick || "off"))
                        enabled: App.controllers.touchpadForwardingEnabled
                        onPicked: function (option) {
                            const idx = page.steamPickLabels.indexOf(option);
                            if (idx >= 0 && idx < page.steamPickTokens.length) {
                                App.controllers.setTrackpadPick(page.effectiveSlotId, page.steamPickTokens[idx]);
                                page.revision += 1;
                            }
                        }
                    }

                    Kit.SegmentedControl {
                        visible: page.steamTrackpads === "none" && Boolean(page.detail.hasTouchpad)
                        options: page.psTouchpadLabels
                        value: {
                            const idx = page.psTouchpadTokens.indexOf(
                                String(page.detail.touchpadMode || "pad"));
                            return page.psTouchpadLabels[idx >= 0 ? idx : 1];
                        }
                        enabled: App.controllers.touchpadForwardingEnabled && page.isBound
                        onPicked: function (option) {
                            const idx = page.psTouchpadLabels.indexOf(option);
                            if (idx >= 0 && page.isBound) {
                                App.controllers.setTouchpadMode(String(page.detail.boundConnectionId || ""),
                                                    page.psTouchpadTokens[idx]);
                                page.revision += 1;
                            }
                        }
                    }

                    Kit.Callout {
                        visible: !App.controllers.touchpadForwardingEnabled
                        tone: Kit.Callout.Info
                        text: qsTr("Off in Settings (Touchpad forwarding disabled).")
                        Layout.fillWidth: true

                        Kit.DishButton {
                            text: qsTr("Settings")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: {
                                if (page.shellApi)
                                    page.shellApi.selectDestination(3);
                            }
                        }
                    }
                }
            }

            // Immediate Feature Switches (Motion, Rumble, Light bar, Mic, Speaker)
            Kit.Card {
                visible: Boolean(page.detail.hasMotion)
                         || Boolean(page.detail.hasRumble)
                         || Boolean(page.detail.hasLightbar)
                         || Boolean(page.detail.hasMic)
                         || Boolean(page.detail.hasSpeaker)
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s5

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasMotion)
                        label: qsTr("Motion (gyro & accelerometer)")
                        description: App.controllers.motionForwardingEnabled
                            ? qsTr("Forward gyro and accelerometer samples from this controller.")
                            : qsTr("Off in Settings › Forwarded features.")
                        enabled: App.controllers.motionForwardingEnabled
                        checked: Boolean(page.detail.motionOn)
                        onToggled: function (checked) {
                            App.controllers.setMotionEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasRumble)
                        label: qsTr("Rumble")
                        description: App.controllers.rumbleForwardingEnabled
                            ? qsTr("Drive vibration motors on this controller from game feedback.")
                            : qsTr("Off in Settings › Forwarded features.")
                        enabled: App.controllers.rumbleForwardingEnabled
                        checked: Boolean(page.detail.rumbleOn)
                        onToggled: function (checked) {
                            App.controllers.setRumbleEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    // Per-controller Light bar (Follow game / Off), combined with global setting
                    GridLayout {
                        visible: Boolean(page.detail.hasLightbar)
                        Layout.fillWidth: true
                        columns: bodyColumn.width < Tokens.floatingBarMaxWidth ? 1 : 2
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s3

                        ColumnLayout {
                            spacing: Tokens.s1
                            Layout.fillWidth: true

                            Label {
                                text: qsTr("Light bar")
                                font.pixelSize: Tokens.textBody
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                            }
                            Label {
                                text: App.controllers.lightbarFollowGame
                                    ? qsTr("Match this controller’s light bar colour to game lighting effects.")
                                    : qsTr("Off in Settings › Forwarded features.")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.mutedStrong
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }

                        Kit.SegmentedControl {
                            small: true
                            enabled: App.controllers.lightbarFollowGame
                            options: page.lightbarLabels
                            value: Boolean(page.detail.lightbarOn)
                                   ? page.lightbarLabels[0] : page.lightbarLabels[1]
                            Layout.alignment: Qt.AlignVCenter
                            onPicked: function (option) {
                                App.controllers.setLightbarEnabled(page.effectiveSlotId,
                                                       option === page.lightbarLabels[0]);
                                page.revision += 1;
                            }
                        }
                    }

                    RowLayout {
                        visible: Boolean(page.detail.hasMic)
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Microphone")
                            description: qsTr("Stream this controller’s built-in or headset microphone to the PC.")
                            checked: Boolean(page.detail.micOn)
                            onToggled: function (checked) {
                                App.controllers.setMicEnabled(page.effectiveSlotId, checked);
                                page.revision += 1;
                            }
                        }

                        Kit.DishButton {
                            visible: Boolean(page.detail.micArmed)
                            text: Boolean(page.detail.micMuted) ? qsTr("Unmute") : qsTr("Mute")
                            variant: Boolean(page.detail.micMuted)
                                     ? Kit.DishButton.Primary : Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: App.controllers.toggleSlotMicMute(page.effectiveSlotId)
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasSpeaker)
                        label: qsTr("Speaker & haptics")
                        description: qsTr("Play game audio and HD haptics through this controller’s speaker or headset jack.")
                        checked: Boolean(page.detail.speakerOn)
                        onToggled: function (checked) {
                            App.controllers.setSpeakerEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.Callout {
                        visible: (!App.controllers.motionForwardingEnabled && Boolean(page.detail.hasMotion))
                                 || (!App.controllers.rumbleForwardingEnabled && Boolean(page.detail.hasRumble))
                                 || (!App.controllers.lightbarFollowGame && Boolean(page.detail.hasLightbar))
                        tone: Kit.Callout.Info
                        text: qsTr("Some features are off globally in Settings › Forwarded features.")
                        Layout.fillWidth: true

                        Kit.DishButton {
                            text: qsTr("Open Settings")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: {
                                if (page.shellApi)
                                    page.shellApi.selectDestination(3);
                            }
                        }
                    }
                }
            }
        }

        // Hardware capabilities summary
        ColumnLayout {
            visible: !page.isGone
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Hardware capabilities") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    Flow {
                        visible: page.hardwareCapabilities.length > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Repeater {
                            model: page.hardwareCapabilities

                            delegate: Rectangle {
                                id: hwCapBadge
                                required property var modelData

                                radius: Tokens.radiusChip
                                color: Theme.surfaceDim
                                border.width: Theme.bandBorderWidth
                                border.color: Theme.outline
                                implicitWidth: hwCapRow.implicitWidth + Tokens.s6
                                implicitHeight: hwCapRow.implicitHeight + Tokens.s3

                                Row {
                                    id: hwCapRow
                                    anchors.centerIn: parent
                                    spacing: Tokens.s2

                                    Kit.BrandGlyph {
                                        glyph: String(hwCapBadge.modelData.glyph || "")
                                        width: Tokens.glyphSm
                                        height: Tokens.glyphSm
                                        anchors.verticalCenter: parent.verticalCenter
                                        useCustomTint: true
                                        tintColor: Theme.muted
                                    }

                                    Text {
                                        text: String(hwCapBadge.modelData.name || "")
                                        font.pixelSize: Tokens.textDetail
                                        color: Theme.onSurface
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                            }
                        }
                    }

                    Label {
                        visible: page.hardwareCapabilities.length === 0
                        text: qsTr("Sticks & buttons")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.muted
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // Tuning & hardware tools
        ColumnLayout {
            visible: !page.isGone
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Tuning & hardware tools") }

            Kit.RowButton {
                Layout.fillWidth: true
                title: qsTr("Dead zones")
                subtitle: qsTr("Adjust stick and trigger dead zones for this controller.")
                onClicked: {
                    if (page.shellApi)
                        page.shellApi.pushDetail("pages/DeadzoneSettingsPage.qml",
                                                 qsTr("Dead zones"), {});
                }
            }

            Kit.RowButton {
                Layout.fillWidth: true
                visible: Boolean(page.detail.remappable)
                title: qsTr("Check buttons")
                subtitle: qsTr("Reassign buttons, sticks, and triggers for raw joystick devices.")
                onClicked: {
                    if (page.shellApi) {
                        page.shellApi.pushDetail("pages/ControlsRemapPage.qml",
                                                 qsTr("Configure controls"),
                                                 { slotId: page.effectiveSlotId,
                                                   slotName: page.controllerName });
                    }
                }
            }

            Kit.RowButton {
                Layout.fillWidth: true
                title: qsTr("Input inspector & hardware bench")
                subtitle: qsTr("Verify live inputs and test rumble, light bar, triggers, and audio.")
                onClicked: {
                    if (page.shellApi) {
                        page.shellApi.pushDetail("pages/InputInspectorPage.qml",
                                                 qsTr("Input inspector"),
                                                 { slotId: page.effectiveSlotId,
                                                   slotName: page.controllerName });
                    }
                }
            }
        }
    }
}
