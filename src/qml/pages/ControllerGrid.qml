// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome
import "../kit" as Kit

Kit.CardGrid {
    id: page
    required property var shellApi
    property bool availableOnly: false

    property string pendingUnbindSlotId: ""
    property string pendingUnbindPadName: ""
    property string pendingUnbindHostLabel: ""

    ListModel { id: controllerModel }

    function syncControllerCards() {
        const raw = App.controllers.controllerCards();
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
        target: App.controllers
        function onStateChanged() { page.syncControllerCards(); }
        function onForwardedFeaturesChanged() { page.syncControllerCards(); }
        function onLightbarChanged() { page.syncControllerCards(); }
    }
    Connections { target: App.connections; function onMoonlightHostsChanged() { page.syncControllerCards(); } }

    Connections {
        target: App.connections.connectionModel
        function onNonLatencyChanged() { page.syncControllerCards(); }
    }

    function connectionLabelFor(row) {
        if (Boolean(row.bluetooth))
            return qsTranslate("ControllersPage", "Bluetooth");
        if (Boolean(row.pathSupported))
            return Boolean(row.usbDirect) ? qsTranslate("ControllersPage", "USB · Direct") : qsTranslate("ControllersPage", "USB · Standard");
        return qsTranslate("ControllersPage", "USB");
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
            return qsTranslate("ControllersPage", "Can’t be read");
        if (key === "needsDirect")
            return qsTranslate("ControllersPage", "Needs Direct");
        if (key === "layoutGuessed")
            return qsTranslate("ControllersPage", "Layout guessed");
        if (key === "directAvailable")
            return qsTranslate("ControllersPage", "Direct available");
        if (key === "notConnected")
            return qsTranslate("ControllersPage", "Not connected");
        return qsTranslate("ControllersPage", "Connected");
    }

    function supportsListFor(row) {
        const items = [];
        if (Boolean(row.supportsMotion))
            items.push({ key: "motion", name: qsTranslate("ControllersPage", "Motion"), glyph: "cap-motion" });
        if (Boolean(row.supportsTouchpad))
            items.push({ key: "touchpad", name: qsTranslate("ControllersPage", "Touchpad"), glyph: "cap-touchpad" });
        if (Boolean(row.supportsRumble))
            items.push({ key: "rumble", name: qsTranslate("ControllersPage", "Rumble"), glyph: "cap-rumble" });
        if (Boolean(row.supportsTriggerEffects))
            items.push({ key: "triggerEffects", name: qsTranslate("ControllersPage", "Adaptive triggers"), glyph: "cap-trigger-effects" });
        if (Boolean(row.supportsLightbar))
            items.push({ key: "lightbar", name: qsTranslate("ControllersPage", "Light bar"), glyph: "cap-lightbar" });
        if (Boolean(row.supportsMic))
            items.push({ key: "mic", name: qsTranslate("ControllersPage", "Microphone"), glyph: "cap-mic" });
        if (Boolean(row.supportsSpeaker))
            items.push({ key: "speaker", name: qsTranslate("ControllersPage", "Speaker"), glyph: "cap-speaker" });
        return items;
    }

    function bindingPrefixFor(token) {
        if (token === "streaming")
            return qsTranslate("ControllersPage", "Streaming");
        if (token === "waiting")
            return qsTranslate("ControllersPage", "Waiting");
        if (token === "checking")
            return qsTranslate("ControllersPage", "Checking…");
        return qsTranslate("ControllersPage", "Not bound");
    }

    function controllerContextMenu(row) {
        const connected = !Boolean(row.waitingForController);
        const raw = App.controllers.controllerContextMenuItems(
            connected, Boolean(row.bound), Boolean(row.bindable), Boolean(row.registering),
            Boolean(row.pathSupported) && !Boolean(row.bluetooth),
            String(row.desiredPath || "standard") === "direct",
            Boolean(row.claimInProgress));
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTranslate("ControllersPage", "Open");
            else if (id === "switchToDirect") label = qsTranslate("ControllersPage", "Switch to Direct");
            else if (id === "bind") label = qsTranslate("ControllersPage", "Bind");
            else if (id === "openBinding") label = qsTranslate("ControllersPage", "Open binding");
            else if (id === "unbind") label = qsTranslate("ControllersPage", "Unbind");
            if (label.length > 0) {
                out.push({ id: id, label: label, group: Number(raw[i].group || 0),
                           destructive: Boolean(raw[i].destructive) });
            }
        }
        return out;
    }

    function unbindSlotWithUndo(row) {
        const detail = App.controllers.slotDetail(row.slotId);
        const connId = String(detail.boundConnectionId || row.boundConnectionId || "");
        const kind = String(detail.boundHostKind || "satellite");
        const savedType = kind === "moonlight"
                          ? App.setup.moonlightBindingType(row.slotId)
                          : App.setup.emulateCurrentTypeForHost(connId, row.slotId);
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
            hostLabel: String(detail.boundLabel || row.boundLabel || qsTranslate("ControllersPage", "PC"))
        };
        App.controllers.unbindSlot(row.slotId);
        if (page.shellApi && snap.connId.length > 0) {
            const msg = qsTranslate("ControllersPage", "Unbound %1 from %2.").arg(snap.padName).arg(snap.hostLabel);
            page.shellApi.toast(msg, "success", qsTranslate("ControllersPage", "Undo"), function () {
                const live = App.controllers.resolveLiveSlotId(snap.slotId) || snap.slotId;
                App.apply.applyBinding(live, snap.connId, snap.type, snap.path, snap.motion,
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
            App.controllers.setSlotPath(row.slotId, "direct");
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

    Kit.ConfirmDialog {
        id: unbindConfirm
        eyebrow: qsTranslate("ControllersPage", "Unbind")
        heading: qsTranslate("ControllersPage", "Unbind %1 while streaming?").arg(page.pendingUnbindPadName)
        bodyText: qsTranslate("ControllersPage", "The controller will stop sending input to %1 immediately.")
            .arg(page.pendingUnbindHostLabel.length > 0 ? page.pendingUnbindHostLabel : qsTranslate("ControllersPage", "this PC"))
        acceptText: qsTranslate("ControllersPage", "Unbind")
        rejectText: qsTranslate("ControllersPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            const targetId = page.pendingUnbindSlotId;
            unbindConfirm.close();
            if (targetId.length > 0)
                App.controllers.unbindSlot(targetId);
        }
    }

    Repeater {
        model: controllerModel

        delegate: Item {
            id: cCell
            visible: !page.availableOnly || (!cCell.bound && cCell.bindable && !cCell.waitingForController)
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
                width: page.width > 0
                       ? Math.min(Tokens.cardWidth, page.width)
                       : Tokens.cardWidth
                name: cCell.name
                connectionText: page.connectionLabelFor(cCell)
                batteryLevel: cCell.batteryLevel
                batteryStatus: cCell.batteryStatus
                statusMarkToken: page.statusMarkFor(cCell.statusKey)
                statusTone: page.statusToneFor(cCell.statusKey)
                statusLabel: page.statusLabelFor(cCell.statusKey)
                fixLabel: cCell.statusFixToken === "switch" ? qsTranslate("ControllersPage", "Switch") : ""
                supportItems: page.supportsListFor(cCell)
                bindingPrefix: page.bindingPrefixFor(cCell.bindingStateToken)
                bindingDestination: cCell.bound ? cCell.boundLabel : ""
                bindingLive: cCell.bindingStateToken === "streaming"
                bindingTone: cCell.bindingStateToken === "streaming" ? "on" : "muted"
                actionLabel: cCell.bound
                             ? qsTranslate("ControllersPage", "Open binding")
                             : (cCell.bindable && !cCell.waitingForController && !cCell.registering
                                ? qsTranslate("ControllersPage", "Bind") : "")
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
                        App.controllers.setSlotPath(cCell.slotId, "direct");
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
