// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// EditBindingPage — Dedicated Dish 1.0 D-88 binding editor (Draft + Apply).
// Owns Destination ("Sends to"), Emulate as (with per-PC "Last used on %1"),
// inline Moonlight session picker, live 12-feature CapabilityTable with inline
// Switch to Direct / Allow quick-fixes, pinned Draft footer (Unbind / Discard /
// Bind or Apply), ApplyOverlay, and N-14 dirty-draft leave guard.
// Zero immediate-apply hardware switches live here (those belong to ControllerPage).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    objectName: "editBindingPage"
    title: page.isBound ? qsTr("Edit binding") : qsTr("New binding")

    property string slotId: ""
    property string preselectedConnectionId: ""
    property string initialHostId: ""
    property int revision: 0

    // Draft state (Destination + Emulate as + optional inline Input path quick-fix)
    property string draftPath: "standard"
    property string draftHostId: ""
    property string draftHostKind: "satellite"
    property int draftType: -1
    property string initialSavedPath: "standard"
    property string initialSavedHostId: ""
    property string initialSavedKind: "satellite"
    property int initialSavedType: -1
    property bool userEditedPath: false
    property bool userEditedDestination: false
    property bool userEditedType: false
    property bool autoPreselected: false

    property string applyErrorTitle: ""
    property string applyErrorDetail: ""
    property var pendingLeaveAction: null
    property bool suppressResetAfterUnbind: false

    readonly property string effectiveSeedHostId:
        page.preselectedConnectionId.length > 0 ? page.preselectedConnectionId : page.initialHostId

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

    readonly property var destinationRows: {
        void page.revision;
        return page.isBindable ? App.setup.destinationCandidatesForSlot(page.effectiveSlotId) : [];
    }

    readonly property var typeOptions: {
        void page.revision;
        if (page.draftHostId.length === 0)
            return [];
        if (page.draftHostKind === "moonlight")
            return App.setup.moonlightTypeOptions();
        return App.setup.emulateTypesForHost(page.draftHostId);
    }

    readonly property bool rememberedForPc: page.draftHostId.length > 0
                                            && page.draftHostKind === "satellite"
                                            && App.setup.hasPerPcEmulateMemory(page.draftHostId, page.effectiveSlotId)

    readonly property int savedPerPcType: page.rememberedForPc
                                          ? App.setup.emulateCurrentTypeForHost(page.draftHostId,
                                                                          page.effectiveSlotId)
                                          : -1

    readonly property var selectedDestinationRow: {
        for (let i = 0; i < page.destinationRows.length; ++i) {
            if (String(page.destinationRows[i].id || "") === page.draftHostId)
                return page.destinationRows[i];
        }
        return null;
    }

    readonly property string selectedHostLabel: page.selectedDestinationRow
                                              ? String(page.selectedDestinationRow.label || "")
                                              : String(page.detail.boundLabel || "")

    readonly property bool selectedMoonlightFull: page.draftHostKind === "moonlight"
                                                  && page.draftHostId.length > 0
                                                  && App.setup.moonlightSessionBlocksApply(page.draftHostId,
                                                                                     page.effectiveSlotId)

    readonly property bool pathDirty: page.isBindable
                                      && Boolean(page.detail.pathSupported)
                                      && !Boolean(page.detail.bluetooth)
                                      && page.userEditedPath
                                      && page.draftPath !== page.initialSavedPath

    readonly property bool bindingDirty: page.isBindable
                                         && (page.userEditedDestination || page.userEditedType || page.isBound)
                                         && (page.draftHostId !== page.initialSavedHostId
                                             || (page.draftHostId.length > 0
                                                 && page.draftType !== page.initialSavedType))

    readonly property bool dirty: page.pathDirty || page.bindingDirty

    // N-14 leave guard read by AppShell.requestNavigation()
    readonly property bool blocksLeave: page.dirty && !App.apply.applyInFlight

    readonly property bool canApply: page.isBindable
                                     && page.draftHostId.length > 0
                                     && (page.draftType >= 0
                                         || (page.draftHostKind === "moonlight" && page.draftType !== -1))
                                     && !page.selectedMoonlightFull
                                     && !App.apply.applyInFlight
                                     && (!page.isBound || page.dirty || Boolean(page.detail.canRetryBinding)
                                         || page.applyErrorTitle.length > 0)

    readonly property string headerTitle: page.isBound ? qsTr("Edit binding") : qsTr("New binding")
    readonly property string headerSub: page.isGone
        ? qsTr("Disconnected")
        : (page.selectedHostLabel.length > 0
           ? qsTr("%1 → %2").arg(page.controllerName).arg(page.selectedHostLabel)
           : page.controllerName)
    readonly property string headerDot: page.isGone ? "muted"
                                      : page.isLive ? "success"
                                      : page.isBound ? "warning"
                                      : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    // D-080 Law 5: activate 2-column binding + matrix pane when width >= 720 px (scaled).
    readonly property bool stacked: page.width < Math.round(720 * Tokens.textScale)

    BindingDraft {
        id: draftHelper
        slotId: page.effectiveSlotId
        hostId: page.draftHostId
        hostKind: page.draftHostKind
        type: page.draftType
        typeName: page.resolvedTypeLabel(page.draftType)
        desiredPath: page.draftPath
        padClaimable: Boolean(page.detail.pathSupported) && !Boolean(page.detail.bluetooth)
        steamTrackpads: page.steamTrackpads
        motionOn: Boolean(page.detail.motionOn)
        rumbleOn: Boolean(page.detail.rumbleOn)
        micOn: Boolean(page.detail.micOn)
        speakerOn: Boolean(page.detail.speakerOn)
        touchpadMode: page.steamTrackpads !== "none"
                      ? App.controllers.trackpadPickDraftModeFor(page.effectiveSlotId)
                      : (page.draftHostKind === "satellite" && page.draftHostId.length > 0
                         ? draftHelper.touchpadModeForChoice(App.controllers.touchpadModeFor(page.draftHostId))
                         : draftHelper.touchpadModeForChoice(String(page.detail.touchpadMode || "pad")))
        padName: page.controllerName
        hostName: page.selectedHostLabel
    }

    readonly property var canonicalRows: {
        void page.revision;
        if (page.isGone || page.effectiveSlotId.length === 0)
            return [];
        const raw = App.setup.canonicalCapabilityForCandidate(
            page.effectiveSlotId, page.draftType, page.draftHostKind, page.draftHostId,
            page.draftPath, Boolean(page.detail.motionOn), Boolean(page.detail.rumbleOn),
            draftHelper.touchpadMode, Boolean(page.detail.micOn), Boolean(page.detail.speakerOn));
        const annotated = draftHelper.annotate(raw, true);
        const padClaimable = Boolean(page.detail.pathSupported) && !Boolean(page.detail.bluetooth);
        for (let i = 0; i < annotated.length; ++i) {
            const row = annotated[i];
            row.actionLabel = "";
            row.actionId = "";
            if (row.verdict === "unavailable" && row.failingLayer === "link"
                    && padClaimable && page.draftHostKind !== "moonlight") {
                if (page.draftPath !== "direct") {
                    row.actionLabel = qsTr("Switch to Direct");
                    row.actionId = "switchDirect";
                } else {
                    row.actionLabel = qsTr("Switch to Standard");
                    row.actionId = "switchStandard";
                }
            } else if (row.verdict === "off") {
                if (row.feature === "mic") {
                    row.actionLabel = qsTr("Allow");
                    row.actionId = "enableMic";
                } else if (row.feature === "motion" && App.controllers.motionForwardingEnabled) {
                    row.actionLabel = qsTr("Turn on");
                    row.actionId = "enableMotion";
                } else if (row.feature === "rumble" && App.controllers.rumbleForwardingEnabled) {
                    row.actionLabel = qsTr("Turn on");
                    row.actionId = "enableRumble";
                } else if (row.feature === "lightbar" && App.controllers.lightbarFollowGame) {
                    row.actionLabel = qsTr("Turn on");
                    row.actionId = "enableLightbar";
                } else if (row.feature === "speaker") {
                    row.actionLabel = qsTr("Turn on");
                    row.actionId = "enableSpeaker";
                }
            }
        }
        return annotated;
    }

    function handleCapabilityQuickFix(feature, actionId) {
        if (actionId === "switchDirect") {
            page.draftPath = "direct";
            page.userEditedPath = true;
            page.revision += 1;
        } else if (actionId === "switchStandard") {
            page.draftPath = "standard";
            page.userEditedPath = true;
            page.revision += 1;
        } else if (actionId === "enableMic") {
            App.controllers.setMicEnabled(page.effectiveSlotId, true);
            page.revision += 1;
        } else if (actionId === "enableMotion") {
            App.controllers.setMotionEnabled(page.effectiveSlotId, true);
            page.revision += 1;
        } else if (actionId === "enableRumble") {
            App.controllers.setRumbleEnabled(page.effectiveSlotId, true);
            page.revision += 1;
        } else if (actionId === "enableLightbar") {
            App.controllers.setLightbarEnabled(page.effectiveSlotId, true);
            page.revision += 1;
        } else if (actionId === "enableSpeaker") {
            App.controllers.setSpeakerEnabled(page.effectiveSlotId, true);
            page.revision += 1;
        }
    }

    function moonlightTypeTitle(token) {
        if (token === "auto")
            return qsTr("Automatic");
        if (token === "xbox")
            return qsTr("Xbox");
        if (token === "playstation")
            return qsTr("PlayStation");
        if (token === "nintendo")
            return qsTr("Nintendo");
        return token;
    }

    function moonlightTypeSummary(token) {
        if (token === "auto") {
            const autoType = App.setup.moonlightResolvedAutoType(page.effectiveSlotId);
            const resolvedName = autoType === 2 ? qsTr("PlayStation") : qsTr("Xbox");
            return qsTr("Resolves to %1 for this controller.").arg(resolvedName);
        }
        if (token === "xbox")
            return qsTr("Standard Xbox layout supported by nearly all PC games.");
        if (token === "playstation")
            return qsTr("Native DualShock / DualSense layout with gyro when supported.");
        if (token === "nintendo")
            return qsTr("Nintendo Switch Pro layout.");
        return "";
    }

    function resolvedTypeLabel(typeCode) {
        for (let i = 0; i < page.typeOptions.length; ++i) {
            if (Number(page.typeOptions[i].type) === typeCode) {
                if (page.draftHostKind === "moonlight")
                    return page.moonlightTypeTitle(String(page.typeOptions[i].token || ""));
                return String(page.typeOptions[i].name || page.typeOptions[i].shortName || "");
            }
        }
        return "";
    }

    function destinationMetaText(row) {
        const isMoon = String(row.kind) === "moonlight";
        const kindWord = isMoon ? qsTr("Moonlight") : qsTr("Satellite");
        const own = Number(row.ownSlots || 0);
        const max = Number(row.maxControllers || (isMoon ? 4 : 16));
        const slotWord = qsTr("%1 of %2").arg(own).arg(max);
        const latency = String(row.latencyText || "");
        if (!isMoon && latency.length > 0)
            return qsTr("%1 · %2 · %3").arg(kindWord).arg(latency).arg(slotWord);
        return qsTr("%1 · %2").arg(kindWord).arg(slotWord);
    }

    function destinationBadgeText(row) {
        if (Boolean(row.isOwnBinding)) return qsTr("Bound");
        if (Boolean(row.boundElsewhere)) return qsTr("In use");
        if (String(row.trust || "") === "refused" || String(row.moonlightSessionState || "") === "trustLost" || String(row.moonlightSessionState || "") === "hostReplaced")
            return qsTr("Needs pairing");
        if (!Boolean(row.paired)) return qsTr("Not paired yet");
        if (String(row.kind) === "satellite" && !Boolean(row.liveLink)) return qsTr("Offline");
        if (page.autoPreselected && page.draftHostId === String(row.id || "") && !page.userEditedDestination) return qsTr("Ready");
        return "";
    }

    function destinationBadgeTone(row) {
        if (Boolean(row.isOwnBinding))
            return Kit.CapabilityChip.Ok;
        if (Boolean(row.boundElsewhere))
            return Kit.CapabilityChip.Warn;
        if (!Boolean(row.paired))
            return Kit.CapabilityChip.Warn;
        if (String(row.kind) === "satellite" && !Boolean(row.liveLink))
            return Kit.CapabilityChip.Neutral;
        return Kit.CapabilityChip.Ok;
    }

    function destinationBodyText(row) {
        const displaced = String(row.displacedSlotName || "");
        if (displaced.length > 0)
            return qsTr("All slots full. Binding here unbinds %1.").arg(displaced);
        if (String(row.kind) === "moonlight") {
            if (!Boolean(row.paired))
                return qsTr("Select to pair and start a Moonlight session.");
            const appName = String(row.moonlightRunningApp || row.moonlightAppName || "");
            if (appName.length > 0)
                return qsTr("App: %1").arg(appName);
            return String(row.ip || "");
        }
        return String(row.ip || "");
    }

    function selectDestination(hostId, kind, byUser) {
        page.draftHostId = hostId;
        page.draftHostKind = kind;
        page.applyErrorTitle = "";
        page.applyErrorDetail = "";
        if (byUser) {
            page.userEditedDestination = true;
            page.userEditedType = false;
            page.autoPreselected = false;
        }
        draftHelper.appId = "";
        draftHelper.appName = "";
        if (kind === "moonlight") {
            page.draftType = App.setup.moonlightBindingType(page.effectiveSlotId);
            if (hostId.length > 0) {
                Qt.callLater(function () {
                    if (moonlightSession.visible)
                        moonlightSession.reload();
                });
            }
        } else if (hostId.length > 0) {
            App.setup.refreshEmulateForHost(hostId);
            page.draftType = App.setup.emulateCurrentTypeForHost(hostId, page.effectiveSlotId);
        } else {
            page.draftType = -1;
        }
        page.revision += 1;
    }

    function initFromLiveState() {
        const liveId = App.controllers.resolveLiveSlotId(page.slotId);
        if (liveId.length > 0 && liveId !== page.slotId)
            page.slotId = liveId;

        const d = page.detail;
        const livePath = String(d.desiredPath || "standard");
        page.initialSavedPath = livePath;
        page.draftPath = livePath;
        page.userEditedPath = false;

        const boundId = Boolean(d.bound) ? String(d.boundConnectionId || "") : "";
        const boundKind = boundId.length > 0 && App.connections.isMoonlightHost(boundId)
                          ? "moonlight" : "satellite";
        page.initialSavedHostId = boundId;
        page.initialSavedKind = boundKind;

        if (boundId.length > 0) {
            if (boundKind === "moonlight") {
                page.initialSavedType = App.setup.moonlightBindingType(page.effectiveSlotId);
            } else {
                App.setup.refreshEmulateForHost(boundId);
                page.initialSavedType = App.setup.emulateCurrentTypeForHost(boundId, page.effectiveSlotId);
            }
        } else {
            page.initialSavedType = -1;
        }

        if (page.effectiveSeedHostId.length > 0) {
            const targetKind = App.connections.isMoonlightHost(page.effectiveSeedHostId)
                               ? "moonlight" : "satellite";
            page.selectDestination(page.effectiveSeedHostId, targetKind, false);
            page.userEditedDestination = (page.effectiveSeedHostId !== boundId);
            page.autoPreselected = false;
            return;
        }

        if (boundId.length > 0) {
            page.selectDestination(boundId, boundKind, false);
            page.userEditedDestination = false;
            page.userEditedType = false;
            page.autoPreselected = false;
            return;
        }

        // Unbound: D-82 smart pre-selection when 1 paired/ready PC exists
        const pre = App.setup.smartPreselectionForSlot(page.effectiveSlotId);
        if (Boolean(pre.autoSelected)) {
            const preId = String(pre.hostId || "");
            const preKind = String(pre.hostKind || "satellite");
            page.selectDestination(preId, preKind, false);
            page.autoPreselected = true;
        } else {
            page.draftHostId = "";
            page.draftHostKind = "satellite";
            page.draftType = -1;
            page.autoPreselected = false;
        }
        page.userEditedDestination = false;
        page.userEditedType = false;
    }

    function syncAfterTwinOrExternalMove() {
        const nextId = App.controllers.resolveLiveSlotId(page.slotId);
        if (nextId.length > 0 && nextId !== page.slotId)
            page.slotId = nextId;

        page.revision += 1;
        if (page.isGone)
            return;

        const d = page.detail;
        const livePath = String(d.desiredPath || "standard");
        if (!page.userEditedPath) {
            page.initialSavedPath = livePath;
            page.draftPath = livePath;
        }

        const boundId = Boolean(d.bound) ? String(d.boundConnectionId || "") : "";
        const boundKind = boundId.length > 0 && App.connections.isMoonlightHost(boundId)
                          ? "moonlight" : "satellite";
        page.initialSavedHostId = boundId;
        page.initialSavedKind = boundKind;
        if (boundId.length > 0) {
            page.initialSavedType = boundKind === "moonlight"
                                    ? App.setup.moonlightBindingType(page.effectiveSlotId)
                                    : App.setup.emulateCurrentTypeForHost(boundId, page.effectiveSlotId);
        } else {
            page.initialSavedType = -1;
        }

        if (!page.userEditedDestination && !page.userEditedType) {
            if (boundId.length > 0) {
                page.selectDestination(boundId, boundKind, false);
                page.autoPreselected = false;
            } else if (!page.suppressResetAfterUnbind && page.draftHostId.length === 0) {
                const pre = App.setup.smartPreselectionForSlot(page.effectiveSlotId);
                if (Boolean(pre.autoSelected)) {
                    page.selectDestination(String(pre.hostId || ""),
                                           String(pre.hostKind || "satellite"), false);
                    page.autoPreselected = true;
                }
            }
        }
    }

    function discardDraft() {
        page.applyErrorTitle = "";
        page.applyErrorDetail = "";
        page.suppressResetAfterUnbind = false;
        page.initFromLiveState();
    }

    function commitApply() {
        if (!page.canApply)
            return;
        page.applyErrorTitle = "";
        page.applyErrorDetail = "";
        page.suppressResetAfterUnbind = false;
        applyOverlay.open();
        if (page.draftHostKind === "moonlight" && draftHelper.appId.length > 0)
            App.connections.setMoonlightApp(page.draftHostId, draftHelper.appId, draftHelper.appName);
        App.apply.applyBinding(
            page.effectiveSlotId, page.draftHostId, page.draftType,
            page.draftPath, Boolean(page.detail.motionOn), Boolean(page.detail.rumbleOn),
            draftHelper.touchpadModeToApply(), Boolean(page.detail.micOn),
            Boolean(page.detail.speakerOn));
    }

    function doUnbindNow(allowUndo) {
        const snap = {
            slotId: page.effectiveSlotId,
            connId: String(page.detail.boundConnectionId || ""),
            kind: String(page.detail.boundHostKind || "satellite"),
            type: page.initialSavedType >= 0 || page.initialSavedType === 255
                  ? page.initialSavedType : page.draftType,
            path: String(page.detail.desiredPath || "standard"),
            motion: Boolean(page.detail.motionOn),
            rumble: Boolean(page.detail.rumbleOn),
            touchpadMode: draftHelper.touchpadModeToApply(),
            mic: Boolean(page.detail.micOn),
            speaker: Boolean(page.detail.speakerOn),
            padName: page.controllerName,
            hostLabel: String(page.detail.boundLabel || qsTr("PC"))
        };

        page.suppressResetAfterUnbind = true;
        page.preselectedConnectionId = "";
        page.initialHostId = "";
        page.initialSavedHostId = "";
        page.initialSavedType = -1;
        page.draftHostId = "";
        page.draftType = -1;
        page.userEditedDestination = false;
        page.userEditedType = false;
        page.userEditedPath = false;
        page.autoPreselected = false;

        App.controllers.unbindSlot(snap.slotId);
        page.revision += 1;

        if (page.shellApi && snap.connId.length > 0) {
            const msg = qsTr("Unbound %1 from %2.").arg(snap.padName).arg(snap.hostLabel);
            if (allowUndo) {
                page.shellApi.toast(msg, "success", qsTr("Undo"), function () {
                    const live = App.controllers.resolveLiveSlotId(snap.slotId) || snap.slotId;
                    App.apply.applyBinding(live, snap.connId, snap.type, snap.path, snap.motion,
                                     snap.rumble, snap.touchpadMode, snap.mic, snap.speaker);
                });
            } else {
                page.shellApi.toast(msg, "success");
            }
        }
    }

    function requestLeave(action) {
        if (!page.blocksLeave) {
            action();
            return;
        }
        if (leaveGuardDialog.visible)
            return;
        page.pendingLeaveAction = action;
        leaveGuardDialog.open();
    }

    function pushSubpage(url, subTitle, props) {
        page.requestLeave(function () {
            if (page.shellApi)
                page.shellApi.pushDetail(url, subTitle, props || {});
        });
    }

    Component.onCompleted: page.initFromLiveState()
    Connections {
        target: App.controllers
        function onStateChanged() { page.syncAfterTwinOrExternalMove(); }
        function onForwardedFeaturesChanged() { page.revision += 1; }
        function onLightbarChanged() { page.revision += 1; }
    }
    Connections { target: App.connections; function onMoonlightHostsChanged() { page.revision += 1; } }
    Connections {
        target: App.setup
        function onEmulateStateChanged() {
            if (!page.userEditedType && page.draftHostKind === "satellite" && page.draftHostId.length > 0) {
                const resolvedType = App.setup.emulateCurrentTypeForHost(page.draftHostId, page.effectiveSlotId);
                page.draftType = resolvedType;
                if (page.isBound && page.draftHostId === page.initialSavedHostId) page.initialSavedType = resolvedType;
            }
            page.revision += 1;
        }
    }
    Connections { target: App.apply; function onApplyFinished(ok, reasonToken, directFellBack) {
            applyOverlay.close();
            if (ok) {
                const live = App.controllers.resolveLiveSlotId(page.slotId);
                if (live.length > 0)
                    page.slotId = live;
                page.suppressResetAfterUnbind = false;
                page.preselectedConnectionId = "";
                page.initialHostId = "";
                page.userEditedPath = false;
                page.userEditedDestination = false;
                page.userEditedType = false;
                page.autoPreselected = false;
                page.initFromLiveState();
                page.revision += 1;
                if (page.shellApi) {
                    const targetLabel = page.selectedHostLabel.length > 0
                                        ? page.selectedHostLabel : qsTr("PC");
                    page.shellApi.toast(
                        directFellBack
                            ? qsTr("Bound to %1 (fell back to Standard path).").arg(targetLabel)
                            : qsTr("Bound to %1.").arg(targetLabel),
                        directFellBack ? "warning" : "success");
                }
                return;
            }
            if (reasonToken === "cancelled") {
                page.userEditedPath = false;
                page.draftPath = App.controllers.slotPathPhase(page.effectiveSlotId) === "direct" ? "direct" : "standard";
                return;
            }
            if (reasonToken === "hostUnreachable") {
                page.applyErrorTitle = qsTr("Could not reach %1").arg(page.selectedHostLabel);
                page.applyErrorDetail = qsTr("Check that the PC is awake and reachable on your network, then try again.");
            } else if (reasonToken === "slotGone") {
                page.applyErrorTitle = qsTr("Controller disconnected");
                page.applyErrorDetail = qsTr("Reconnect the controller and try applying again.");
            } else if (reasonToken === "hostFull") {
                page.applyErrorTitle = qsTr("No free controller slots on %1").arg(page.selectedHostLabel);
                page.applyErrorDetail = qsTr("Unbind another controller on that PC first.");
            } else {
                page.applyErrorTitle = qsTr("The PC refused this binding");
                page.applyErrorDetail = qsTr("The virtual controller driver may be unavailable or busy (HTTP 503 / replug failed).");
            }
        }
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(page.stacked ? Tokens.contentMaxReading : Tokens.contentMaxGrid,
                        parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        Kit.ErrorBanner {
            visible: page.applyErrorTitle.length > 0
            text: page.applyErrorTitle
            detail: page.applyErrorDetail
            showRetry: true
            retryText: qsTr("Try again")
            onRetryRequested: page.commitApply()
            Layout.fillWidth: true
        }

        // Gone / disconnected state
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
                    text: qsTr("Plug it back in or reconnect over Bluetooth to edit its binding.")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.mutedStrong
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }

        // Controller identity header (+ Controller settings › link to ControllerPage)
        Kit.Card {
            visible: !page.isGone
            Layout.fillWidth: true
            contentItem: RowLayout {
                spacing: Tokens.s4

                Kit.BrandGlyph {
                    glyph: "pad"
                    Layout.preferredWidth: Tokens.glyphLg
                    Layout.preferredHeight: Tokens.glyphLg
                    Layout.alignment: Qt.AlignVCenter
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
                            text: {
                                const transport = page.detail.bluetooth ? qsTr("Bluetooth") : qsTr("USB");
                                if (page.detail.pathSupported && !page.detail.bluetooth) {
                                    const pathWord = page.draftPath === "direct"
                                                     ? qsTr("Direct") : qsTr("Standard");
                                    return qsTr("%1 · %2").arg(transport).arg(pathWord);
                                }
                                return transport;
                            }
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                        }

                        Kit.BatteryIndicator {
                            level: Number(page.detail.batteryLevel !== undefined
                                          ? page.detail.batteryLevel : 255)
                            status: Number(page.detail.batteryStatus || 0)
                        }

                        RowLayout {
                            spacing: Tokens.s2
                            Kit.StatusDot {
                                token: page.isLive ? "success"
                                     : page.isBound ? "warning"
                                     : "muted"
                            }
                            Label {
                                text: page.isBound
                                      ? qsTr("Bound to %1")
                                            .arg(String(page.detail.boundLabel || qsTr("PC")))
                                      : qsTr("Not bound")
                                font.pixelSize: Tokens.textDetail
                                color: page.isLive ? Theme.success : Theme.mutedStrong
                            }
                        }
                    }
                }

                Kit.OutlineButton {
                    text: qsTr("Controller settings ›")
                    size: Kit.DishButton.Small
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: page.requestLeave(function () {
                        if (page.shellApi)
                            page.shellApi.openControllerDetail(page.effectiveSlotId, page.controllerName);
                    })
                }
            }
        }

        // 2-column Binding Draft: Destination + Emulate as | What reaches your game
        GridLayout {
            visible: page.isBindable
            Layout.fillWidth: true
            columns: page.stacked ? 1 : 2
            columnSpacing: Tokens.s6
            rowSpacing: Tokens.sectionGap

            // Left column: Destination + Emulate as
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: page.stacked ? -1 : 1
                Layout.alignment: Qt.AlignTop
                spacing: Tokens.sectionGap

                // Destination
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.SectionHeader {
                            label: qsTr("Destination")
                            Layout.fillWidth: true
                        }

                        Kit.DishButton {
                            text: qsTr("Manage connections")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: page.requestLeave(function () {
                                if (page.shellApi)
                                    page.shellApi.selectDestination(2);
                            })
                        }
                    }

                    Kit.Callout {
                        visible: page.destinationRows.length === 0
                        tone: Kit.Callout.Info
                        text: qsTr("No PCs paired yet. Install Satellite on a PC, or add a Moonlight host.")
                        Layout.fillWidth: true

                        Kit.DishButton {
                            text: qsTr("Custom connection")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: customConnectionDialog.openFor("satellite")
                        }
                    }

                    Repeater {
                        model: page.destinationRows

                        delegate: Kit.OptionCard {
                            id: pcOpt
                            required property var modelData
                            readonly property string optId: String(pcOpt.modelData.id || "")
                            readonly property string optKind: String(pcOpt.modelData.kind || "satellite")

                            Layout.fillWidth: true
                            idleFill: Theme.surface
                            showRadio: true
                            enabled: !Boolean(pcOpt.modelData.boundElsewhere)
                            selected: page.draftHostId === pcOpt.optId
                            dotToken: String(pcOpt.modelData.dotColor || "muted")
                            title: String(pcOpt.modelData.label || "")
                            metaText: page.destinationMetaText(pcOpt.modelData)
                            badgeText: page.destinationBadgeText(pcOpt.modelData)
                            badgeTone: page.destinationBadgeTone(pcOpt.modelData)
                            body: page.destinationBodyText(pcOpt.modelData)
                            onClicked: page.selectDestination(pcOpt.optId, pcOpt.optKind, true)
                        }
                    }

                    // Inline Moonlight app picker & session controls when Moonlight PC selected
                    Kit.Card {
                        visible: page.draftHostKind === "moonlight" && page.draftHostId.length > 0
                        Layout.fillWidth: true
                        contentItem: ColumnLayout {
                            spacing: Tokens.s4

                            WizardSessionPage {
                                id: moonlightSession
                                visible: page.draftHostKind === "moonlight"
                                         && page.draftHostId.length > 0
                                draft: draftHelper
                                Layout.fillWidth: true

                                onVisibleChanged: if (moonlightSession.visible) {
                                    moonlightSession.reload();
                                }

                                onBindingsRequested: page.pushSubpage("pages/PcDetailPage.qml",
                                                                     page.selectedHostLabel,
                                                                     { pcId: page.draftHostId })
                            }
                        }
                    }
                }

                // Emulate as
                ColumnLayout {
                    visible: page.draftHostId.length > 0
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.SectionHeader {
                            label: qsTr("Emulate as")
                            Layout.fillWidth: true
                        }

                        Kit.CapabilityChip {
                            visible: page.rememberedForPc
                            text: qsTr("Last used on %1").arg(page.selectedHostLabel)
                            tone: Kit.CapabilityChip.Ok
                        }
                    }

                    Label {
                        visible: page.typeOptions.length === 0
                        text: qsTr("Loading supported controller types from %1…")
                            .arg(page.selectedHostLabel)
                        font.pixelSize: Tokens.textDetail
                        color: Theme.mutedStrong
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Repeater {
                        model: page.typeOptions

                        delegate: Kit.OptionCard {
                            id: typeOpt
                            required property var modelData
                            readonly property int optType: Number(typeOpt.modelData.type !== undefined
                                                                  ? typeOpt.modelData.type : -1)
                            readonly property bool isRememberedChoice:
                                page.rememberedForPc && typeOpt.optType === page.savedPerPcType

                            Layout.fillWidth: true
                            idleFill: Theme.surface
                            showRadio: true
                            selected: page.draftType === typeOpt.optType
                            title: page.draftHostKind === "moonlight"
                                   ? page.moonlightTypeTitle(String(typeOpt.modelData.token || ""))
                                   : String(typeOpt.modelData.name || typeOpt.modelData.shortName || "")
                            badgeText: typeOpt.isRememberedChoice
                                       ? qsTr("Last used on %1").arg(page.selectedHostLabel)
                                       : ""
                            badgeTone: Kit.CapabilityChip.Ok
                            body: page.draftHostKind === "moonlight"
                                  ? page.moonlightTypeSummary(String(typeOpt.modelData.token || ""))
                                  : String(typeOpt.modelData.description || "")
                            onClicked: {
                                page.draftType = typeOpt.optType;
                                page.userEditedType = true;
                                page.revision += 1;
                            }
                        }
                    }
                }
            }

            // Right column: Live 12-Feature Canonical Capability Preview with inline quick-fixes
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: page.stacked ? -1 : 1
                Layout.alignment: Qt.AlignTop
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("What reaches your game") }

                Kit.Callout {
                    visible: page.pathDirty
                    tone: Kit.Callout.Info
                    text: page.draftPath === "direct"
                          ? qsTr("Input path will switch to Direct when you apply.")
                          : qsTr("Input path will switch to Standard when you apply.")
                    Layout.fillWidth: true
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.CapabilityTable {
                        rows: page.canonicalRows
                        compact: false
                        onRowActionRequested: function (feature, actionId) {
                            page.handleCapabilityQuickFix(feature, actionId);
                        }
                    }
                }
            }
        }
    }

    // Pinned Draft Action Footer (Unbind / Discard / Bind or Apply)
    footer: Item {
        id: footerRoot
        visible: !page.isGone && page.isBindable
        implicitHeight: visible ? footerBox.implicitHeight : 0

        Rectangle {
            id: footerBox
            anchors.fill: parent
            implicitHeight: footerRow.implicitHeight + Tokens.s8
            color: Theme.surfaceFloating

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: Theme.bandBorderWidth
                color: Theme.outlineSubtle
            }

            RowLayout {
                id: footerRow
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Tokens.pagePadding
                anchors.rightMargin: Tokens.pagePadding
                spacing: Tokens.s4

                Kit.DishButton {
                    visible: page.isBound
                    text: qsTr("Unbind")
                    variant: Kit.DishButton.Destructive
                    enabled: !App.apply.applyInFlight
                    onClicked: {
                        if (page.isLive)
                            unbindConfirm.open();
                        else
                            page.doUnbindNow(true);
                    }
                }

                Kit.DishButton {
                    visible: page.dirty
                    text: qsTr("Discard")
                    variant: Kit.DishButton.Outline
                    enabled: !App.apply.applyInFlight
                    onClicked: page.discardDraft()
                }

                Item { Layout.fillWidth: true }

                Kit.DishButton {
                    text: page.isBound ? qsTr("Apply") : qsTr("Bind")
                    variant: Kit.DishButton.Primary
                    enabled: page.canApply
                    onClicked: page.commitApply()
                }
            }
        }
    }

    Kit.ApplyOverlay {
        id: applyOverlay
        steps: [
            { label: qsTr("Input path"), meta: page.draftPath, state: App.apply.applyConnectionState },
            { label: qsTr("Destination"), meta: page.selectedHostLabel, state: App.apply.applyDestinationState }
        ]
        cancellable: App.apply.applyCancellable
        onCancelRequested: App.apply.cancelApply()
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
            page.doUnbindNow(false);
        }
    }

    Kit.ConfirmDialog {
        id: leaveGuardDialog
        eyebrow: qsTr("Unsaved changes")
        heading: qsTr("Discard binding changes?")
        bodyText: qsTr("Your changes to input path, destination, or emulated controller type haven’t been applied yet.")
        acceptText: qsTr("Discard")
        rejectText: qsTr("Keep editing")
        destructiveAccept: true
        onAccepted: {
            leaveGuardDialog.close();
            page.discardDraft();
            const fn = page.pendingLeaveAction;
            page.pendingLeaveAction = null;
            if (typeof fn === "function")
                fn();
        }
        onRejected: {
            page.pendingLeaveAction = null;
        }
    }

    CustomConnectionDialog {
        id: customConnectionDialog
        onMoonlightPairingRequested: function (hostId, hostName) {
            if (page.shellApi)
                page.shellApi.openMoonlightPairing(hostId, hostName);
        }
    }
}
