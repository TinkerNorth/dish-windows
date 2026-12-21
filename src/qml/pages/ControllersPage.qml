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
    readonly property string headerSub: qsTr("%n connected", "", App.slotCount)
                                        + " · " + qsTr("%n bound", "", App.boundSlotCount)
    readonly property string headerDot: App.slotCount > 0 ? "success" : "muted"

    property var hostShellApi: null
    readonly property var shellStack: StackView.view
    readonly property var shellApi: hostShellApi ? hostShellApi : (shellStack ? shellStack.shellApi : null)

    property string pendingUnbindSlotId: ""
    property string pendingUnbindPadName: ""
    property string pendingUnbindHostLabel: ""

    ListModel { id: controllerModel }

    function syncControllerCards() {
        const raw = App.controllerCards();
        const nextIds = {};
        for (let i = 0; i < raw.length; ++i)
            nextIds[String(raw[i].slotId || "")] = true;

        for (let r = controllerModel.count - 1; r >= 0; --r) {
            if (!nextIds[controllerModel.get(r).slotId])
                controllerModel.remove(r);
        }

        for (let i = 0; i < raw.length; ++i) {
            const d = raw[i];
            const row = {
                slotId: String(d.slotId || ""),
                name: String(d.name || ""),
                bluetooth: Boolean(d.bluetooth),
                usbDirect: Boolean(d.usbDirect),
                pathSupported: Boolean(d.pathSupported),
                pathPhase: String(d.pathPhase || "routed"),
                desiredPath: String(d.desiredPath || "standard"),
                claimInProgress: Boolean(d.claimInProgress),
                directFailure: String(d.directFailure || ""),
                waitingForController: Boolean(d.waitingForController),
                bindable: Boolean(d.bindable),
                registering: Boolean(d.registering),
                verifiedModel: Boolean(d.verifiedModel),
                batteryLevel: Number(d.batteryLevel !== undefined ? d.batteryLevel : 255),
                batteryStatus: Number(d.batteryStatus || 0),
                supportsMotion: Boolean(d.supportsMotion),
                supportsTouchpad: Boolean(d.supportsTouchpad),
                supportsRumble: Boolean(d.supportsRumble),
                supportsTriggerEffects: Boolean(d.supportsTriggerEffects),
                supportsLightbar: Boolean(d.supportsLightbar),
                supportsMic: Boolean(d.supportsMic),
                supportsSpeaker: Boolean(d.supportsSpeaker),
                statusKey: String(d.statusKey || "connected"),
                statusFixToken: String(d.statusFixToken || ""),
                bound: Boolean(d.bound),
                boundConnectionId: String(d.boundConnectionId || ""),
                boundLabel: String(d.boundLabel || ""),
                bindingStateToken: String(d.bindingStateToken || "notBound")
            };

            if (i >= controllerModel.count || controllerModel.get(i).slotId !== row.slotId) {
                let existing = -1;
                for (let j = i + 1; j < controllerModel.count; ++j) {
                    if (controllerModel.get(j).slotId === row.slotId) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    controllerModel.move(existing, i, 1);
                } else {
                    controllerModel.insert(i, row);
                    continue;
                }
            }
            const cur = controllerModel.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    controllerModel.setProperty(i, k, row[k]);
            }
        }
    }

    Component.onCompleted: page.syncControllerCards()

    Connections {
        target: App
        function onStateChanged() { page.syncControllerCards(); }
        function onMoonlightHostsChanged() { page.syncControllerCards(); }
        function onForwardedFeaturesChanged() { page.syncControllerCards(); }
        function onLightbarChanged() { page.syncControllerCards(); }
    }

    Connections {
        target: App.connectionModel
        function onNonLatencyChanged() { page.syncControllerCards(); }
    }

    function connectionLabelFor(row) {
        if (Boolean(row.bluetooth))
            return qsTr("Bluetooth");
        if (Boolean(row.pathSupported))
            return Boolean(row.usbDirect) ? qsTr("USB · Direct") : qsTr("USB · Standard");
        return qsTr("USB");
    }

    function statusMarkFor(key) {
        if (key === "cantRead")
            return "error";
        if (key === "needsDirect" || key === "layoutGuessed")
            return "warning";
        if (key === "notConnected")
            return "muted";
        return "ready";
    }

    function statusToneFor(key) {
        if (key === "cantRead")
            return "error";
        if (key === "needsDirect" || key === "layoutGuessed")
            return "warning";
        if (key === "notConnected" || key === "directAvailable")
            return "muted";
        return "on";
    }

    function statusLabelFor(key) {
        if (key === "cantRead")
            return qsTr("Can’t be read");
        if (key === "needsDirect")
            return qsTr("Needs Direct");
        if (key === "layoutGuessed")
            return qsTr("Layout guessed");
        if (key === "directAvailable")
            return qsTr("Direct available");
        if (key === "notConnected")
            return qsTr("Not connected");
        return qsTr("Connected");
    }

    function supportsListFor(row) {
        const items = [];
        if (Boolean(row.supportsMotion))
            items.push({ key: "motion", name: qsTr("Motion"), glyph: "cap-motion" });
        if (Boolean(row.supportsTouchpad))
            items.push({ key: "touchpad", name: qsTr("Touchpad"), glyph: "cap-touchpad" });
        if (Boolean(row.supportsRumble))
            items.push({ key: "rumble", name: qsTr("Rumble"), glyph: "cap-rumble" });
        if (Boolean(row.supportsTriggerEffects))
            items.push({ key: "triggerEffects", name: qsTr("Adaptive triggers"), glyph: "cap-trigger-effects" });
        if (Boolean(row.supportsLightbar))
            items.push({ key: "lightbar", name: qsTr("Light bar"), glyph: "cap-lightbar" });
        if (Boolean(row.supportsMic))
            items.push({ key: "mic", name: qsTr("Microphone"), glyph: "cap-mic" });
        if (Boolean(row.supportsSpeaker))
            items.push({ key: "speaker", name: qsTr("Speaker"), glyph: "cap-speaker" });
        return items;
    }

    function bindingPrefixFor(token) {
        if (token === "streaming")
            return qsTr("Streaming");
        if (token === "waiting")
            return qsTr("Waiting");
        if (token === "checking")
            return qsTr("Checking…");
        return qsTr("Not bound");
    }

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

    function controllerContextMenu(row) {
        const connected = !Boolean(row.waitingForController);
        const raw = App.controllerContextMenuItems(
            connected, Boolean(row.bound), Boolean(row.bindable), Boolean(row.registering),
            Boolean(row.pathSupported) && !Boolean(row.bluetooth),
            String(row.desiredPath || "standard") === "direct",
            Boolean(row.claimInProgress));
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTr("Open");
            else if (id === "switchToDirect") label = qsTr("Switch to Direct");
            else if (id === "bind") label = qsTr("Bind");
            else if (id === "openBinding") label = qsTr("Open binding");
            else if (id === "unbind") label = qsTr("Unbind");
            if (label.length > 0) {
                out.push({ id: id, label: label, group: Number(raw[i].group || 0),
                           destructive: Boolean(raw[i].destructive) });
            }
        }
        return out;
    }

    function unbindSlotWithUndo(row) {
        const detail = App.slotDetail(row.slotId);
        const connId = String(detail.boundConnectionId || row.boundConnectionId || "");
        const kind = String(detail.boundHostKind || "satellite");
        const savedType = kind === "moonlight"
                          ? App.moonlightBindingType(row.slotId)
                          : App.emulateCurrentTypeForHost(connId, row.slotId);
        const tpStr = String(detail.touchpadMode || "pad");
        const tpMode = tpStr === "off" ? 0 : tpStr === "mouse" ? 2 : 1;
        const snap = {
            slotId: row.slotId,
            connId: connId,
            type: savedType,
            path: String(detail.desiredPath || "standard"),
            motion: Boolean(detail.motionOn),
            rumble: Boolean(detail.rumbleOn),
            touchpadMode: tpMode,
            mic: Boolean(detail.micOn),
            speaker: Boolean(detail.speakerOn),
            padName: String(detail.name || row.name || ""),
            hostLabel: String(detail.boundLabel || row.boundLabel || qsTr("PC"))
        };
        App.unbindSlot(row.slotId);
        if (page.shellApi && snap.connId.length > 0) {
            const msg = qsTr("Unbound %1 from %2.").arg(snap.padName).arg(snap.hostLabel);
            page.shellApi.toast(msg, "success", qsTr("Undo"), function () {
                const live = App.resolveLiveSlotId(snap.slotId) || snap.slotId;
                App.applyBinding(live, snap.connId, snap.type, snap.path, snap.motion,
                                 snap.rumble, snap.touchpadMode, snap.mic, snap.speaker);
            });
        }
    }

    function runControllerContextAction(row, actionId) {
        if (actionId === "open") {
            if (page.shellApi)
                page.shellApi.openControllerDetail(row.slotId, row.name);
        } else if (actionId === "bind" || actionId === "openBinding") {
            if (page.shellApi)
                page.shellApi.openBindingEditor(row.slotId, "");
        } else if (actionId === "switchToDirect") {
            App.setSlotPath(row.slotId, "direct");
        } else if (actionId === "unbind") {
            if (String(row.bindingStateToken || "") === "streaming") {
                page.pendingUnbindSlotId = row.slotId;
                page.pendingUnbindPadName = row.name;
                page.pendingUnbindHostLabel = row.boundLabel;
                unbindConfirm.open();
            } else {
                page.unbindSlotWithUndo(row);
            }
        }
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxGrid, parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        // C0 empty state when 0 controllers connected
        ColumnLayout {
            visible: controllerModel.count === 0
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
            visible: controllerModel.count > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            Repeater {
                id: directOffers
                model: App.slotModel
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
                    onUseDirectRequested: App.setSlotPath(directCard.slotId, "direct")
                    onStopReadingRequested: App.setSlotPath(directCard.slotId, "standard")
                }
            }
        }

        // Hardware & capabilities ControllerCard grid (340 x 218 px at 1.0x)
        ColumnLayout {
            visible: controllerModel.count > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Connected") }
                Item { Layout.fillWidth: true }
                Kit.LiveStat { text: qsTr("%n connected", "", controllerModel.count) }
            }

            Kit.CardGrid {
                id: controllersGrid
                Layout.fillWidth: true

                Repeater {
                    model: controllerModel

                    delegate: Item {
                        id: cCell
                        required property string slotId
                        required property string name
                        required property bool bluetooth
                        required property bool usbDirect
                        required property bool pathSupported
                        required property string pathPhase
                        required property string desiredPath
                        required property bool claimInProgress
                        required property string directFailure
                        required property bool waitingForController
                        required property bool bindable
                        required property bool registering
                        required property bool verifiedModel
                        required property int batteryLevel
                        required property int batteryStatus
                        required property bool supportsMotion
                        required property bool supportsTouchpad
                        required property bool supportsRumble
                        required property bool supportsTriggerEffects
                        required property bool supportsLightbar
                        required property bool supportsMic
                        required property bool supportsSpeaker
                        required property string statusKey
                        required property string statusFixToken
                        required property bool bound
                        required property string boundConnectionId
                        required property string boundLabel
                        required property string bindingStateToken

                        width: cCard.width
                        height: cCard.height

                        Kit.ControllerCard {
                            id: cCard
                            width: controllersGrid.width > 0
                                   ? Math.min(Tokens.cardWidth, controllersGrid.width)
                                   : Tokens.cardWidth
                            name: cCell.name
                            connectionText: page.connectionLabelFor(cCell)
                            batteryLevel: cCell.batteryLevel
                            batteryStatus: cCell.batteryStatus
                            statusMarkToken: page.statusMarkFor(cCell.statusKey)
                            statusTone: page.statusToneFor(cCell.statusKey)
                            statusLabel: page.statusLabelFor(cCell.statusKey)
                            fixLabel: cCell.statusFixToken === "switch" ? qsTr("Switch") : ""
                            supportItems: page.supportsListFor(cCell)
                            bindingPrefix: page.bindingPrefixFor(cCell.bindingStateToken)
                            bindingDestination: cCell.bound ? cCell.boundLabel : ""
                            bindingLive: cCell.bindingStateToken === "streaming"
                            bindingTone: cCell.bindingStateToken === "streaming" ? "on" : "muted"
                            actionLabel: cCell.bound
                                         ? qsTr("Open binding")
                                         : (cCell.bindable && !cCell.waitingForController && !cCell.registering
                                            ? qsTr("Bind") : "")
                            actionEmphasized: !cCell.bound && cCell.bindable && !cCell.waitingForController
                            contextMenuItemsProvider: function () {
                                return page.controllerContextMenu(cCell);
                            }

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openControllerDetail(cCell.slotId, cCell.name);
                            }
                            onFixActionRequested: {
                                if (cCell.statusFixToken === "switch")
                                    App.setSlotPath(cCell.slotId, "direct");
                            }
                            onActionRequested: {
                                if (page.shellApi)
                                    page.shellApi.openBindingEditor(cCell.slotId, "");
                            }
                            onContextActionTriggered: function (actionId) {
                                page.runControllerContextAction(cCell, actionId);
                            }
                        }
                    }
                }
            }
        }
    }

    Kit.ConfirmDialog {
        id: unbindConfirm
        eyebrow: qsTr("Unbind")
        heading: qsTr("Unbind %1 while streaming?").arg(page.pendingUnbindPadName)
        bodyText: qsTr("The controller will stop sending input to %1 immediately.")
            .arg(page.pendingUnbindHostLabel.length > 0 ? page.pendingUnbindHostLabel : qsTr("this PC"))
        acceptText: qsTr("Unbind")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            const targetId = page.pendingUnbindSlotId;
            unbindConfirm.close();
            if (targetId.length > 0)
                App.unbindSlot(targetId);
        }
    }
}
