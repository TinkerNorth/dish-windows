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
    readonly property string headerAddBinding: page.emptyHome ? "" : qsTr("+ Add a binding")
    readonly property string headerSub: App.controllers.streamingSlotCount > 0
        ? qsTr("%n controller streaming", "", App.controllers.streamingSlotCount)
        : (bindingModel.count > 0
           ? qsTr("%n active binding", "", bindingModel.count)
           : "")
    readonly property string headerDot: App.controllers.streamingSlotCount > 0 ? "success"
                                      : bindingModel.count > 0 ? "primary" : ""

    property var hostShellApi: null
    readonly property var shellStack: StackView.view
    readonly property var shellApi: hostShellApi ? hostShellApi : (shellStack ? shellStack.shellApi : null)

    property string pendingUnbindSlotId: ""
    property string pendingUnbindPadName: ""
    property string pendingUnbindHostLabel: ""
    property string pendingCloseCastPcId: ""
    property string pendingCloseCastAppId: ""
    property string pendingCloseCastAppName: ""

    function handleGamepadBack() {
        if (homeDestinationSheet.visible) {
            homeDestinationSheet.close();
            return true;
        }
        if (homeMultiStreamJoinDialog.visible) {
            homeMultiStreamJoinDialog.close();
            return true;
        }
        if (homeCloseAppConfirm.visible) {
            homeCloseAppConfirm.close();
            return true;
        }
        if (unbindConfirm.visible) {
            unbindConfirm.close();
            return true;
        }
        return false;
    }

    ListModel { id: bindingModel }
    property var playCardsList: []

    function syncPlayCards() {
        page.playCardsList = App.play.playCards();
    }

    function syncBindingCards() {
        ++page.featureRevision;
        const raw = App.controllers.bindingCards();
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

    Component.onCompleted: {
        page.syncPlayCards();
        page.syncBindingCards();
    }
    onVisibleChanged: {
        if (!page.visible)
            App.play.cancelPendingScreenPlay("");
    }
    StackView.onDeactivating: App.play.cancelPendingScreenPlay("")

    Connections { target: App.play; function onScreenStateChanged() { page.syncPlayCards(); } }
    Connections { target: App.connections; function onMoonlightHostsChanged() { page.syncPlayCards(); page.syncBindingCards(); } }
    Connections { target: App.setup; function onEmulateStateChanged() { ++page.featureRevision; } }
    Connections {
        target: App.controllers
        function onStateChanged() { page.syncPlayCards(); page.syncBindingCards(); }
        function onForwardedFeaturesChanged() { page.syncBindingCards(); }
        function onLightbarChanged() { page.syncBindingCards(); }
        function onSlotRatesChanged() {
            for (let i = 0; i < bindingModel.count; ++i) {
                const row = bindingModel.get(i);
                const rates = App.controllers.bindingRates(row.slotId);
                if (rates.gamepadHz !== undefined)
                    bindingModel.set(i, rates);
            }
        }
    }

    Connections {
        target: App.connections.connectionModel
        function onNonLatencyChanged() {
            page.syncPlayCards();
            page.syncBindingCards();
        }
        function onLatencyChanged() {
            for (let i = 0; i < bindingModel.count; ++i) {
                const row = bindingModel.get(i);
                if (row.hostKind === "satellite") {
                    const latency = App.connections.connectionModel.latencyTextFor(row.boundConnectionId);
                    bindingModel.setProperty(i, "latencyText", latency);
                }
            }
        }
    }

    function statusMarkFor(key) {
        if (key === "cantRead" || key === "failed")
            return "error";
        if (key === "needsPairing" || key === "notPaired" || key === "stoppedResponding" || key === "pcFull"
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
        if (key === "needsPairing" || key === "notPaired" || key === "stoppedResponding" || key === "pcFull"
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
        if (key === "notPaired")
            return qsTr("Not paired yet");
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
        const raw = App.controllers.bindingContextMenuItems(page.menuFixTokenFor(row));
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
        const detail = App.controllers.slotDetail(row.slotId);
        const connId = String(detail.boundConnectionId || row.boundConnectionId || "");
        const kind = String(detail.boundHostKind || row.hostKind || "satellite");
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
            hostLabel: String(detail.boundLabel || row.destinationLabel || qsTr("PC"))
        };
        App.controllers.unbindSlot(row.slotId);
        if (page.shellApi && snap.connId.length > 0) {
            const msg = qsTr("Unbound %1 from %2.").arg(snap.padName).arg(snap.hostLabel);
            page.shellApi.toast(msg, "success", qsTr("Undo"), function () {
                const live = App.controllers.resolveLiveSlotId(snap.slotId) || snap.slotId;
                App.apply.applyBinding(live, snap.connId, snap.type, snap.path, snap.motion,
                                 snap.rumble, snap.touchpadMode, snap.mic, snap.speaker);
            });
        }
    }

    function runFixAction(row, token) {
        const connId = String(row.boundConnectionId || "");
        const destLabel = String(row.destinationLabel || "");
        const isMoon = String(row.hostKind || "satellite") === "moonlight";
        if (token === "pair") {
            if (page.shellApi) {
                if (isMoon)
                    page.shellApi.openMoonlightPairing(connId, destLabel);
                else
                    page.shellApi.openSatellitePairing(connId, destLabel);
            }
        } else if (token === "reconnect") {
            if (isMoon)
                App.connections.connectMoonlightHost(connId, "");
            else
                App.connections.reconnectConnection(connId);
        } else if (token === "switch" || token === "switchToDirect") {
            App.controllers.setSlotPath(row.slotId, "direct");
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

    function playStatusText(card) {
        const st = String(card.status || "ready");
        if (st === "stoppedResponding") return qsTr("Stopped responding");
        if (st === "notConnected") return qsTr("Not connected");
        if (st === "connecting") return qsTr("Connecting…");
        if (st === "pcBusy") return qsTr("PC is busy");
        if (st === "connectionLost") return qsTr("Connection lost");
        if (st === "offline") return qsTr("Offline");
        if (st === "notPaired") return qsTr("Not paired yet");
        if (st === "needsPairing") return qsTr("Needs pairing");
        if (st === "identityChanged") return qsTr("Security identity changed");
        if (st === "updateSatellite" || st === "updateDish") return qsTr("Update needed");
        if (st === "waking") return qsTr("Waking…");
        if (st === "stillWaiting") return qsTr("Still waiting for the PC");
        if (st === "screenOffOnPc") return qsTr("Screen off on the PC");
        if (st === "screenNotSupported") return qsTr("Screen not supported");
        if (st === "screenNotAvailable") return qsTr("Screen not available");
        if (st === "needsSatelliteForScreen") return qsTr("Needs Satellite %1 or later").arg("2.6");
        if (st === "starting") return qsTr("Starting…");
        if (st === "showingHere") return qsTr("Showing here");
        if (st === "onCastTarget") {
            const tv = String(card.castTargetName || "");
            return tv.length > 0 ? qsTr("On %1").arg(tv) : qsTr("On another device");
        }
        if (st === "onAnotherDevice") return qsTr("On another device");
        if (st === "couldNotStart") return qsTr("Couldn't start");
        if (st === "couldNotShowScreen") return qsTr("Couldn't show the screen");
        if (st === "streamConnectionLost") return qsTr("Connection lost");
        if (st === "stopped") return qsTr("Stopped");
        if (st === "adminStopped") return qsTr("Stopped on %1.").arg(String(card.label || qsTr("PC")));
        if (st === "appClosed") return qsTr("App closed");
        return qsTr("Ready");
    }

    function playFixLabel(fix) {
        const f = String(fix || "");
        if (f === "cancelWake") return qsTr("Cancel");
        if (f === "wakePc") return qsTr("Wake PC");
        if (f === "tryAgain" || f === "tryAgainWake") return qsTr("Try again");
        if (f === "reconnectNow") return qsTr("Reconnect now");
        if (f === "pair") return qsTr("Pair");
        if (f === "pairAgain" || f === "pairAgainTonal") return qsTr("Pair again");
        if (f === "howToUpdate") return qsTr("How to update");
        if (f === "updateDish") return qsTr("Update Dish");
        return "";
    }

    function effectivePlayFix(card) {
        const explicitFix = String(card.fix || "");
        if (explicitFix.length > 0) return explicitFix;
        if (Boolean(card.canWake) && String(card.status || "") === "offline") return "wakePc";
        return "";
    }

    function currentAppNameFor(card) {
        const curId = String(card.currentAppId || "");
        const apps = card.apps || [];
        for (let i = 0; i < apps.length; ++i) {
            if (String(apps[i].id || "") === curId)
                return String(apps[i].name || curId);
        }
        return curId === "desktop" ? qsTr("Desktop") : curId;
    }

    function playContextMenu(card) {
        const raw = card.contextMenuItems || [];
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTr("Open");
            else if (id === "showHere") label = qsTr("Show here");
            else if (id === "soundHere") label = qsTr("Sound here");
            else if (id === "soundWithScreen") label = qsTr("Sound with the screen");
            else if (id === "stop") label = qsTr("Stop");
            else if (id === "reconnectNow") label = qsTr("Reconnect now");
            else if (id === "pair") label = qsTr("Pair");
            else if (id === "pairAgain") label = qsTr("Pair again");
            else if (id === "tryAgain") label = qsTr("Try again");
            else if (id === "howToUpdate") label = qsTr("How to update");
            else if (id === "updateDish") label = qsTr("Update Dish");
            if (label.length > 0) {
                out.push({ id: id, label: label, group: Number(raw[i].group || 0),
                           destructive: Boolean(raw[i].destructive) });
            }
        }
        return out;
    }

    function runPlayFix(card, fixToken) {
        const pcId = String(card.id || "");
        const pcLabel = String(card.label || "");
        const isMoon = String(card.protocolKind || "") === "moonlight" || App.connections.isMoonlightHost(pcId);
        const f = String(fixToken || page.effectivePlayFix(card) || "");
        if (f === "cancelWake") {
            App.connections.cancelWakePc(pcId);
        } else if (f === "wakePc" || f === "tryAgainWake") {
            App.connections.wakePc(pcId);
        } else if (f === "reconnectNow" || f === "tryAgain") {
            if (isMoon) App.connections.connectMoonlightHost(pcId, "");
            else App.connections.reconnectConnection(pcId);
        } else if (f === "pair" || f === "pairAgain" || f === "pairAgainTonal") {
            if (page.shellApi) {
                if (isMoon) page.shellApi.openMoonlightPairing(pcId, pcLabel);
                else page.shellApi.openSatellitePairing(pcId, pcLabel);
            }
        } else if (f === "updateDish") {
            App.updates.checkForUpdatesNow();
            if (page.shellApi) page.shellApi.selectDestination(3);
        } else if (f === "howToUpdate") {
            if (page.shellApi) page.shellApi.openPcDetail(pcId, pcLabel, true);
        }
    }

    function runPlayContextAction(card, actionId) {
        const pcId = String(card.id || "");
        const pcLabel = String(card.label || "");
        if (actionId === "open") {
            if (page.shellApi)
                page.shellApi.openPcDetail(pcId, pcLabel, true);
        } else if (actionId === "showHere") {
            App.play.showScreenHere(pcId);
        } else if (actionId === "soundHere") {
            App.play.setScreenSoundHere(pcId, !Boolean(card.soundHereOn));
        } else if (actionId === "soundWithScreen") {
            App.play.setScreenSoundWithScreen(pcId);
        } else if (actionId === "stop") {
            App.play.stopScreenPicture(pcId);
        } else {
            page.runPlayFix(card, actionId);
        }
    }

    readonly property bool hasPlayCards: page.playCardsList.length > 0
    readonly property bool hasBindings: bindingModel.count > 0
    readonly property bool hasControllers: App.controllers.unboundControllerCount > 0
    readonly property bool emptyHome: !page.hasPlayCards && !page.hasBindings && !page.hasControllers && savedGrid.count === 0
    property int featureRevision: 0

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxGrid, parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        // ── Play section (D-91, first on Home; omitted when no PC grants screen) ──
        ColumnLayout {
            visible: page.hasPlayCards
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                label: qsTr("Play")
                Layout.fillWidth: true
            }

            Kit.CardGrid {
                id: playGrid
                Layout.fillWidth: true

                Repeater {
                    model: page.playCardsList

                    delegate: Item {
                        id: pCell
                        required property var modelData
                        readonly property bool isCastingLive: Boolean(pCell.modelData.castingLive)
                        readonly property string effFix: page.effectivePlayFix(pCell.modelData)
                        width: pCell.isCastingLive ? castCard.width : pCard.width
                        height: pCell.isCastingLive ? castCard.height : pCard.height

                        CastingLiveCard {
                            id: castCard
                            visible: pCell.isCastingLive
                            width: playGrid.width > 0
                                   ? Math.min(Tokens.cardWidth, playGrid.width)
                                   : Tokens.cardWidth
                            pcId: String(pCell.modelData.id || "")
                            label: String(pCell.modelData.label || "")
                            addressText: String(pCell.modelData.ip || "")
                            castTargetName: String(pCell.modelData.castTargetName || "")
                            currentAppId: String(pCell.modelData.currentAppId || "")
                            currentAppName: page.currentAppNameFor(pCell.modelData)
                            soundHereOn: Boolean(pCell.modelData.soundHereOn)
                            soundHereEnabled: Boolean(pCell.modelData.soundHereEnabled)
                            activeControllerCount: Number(pCell.modelData.activeControllerCount || 0)
                            maxControllers: Number(pCell.modelData.maxControllers || 16)
                            overlayMode: String(pCell.modelData.overlayMode || "intro")

                            onOpenRequested: {
                                if (page.shellApi) {
                                    page.shellApi.openPcDetail(String(pCell.modelData.id || ""),
                                                               String(pCell.modelData.label || ""),
                                                               true);
                                }
                            }
                            onAudioStreamRequested: {
                                if (page.shellApi) {
                                    page.shellApi.openPcDetail(String(pCell.modelData.id || ""),
                                                               String(pCell.modelData.label || ""),
                                                               true);
                                }
                            }
                            onSwitchGameRequested: {
                                if (page.shellApi) {
                                    page.shellApi.openAppLibrary(String(pCell.modelData.id || ""),
                                                                 String(pCell.modelData.label || ""));
                                }
                            }
                            onPullHereRequested: App.play.showScreenHere(String(pCell.modelData.id || ""))
                            onStopTvRequested: App.play.stopScreenPicture(String(pCell.modelData.id || ""))
                            onSoundHereToggled: App.play.setScreenSoundHere(String(pCell.modelData.id || ""),
                                                                       !Boolean(pCell.modelData.soundHereOn))
                            onOverlayModeSelected: function (mode) {
                                App.play.setTvOverlayMode(String(pCell.modelData.id || ""), mode);
                            }
                            onCloseAppRequested: function (appId, appName) {
                                page.pendingCloseCastPcId = String(pCell.modelData.id || "");
                                page.pendingCloseCastAppId = appId;
                                page.pendingCloseCastAppName = appName;
                                homeCloseAppConfirm.open();
                            }
                            onDestinationClicked: {
                                homeDestinationSheet.openFor(String(pCell.modelData.id || ""),
                                                             String(pCell.modelData.label || ""));
                            }
                        }

                        Kit.PlayCard {
                            id: pCard
                            visible: !pCell.isCastingLive
                            width: playGrid.width > 0
                                   ? Math.min(Tokens.cardWidth, playGrid.width)
                                   : Tokens.cardWidth
                            label: String(pCell.modelData.label || "")
                            kindBadge: String(pCell.modelData.vendorDisplayName || qsTr("Satellite"))
                            addressText: String(pCell.modelData.ip || "")
                            statusMark: String(pCell.modelData.mark || "ring")
                            statusTone: String(pCell.modelData.tone || "primary")
                            statusText: page.playStatusText(pCell.modelData)
                            fixLabel: page.playFixLabel(pCell.effFix)
                            fixPrimary: pCell.effFix === "pair" || pCell.effFix === "pairAgain"
                                        || pCell.effFix === "updateDish"
                            showSoundHere: Boolean(pCell.modelData.showSoundHere)
                            soundHereOn: Boolean(pCell.modelData.soundHereOn)
                            soundHereEnabled: Boolean(pCell.modelData.soundHereEnabled)
                            soundNotSupported: Boolean(pCell.modelData.soundNotSupported)
                            soundOff: Boolean(pCell.modelData.soundOff)
                            showStop: Boolean(pCell.modelData.showStop)
                                      && pCell.modelData.showBareStopButton !== false
                                      && String(pCell.modelData.videoOn || "none") !== "other"
                            stopEnabled: Boolean(pCell.modelData.stopEnabled)
                            tilesEnabled: Boolean(pCell.modelData.tilesEnabled)
                            placeKind: String(pCell.modelData.videoOn || "none")
                            castTargetName: String(pCell.modelData.castTargetName || "")
                            showDestinationPill: String(pCell.modelData.protocolKind || "") === "satellite"
                            playDestinationLabel: String(pCell.modelData.playDestinationLabel || qsTr("This PC"))
                            sessionActionLabel: {
                                const c = String(pCell.modelData.primaryCta || "");
                                if (c === "returnToStream") return qsTr("Return to stream");
                                if (c === "joinStream") return qsTr("Join stream");
                                if (c === "startNewScreen") return qsTr("Start new screen");
                                return "";
                            }
                            secondaryActionLabel: {
                                const c = String(pCell.modelData.secondaryCta || "");
                                if (c === "leaveStream") return qsTr("Leave stream");
                                if (c === "startNewScreen") return qsTr("Start new screen");
                                return "";
                            }
                            apps: pCell.modelData.apps || []
                            contextMenuItemsProvider: function () {
                                return page.playContextMenu(pCell.modelData);
                            }

                            onOpenRequested: {
                                if (page.shellApi) {
                                    page.shellApi.openPcDetail(String(pCell.modelData.id || ""),
                                                               String(pCell.modelData.label || ""),
                                                               true);
                                }
                            }
                            onSessionActionClicked: {
                                const pcId = String(pCell.modelData.id || "");
                                const pcLabel = String(pCell.modelData.label || "");
                                const decision = App.play.requestPlayOrJoin(pcId, "");
                                if (decision && decision.action === "openJoinDialog") {
                                    homeMultiStreamJoinDialog.openFor(pcId, pcLabel, "");
                                } else if (decision && decision.action === "openCompanionRemote" && page.shellApi) {
                                    page.shellApi.openPcDetail(pcId, pcLabel, true);
                                }
                            }
                            onSecondaryActionClicked: {
                                const pcId = String(pCell.modelData.id || "");
                                const pcLabel = String(pCell.modelData.label || "");
                                const c = String(pCell.modelData.secondaryCta || "");
                                if (c === "leaveStream")
                                    App.play.leaveOwnStream(pcId);
                                else if (c === "startNewScreen")
                                    homeMultiStreamJoinDialog.openFor(pcId, pcLabel, "");
                            }
                            onAllAppsRequested: {
                                if (page.shellApi) {
                                    page.shellApi.openAppLibrary(String(pCell.modelData.id || ""),
                                                                 String(pCell.modelData.label || ""));
                                }
                            }
                            onDestinationClicked: {
                                homeDestinationSheet.openFor(String(pCell.modelData.id || ""),
                                                             String(pCell.modelData.label || ""));
                            }
                            onAppClicked: function (appId) {
                                const pcId = String(pCell.modelData.id || "");
                                const pcLabel = String(pCell.modelData.label || "");
                                const decision = App.play.requestPlayOrJoin(pcId, appId);
                                if (decision && decision.action === "openJoinDialog") {
                                    homeMultiStreamJoinDialog.openFor(pcId, pcLabel, appId);
                                } else if (decision && decision.action === "openCompanionRemote" && page.shellApi) {
                                    page.shellApi.openPcDetail(pcId, pcLabel, true);
                                }
                            }
                            onSoundHereToggled: {
                                App.play.setScreenSoundHere(String(pCell.modelData.id || ""),
                                                       !Boolean(pCell.modelData.soundHereOn));
                            }
                            onStopClicked: {
                                App.play.stopScreenPicture(String(pCell.modelData.id || ""));
                            }
                            onFixClicked: {
                                page.runPlayFix(pCell.modelData, pCell.effFix);
                            }
                            onContextActionTriggered: function (actionId) {
                                page.runPlayContextAction(pCell.modelData, actionId);
                            }
                        }
                    }
                }
            }
        }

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
                                                         ? App.controllers.bindingFeatures(bCell.slotId) : ({})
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
                availableOnly: true
            }
        }
    }

    PlayDestinationSheet {
        id: homeDestinationSheet
        objectName: "homeDestinationSheet"
        onDestinationSelected: function (kind, targetId, label) {
            if (homeDestinationSheet.pcId.length > 0) {
                if (Boolean(App.play.pcScreenDetail(homeDestinationSheet.pcId).videoOn === "cast"))
                    App.play.moveScreenToDestination(homeDestinationSheet.pcId, kind, targetId);
                else
                    App.play.setPlayDestination(homeDestinationSheet.pcId, kind, targetId, label);
            }
        }
    }

    MultiStreamJoinDialog {
        id: homeMultiStreamJoinDialog
        objectName: "homeMultiStreamJoinDialog"
    }

    Kit.ConfirmDialog {
        id: homeCloseAppConfirm
        readonly property int viewerCount: {
            if (page.pendingCloseCastPcId.length === 0)
                return 1;
            const info = App.play.multiStreamInfoFor(page.pendingCloseCastPcId);
            return Math.max(1, Number(info.activeViewerCount || info.activeStreams || 1));
        }
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(page.pendingCloseCastAppName)
        bodyText: homeCloseAppConfirm.viewerCount > 1
                  ? qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.",
                         "", homeCloseAppConfirm.viewerCount).arg(page.pendingCloseCastAppName)
                  : qsTr("Closes %1 for %n viewer. Unsaved progress may be lost.",
                         "", 1).arg(page.pendingCloseCastAppName)
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            homeCloseAppConfirm.close();
            if (page.pendingCloseCastPcId.length > 0 && page.pendingCloseCastAppId.length > 0)
                App.play.closeScreenApp(page.pendingCloseCastPcId, page.pendingCloseCastAppId);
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
                App.controllers.unbindSlot(targetId);
        }
    }
}
