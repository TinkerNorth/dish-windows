// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: qsTr("Home")
    readonly property bool needsLiveTelemetry: true

    readonly property string headerTitle: qsTr("Home")
    readonly property string headerSub: App.streamingSlotCount > 0
        ? qsTr("%n controller streaming", "", App.streamingSlotCount)
        : (bindingModel.count > 0
           ? qsTr("%n active binding", "", bindingModel.count)
           : "")
    readonly property string headerDot: App.streamingSlotCount > 0 ? "success"
                                      : bindingModel.count > 0 ? "primary" : ""

    property var hostShellApi: null
    readonly property var shellStack: StackView.view
    readonly property var shellApi: hostShellApi ? hostShellApi : (shellStack ? shellStack.shellApi : null)

    property string pendingUnbindSlotId: ""
    property string pendingUnbindPadName: ""
    property string pendingUnbindHostLabel: ""

    ListModel { id: bindingModel }

    function syncBindingCards() {
        ++page.featureRevision;
        const raw = App.bindingCards();
        const nextIds = {};
        for (let i = 0; i < raw.length; ++i)
            nextIds[String(raw[i].slotId || "")] = true;

        for (let r = bindingModel.count - 1; r >= 0; --r) {
            if (!nextIds[bindingModel.get(r).slotId])
                bindingModel.remove(r);
        }

        for (let i = 0; i < raw.length; ++i) {
            const d = raw[i];
            const row = {
                slotId: String(d.slotId || ""),
                name: String(d.name || ""),
                boundConnectionId: String(d.boundConnectionId || ""),
                hostKind: String(d.hostKind || "satellite"),
                destinationLabel: String(d.destinationLabel || ""),
                batteryLevel: Number(d.batteryLevel !== undefined ? d.batteryLevel : 255),
                batteryStatus: Number(d.batteryStatus || 0),
                emulateName: String(d.emulateName || ""),
                emulateToken: String(d.emulateToken || ""),
                slotNumber: Number(d.slotNumber || 0),
                maxSlots: Number(d.maxSlots || 16),
                slotFull: Boolean(d.slotFull),
                live: Boolean(d.live),
                gamepadHz: Number(d.gamepadHz || 0),
                gamepadHzLive: Boolean(d.gamepadHzLive),
                motionHz: Number(d.motionHz || 0),
                latencyText: String(d.latencyText || ""),
                statusKey: String(d.statusKey || "waitingPc"),
                fixToken: String(d.fixToken || ""),
                primaryToken: String(d.primaryToken || ""),
                problemCount: Number(d.problemCount || 0),
                directProblemCount: Number(d.directProblemCount || 0),
                pathSupported: Boolean(d.pathSupported),
                usbDirect: Boolean(d.usbDirect),
                bluetooth: Boolean(d.bluetooth),
                registering: Boolean(d.registering)
            };

            if (i >= bindingModel.count || bindingModel.get(i).slotId !== row.slotId) {
                let existing = -1;
                for (let j = i + 1; j < bindingModel.count; ++j) {
                    if (bindingModel.get(j).slotId === row.slotId) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    bindingModel.move(existing, i, 1);
                } else {
                    bindingModel.insert(i, row);
                    continue;
                }
            }
            const cur = bindingModel.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    bindingModel.setProperty(i, k, row[k]);
            }
        }
    }

    Component.onCompleted: page.syncBindingCards()

    Connections {
        target: App
        function onStateChanged() {
            page.syncBindingCards();
            const isActive = page.StackView.view
                             ? page.StackView.status === StackView.Active
                             : page.visible;
            if (isActive && App.pairingActive && !homePairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                homePairDialog.openFor(id, name);
            }
        }
        function onMoonlightHostsChanged() { page.syncBindingCards(); }
        function onForwardedFeaturesChanged() { page.syncBindingCards(); }
        function onLightbarChanged() { page.syncBindingCards(); }
        function onEmulateStateChanged() { ++page.featureRevision; }
        function onSlotRatesChanged() {
            for (let i = 0; i < bindingModel.count; ++i) {
                const row = bindingModel.get(i);
                const rates = App.bindingRates(row.slotId);
                if (rates.gamepadHz !== undefined)
                    bindingModel.set(i, rates);
            }
        }
    }

    Connections {
        target: App.connectionModel
        function onNonLatencyChanged() { page.syncBindingCards(); }
        function onLatencyChanged() {
            for (let i = 0; i < bindingModel.count; ++i) {
                const row = bindingModel.get(i);
                if (row.hostKind === "satellite") {
                    const latency = App.connectionModel.latencyTextFor(row.boundConnectionId);
                    bindingModel.setProperty(i, "latencyText", latency);
                }
            }
        }
    }

    function statusMarkFor(key) {
        if (key === "cantRead" || key === "failed")
            return "error";
        if (key === "needsPairing" || key === "stoppedResponding" || key === "pcFull"
                || key === "layoutGuessed" || key === "problemDirect" || key === "problemMouseOff"
                || key === "problems")
            return "warning";
        if (key === "checking")
            return "connecting";
        if (key === "streaming")
            return "streaming";
        return "muted";
    }

    function statusToneFor(key) {
        if (key === "cantRead" || key === "failed")
            return "error";
        if (key === "needsPairing" || key === "stoppedResponding" || key === "pcFull"
                || key === "layoutGuessed" || key === "problemDirect" || key === "problemMouseOff"
                || key === "problems")
            return "warning";
        if (key === "streaming")
            return "on";
        return "muted";
    }

    function statusLabelFor(row) {
        const key = String(row.statusKey || "");
        if (key === "cantRead")
            return qsTr("Can’t be read");
        if (key === "failed")
            return qsTr("Couldn’t apply");
        if (key === "needsPairing")
            return qsTr("Needs pairing");
        if (key === "stoppedResponding")
            return qsTr("Stopped responding");
        if (key === "pcFull")
            return qsTr("No free slot");
        if (key === "layoutGuessed")
            return qsTr("Layout guessed");
        if (key === "problemDirect") {
            const count = Number(row.directProblemCount || 1);
            return qsTr("%n features need Direct", "", count);
        }
        if (key === "problemMouseOff")
            return qsTr("Mouse control is off");
        if (key === "problems")
            return qsTr("%n problems", "", Number(row.problemCount || 2));
        if (key === "checking")
            return qsTr("Checking…");
        if (key === "waitingController")
            return qsTr("Waiting for controller");
        if (key === "waitingPc")
            return qsTr("Waiting for PC");
        return qsTr("Streaming");
    }

    function emulateDisplayText(row) {
        const openName = String(row.emulateName || "");
        if (openName.length > 0)
            return openName;
        const tok = String(row.emulateToken || "");
        if (tok === "xbox")
            return qsTr("Xbox");
        if (tok === "playstation")
            return qsTr("PlayStation");
        if (tok === "nintendo")
            return qsTr("Nintendo");
        if (tok === "auto")
            return qsTr("Auto");
        return qsTr("Controller");
    }

    function slotDisplayText(row) {
        const maxSlots = Number(row.maxSlots || 16);
        if (Boolean(row.slotFull))
            return qsTr("PC full · %1 of %2").arg(maxSlots).arg(maxSlots);
        const slotNum = Number(row.slotNumber || 0);
        if (Boolean(row.live) && slotNum > 0)
            return qsTr("%1 of %2").arg(slotNum).arg(maxSlots);
        return qsTr("Waiting");
    }

    function slotToneFor(row) {
        if (Boolean(row.slotFull))
            return "warning";
        if (Boolean(row.live) && Number(row.slotNumber || 0) > 0)
            return "on";
        return "muted";
    }

    function ratesDisplayText(row) {
        if (!Boolean(row.live))
            return qsTr("Paused");
        const hz = Number(row.gamepadHz || 0);
        const lat = String(row.latencyText || "");
        const hzPart = hz > 0
            ? (Boolean(row.gamepadHzLive) ? qsTr("%1 Hz").arg(hz) : qsTr("~%1 Hz").arg(hz))
            : "";
        const parts = [];
        if (hzPart.length > 0)
            parts.push(hzPart);
        if (row.motionHz > 0 && row.directions.toPc && row.directions.toPc.includes("motion"))
            parts.push(qsTr("%1 Hz").arg(row.motionHz));
        if (lat.length > 0)
            parts.push(lat);
        return parts.length > 0 ? parts.join(" · ") : qsTr("Live");
    }

    function menuFixTokenFor(row) {
        const fix = String(row.fixToken || "");
        if (fix.length > 0)
            return fix;
        return String(row.primaryToken || "");
    }

    function bindingContextMenu(row) {
        const raw = App.bindingContextMenuItems(page.menuFixTokenFor(row));
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTr("Open");
            else if (id === "pair") label = qsTr("Pair");
            else if (id === "reconnect") label = qsTr("Reconnect");
            else if (id === "switchToDirect") label = qsTr("Switch to Direct");
            else if (id === "allow") label = qsTr("Allow");
            else if (id === "seeWhy") label = qsTr("See why");
            else if (id === "seeAll") label = qsTr("See all");
            else if (id === "bindElsewhere") label = qsTr("Bind elsewhere");
            else if (id === "tryAgain") label = qsTr("Try again");
            else if (id === "editBinding") label = qsTr("Edit binding");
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
        const kind = String(detail.boundHostKind || row.hostKind || "satellite");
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
            hostLabel: String(detail.boundLabel || row.destinationLabel || qsTr("PC"))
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

    function runFixAction(row, token) {
        const connId = String(row.boundConnectionId || "");
        const destLabel = String(row.destinationLabel || "");
        const isMoon = String(row.hostKind || "satellite") === "moonlight";
        if (token === "pair") {
            if (isMoon)
                moonlightPairDialog.openFor(connId, destLabel);
            else
                homePairDialog.openFor(connId, destLabel);
        } else if (token === "reconnect") {
            if (isMoon)
                App.connectMoonlightHost(connId, "");
            else
                App.reconnectConnection(connId);
        } else if (token === "switch" || token === "switchToDirect") {
            App.setSlotPath(row.slotId, "direct");
        } else if (page.shellApi) {
            page.shellApi.openBindingEditor(row.slotId, "");
        }
    }

    function runBindingContextAction(row, actionId) {
        if (actionId === "open" || actionId === "editBinding"
                || actionId === "bindElsewhere" || actionId === "tryAgain"
                || actionId === "allow" || actionId === "seeWhy" || actionId === "seeAll") {
            if (page.shellApi)
                page.shellApi.openBindingEditor(row.slotId, "");
        } else if (actionId === "pair" || actionId === "reconnect" || actionId === "switchToDirect") {
            page.runFixAction(row, actionId);
        } else if (actionId === "unbind") {
            if (Boolean(row.live)) {
                page.pendingUnbindSlotId = row.slotId;
                page.pendingUnbindPadName = row.name;
                page.pendingUnbindHostLabel = row.destinationLabel;
                unbindConfirm.open();
            } else {
                page.unbindSlotWithUndo(row);
            }
        }
    }

    readonly property bool hasBindings: bindingModel.count > 0
    readonly property bool hasControllers: App.unboundControllerCount > 0
    readonly property bool emptyHome: !page.hasBindings && !page.hasControllers && savedGrid.count === 0
    property int featureRevision: 0

    header: Item {
        visible: !page.emptyHome
        implicitHeight: visible ? addBinding.implicitHeight + Tokens.s4 : 0
        Kit.OutlineButton {
            id: addBinding
            anchors.top: parent.top
            anchors.topMargin: Tokens.s4
            anchors.right: parent.right
            anchors.rightMargin: Tokens.pagePadding
            size: Kit.DishButton.Small
            text: qsTr("+ Add a binding")
            onClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
        }
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxGrid, parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        Kit.EmptyCard {
            visible: page.emptyHome
            glyph: "link"
            title: qsTr("No active bindings")
            body: qsTr("Connect a controller to a PC to start playing.")
            actionLabel: qsTr("Add a binding")
            cardHeight: Tokens.bindingCardHeight
            Layout.fillWidth: true
            Layout.maximumWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
            onActionRequested: {
                if (page.shellApi)
                    page.shellApi.openSetupWizard("");
            }
        }

        ColumnLayout {
            visible: page.hasBindings
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Active bindings")
                Layout.fillWidth: true
            }

            Kit.CardGrid {
                id: bindingsGrid
                Layout.fillWidth: true

                Repeater {
                    model: bindingModel

                    delegate: Item {
                        id: bCell
                        readonly property var directions: bCell.live && page.featureRevision >= 0
                                                         ? App.bindingFeatures(bCell.slotId) : ({})
                        required property string slotId
                        required property string name
                        required property string boundConnectionId
                        required property string hostKind
                        required property string destinationLabel
                        required property int batteryLevel
                        required property int batteryStatus
                        required property string emulateName
                        required property string emulateToken
                        required property int slotNumber
                        required property int maxSlots
                        required property bool slotFull
                        required property bool live
                        required property int gamepadHz
                        required property bool gamepadHzLive
                        required property int motionHz
                        required property string latencyText
                        required property string statusKey
                        required property string fixToken
                        required property string primaryToken
                        required property int problemCount
                        required property int directProblemCount

                        width: bCard.width
                        height: bCard.height

                        Kit.BindingCard {
                            id: bCard
                            width: bindingsGrid.width > 0
                                   ? Math.min(Tokens.cardWidth, bindingsGrid.width)
                                   : Tokens.cardWidth
                            controllerName: bCell.name
                            destinationLabel: bCell.destinationLabel
                            batteryLevel: bCell.batteryLevel
                            batteryStatus: bCell.batteryStatus
                            statusMarkToken: page.statusMarkFor(bCell.statusKey)
                            statusTone: page.statusToneFor(bCell.statusKey)
                            statusLabel: page.statusLabelFor(bCell)
                            emulateText: page.emulateDisplayText(bCell)
                            slotText: page.slotDisplayText(bCell)
                            slotTone: page.slotToneFor(bCell)
                            rateLabel: bCell.live && bCell.motionHz > 0 && bCell.directions.toPc
                                       && bCell.directions.toPc.includes("motion")
                                       ? (bCell.gamepadHz > 0 ? qsTr("Input / Motion") : qsTr("Motion"))
                                       : qsTranslate("BindingCard", "Rates")
                            directions: bCell.directions
                            ratesText: page.ratesDisplayText(bCell)
                            ratesMono: bCell.live && bCard.ratesText !== qsTr("Live")
                            ratesTone: bCell.live ? "on" : "muted"
                            contextMenuItemsProvider: function () {
                                return page.bindingContextMenu(bCell);
                            }

                            onOpenRequested: {
                                if (page.shellApi)
                                    page.shellApi.openBindingEditor(bCell.slotId, "");
                            }
                            onEditBindingRequested: {
                                if (page.shellApi)
                                    page.shellApi.openBindingEditor(bCell.slotId, "");
                            }
                            onContextActionTriggered: function (actionId) {
                                page.runBindingContextAction(bCell, actionId);
                            }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            visible: page.hasControllers
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Available controllers")
                Layout.fillWidth: true
            }
            ControllerGrid {
                Layout.fillWidth: true
                shellApi: page.shellApi
                availableOnly: true
            }
        }

        ColumnLayout {
            visible: savedGrid.count > 0
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Available connections")
                Layout.fillWidth: true
            }
            SavedConnectionGrid {
                id: savedGrid
                Layout.fillWidth: true
                shellApi: page.shellApi
                satellitePairing: homePairDialog
                moonlightPairing: moonlightPairDialog
                availableOnly: true
            }
        }
    }

    PairingDialog { id: homePairDialog }
    MoonlightPairDialog { id: moonlightPairDialog }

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
