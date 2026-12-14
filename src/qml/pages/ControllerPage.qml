// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ControllerPage — Dish 1.0 unified single-page controller & binding screen (D-82).
// Merges the hardware/path header, Destination ("Sends to"), Emulate-as, live
// 12-feature CapabilityTable preview, inline Input path (Standard | Direct),
// immediate THIS CONTROLLER switches & tuning, pinned Draft footer (Discard /
// Unbind / Bind or Apply), Twin-Identity Preservation across swaps, and N-14
// dirty-draft leave guard.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit
import "../shared"
import "../wizard"

Kit.Page {
    id: page
    title: page.controllerName

    property string slotId: ""
    property string initialHostId: ""
    property int revision: 0

    // Unified draft state (Input path + Destination + Emulate as)
    property string draftPath: "standard"
    property string draftHostId: ""
    property string draftHostKind: "satellite"
    property int draftType: -1
    property string draftTypeName: ""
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

    readonly property string resolvedSlotId: {
        void page.revision;
        return App.resolveLiveSlotId(page.slotId);
    }
    readonly property string effectiveSlotId: page.resolvedSlotId.length > 0
                                            ? page.resolvedSlotId
                                            : page.slotId
    readonly property var detail: page.revision >= 0 ? App.slotDetail(page.effectiveSlotId) : ({})
    readonly property bool isGone: !page.detail || String(page.detail.slotId || "").length === 0
    readonly property bool isBindable: !page.isGone && Boolean(page.detail.bindable)
    readonly property bool isBound: !page.isGone && Boolean(page.detail.bound)
    readonly property bool isLive: !page.isGone && Boolean(page.detail.boundLive)
    readonly property string controllerName: String(page.detail.name || qsTr("Controller"))
    readonly property string steamTrackpads: String(page.detail.steamTrackpads || "none")

    readonly property var destinationRows: {
        void page.revision;
        return page.isBindable ? App.destinationCandidatesForSlot(page.effectiveSlotId) : [];
    }

    readonly property var typeOptions: {
        void page.revision;
        if (page.draftHostId.length === 0)
            return [];
        if (page.draftHostKind === "moonlight")
            return App.moonlightTypeOptions();
        return App.emulateTypesForHost(page.draftHostId);
    }

    readonly property bool rememberedForPc: page.draftHostId.length > 0
                                            && page.draftHostKind === "satellite"
                                            && App.hasPerPcEmulateMemory(page.draftHostId, page.effectiveSlotId)

    readonly property int savedPerPcType: page.rememberedForPc
                                          ? App.emulateCurrentTypeForHost(page.draftHostId,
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
                                                  && App.moonlightSessionBlocksApply(page.draftHostId,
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
    readonly property bool blocksLeave: page.dirty && !App.applyInFlight

    readonly property bool canApply: page.isBindable
                                     && page.draftHostId.length > 0
                                     && (page.draftType >= 0
                                         || (page.draftHostKind === "moonlight" && page.draftType !== -1))
                                     && !page.selectedMoonlightFull
                                     && !App.applyInFlight
                                     && (!page.isBound || page.dirty)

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

    // D-080 Law 5: activate 2-column binding + matrix pane when width >= 720 px (scaled).
    readonly property bool stacked: page.width < Math.round(720 * Tokens.textScale)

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
                      ? App.trackpadPickDraftModeFor(page.effectiveSlotId)
                      : draftHelper.touchpadModeForChoice(String(page.detail.touchpadMode || "pad"))
        padName: page.controllerName
        hostName: page.selectedHostLabel
    }

    readonly property var canonicalRows: {
        void page.revision;
        if (page.isGone || page.effectiveSlotId.length === 0)
            return [];
        const raw = App.canonicalCapabilityForCandidate(
            page.effectiveSlotId, page.draftType, page.draftHostKind, page.draftHostId,
            page.draftPath, Boolean(page.detail.motionOn), Boolean(page.detail.rumbleOn),
            draftHelper.touchpadMode, Boolean(page.detail.micOn), Boolean(page.detail.speakerOn));
        return draftHelper.annotate(raw, true);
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
            const autoType = App.moonlightResolvedAutoType(page.effectiveSlotId);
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
        if (Boolean(row.isOwnBinding))
            return qsTr("Bound");
        if (Boolean(row.boundElsewhere))
            return qsTr("In use");
        if (String(row.kind) === "satellite" && !Boolean(row.liveLink))
            return qsTr("Offline");
        if (String(row.kind) === "moonlight" && !Boolean(row.paired))
            return qsTr("Pair needed");
        if (page.autoPreselected && page.draftHostId === String(row.id || "")
                && !page.userEditedDestination)
            return qsTr("Ready");
        return "";
    }

    function destinationBadgeTone(row) {
        if (Boolean(row.isOwnBinding))
            return Kit.CapabilityChip.Ok;
        if (Boolean(row.boundElsewhere))
            return Kit.CapabilityChip.Warn;
        if (String(row.kind) === "moonlight" && !Boolean(row.paired))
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
        if (kind === "moonlight") {
            page.draftType = App.moonlightBindingType(page.effectiveSlotId);
        } else if (hostId.length > 0) {
            App.refreshEmulateForHost(hostId);
            page.draftType = App.emulateCurrentTypeForHost(hostId, page.effectiveSlotId);
            draftHelper.chooseDestination(hostId, page.selectedHostLabel, kind);
            draftHelper.type = page.draftType;
        } else {
            page.draftType = -1;
        }
        page.revision += 1;
    }

    function initFromLiveState() {
        const liveId = App.resolveLiveSlotId(page.slotId);
        if (liveId.length > 0 && liveId !== page.slotId)
            page.slotId = liveId;

        const d = page.detail;
        const livePath = String(d.desiredPath || "standard");
        page.initialSavedPath = livePath;
        page.draftPath = livePath;
        page.userEditedPath = false;

        const boundId = Boolean(d.bound) ? String(d.boundConnectionId || "") : "";
        const boundKind = boundId.length > 0 && App.isMoonlightHost(boundId)
                          ? "moonlight" : "satellite";
        page.initialSavedHostId = boundId;
        page.initialSavedKind = boundKind;

        if (boundId.length > 0) {
            if (boundKind === "moonlight") {
                page.initialSavedType = App.moonlightBindingType(page.effectiveSlotId);
            } else {
                App.refreshEmulateForHost(boundId);
                page.initialSavedType = App.emulateCurrentTypeForHost(boundId, page.effectiveSlotId);
            }
        } else {
            page.initialSavedType = -1;
        }

        if (page.initialHostId.length > 0) {
            const targetKind = App.isMoonlightHost(page.initialHostId) ? "moonlight" : "satellite";
            page.selectDestination(page.initialHostId, targetKind, false);
            page.userEditedDestination = (page.initialHostId !== boundId);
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
        const pre = App.smartPreselectionForSlot(page.effectiveSlotId);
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
        const nextId = App.resolveLiveSlotId(page.slotId);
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
        const boundKind = boundId.length > 0 && App.isMoonlightHost(boundId)
                          ? "moonlight" : "satellite";
        page.initialSavedHostId = boundId;
        page.initialSavedKind = boundKind;
        if (boundId.length > 0) {
            page.initialSavedType = boundKind === "moonlight"
                                    ? App.moonlightBindingType(page.effectiveSlotId)
                                    : App.emulateCurrentTypeForHost(boundId, page.effectiveSlotId);
        } else {
            page.initialSavedType = -1;
        }

        if (!page.userEditedDestination && !page.userEditedType) {
            if (boundId.length > 0) {
                page.selectDestination(boundId, boundKind, false);
                page.autoPreselected = false;
            } else if (!page.suppressResetAfterUnbind && page.draftHostId.length === 0) {
                const pre = App.smartPreselectionForSlot(page.effectiveSlotId);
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
            App.setMoonlightApp(page.draftHostId, draftHelper.appId, draftHelper.appName);
        App.applyBinding(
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
        page.initialHostId = "";
        page.initialSavedHostId = "";
        page.initialSavedType = -1;
        page.draftHostId = "";
        page.draftType = -1;
        page.userEditedDestination = false;
        page.userEditedType = false;
        page.userEditedPath = false;
        page.autoPreselected = false;

        App.unbindSlot(snap.slotId);
        page.revision += 1;

        if (page.shellApi && snap.connId.length > 0) {
            const msg = qsTr("Unbound %1 from %2.").arg(snap.padName).arg(snap.hostLabel);
            if (allowUndo) {
                page.shellApi.toast(msg, "success", qsTr("Undo"), function () {
                    const live = App.resolveLiveSlotId(snap.slotId) || snap.slotId;
                    App.applyBinding(live, snap.connId, snap.type, snap.path, snap.motion,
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
        target: App
        function onStateChanged() {
            page.syncAfterTwinOrExternalMove();
            const isActive = page.StackView.view
                             ? page.StackView.status === StackView.Active
                             : page.visible;
            if (isActive && App.pairingActive && !satPairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                satPairDialog.openFor(id, name);
            }
        }
        function onMoonlightHostsChanged() { page.revision += 1; }
        function onEmulateStateChanged() {
            if (!page.userEditedType && page.draftHostKind === "satellite"
                    && page.draftHostId.length > 0) {
                const resolvedType = App.emulateCurrentTypeForHost(page.draftHostId,
                                                                   page.effectiveSlotId);
                page.draftType = resolvedType;
                if (page.isBound && page.draftHostId === page.initialSavedHostId)
                    page.initialSavedType = resolvedType;
            }
            page.revision += 1;
        }
        function onForwardedFeaturesChanged() { page.revision += 1; }
        function onApplyFinished(ok, reasonToken, directFellBack) {
            applyOverlay.close();
            if (ok) {
                const live = App.resolveLiveSlotId(page.slotId);
                if (live.length > 0)
                    page.slotId = live;
                page.suppressResetAfterUnbind = false;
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
                page.draftPath = App.slotPathPhase(page.effectiveSlotId) === "direct" ? "direct" : "standard";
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

        // ── Gone / Disconnected State ───────────────────────────────────────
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
                    text: qsTr("Plug it back in or reconnect over Bluetooth to adjust bindings, switches, and tuning.")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.mutedStrong
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }

        // ── Controller Identity & Status Header + Inline Input Path ─────────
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

                            RowLayout {
                                spacing: Tokens.s2
                                Kit.StatusDot {
                                    token: page.isLive ? "success"
                                         : page.isBound ? "warning"
                                         : "muted"
                                }
                                Label {
                                    text: page.isBound
                                          ? (String(page.detail.emulateName || "").length > 0
                                             ? qsTr("Bound to %1 as %2")
                                                   .arg(String(page.detail.boundLabel || qsTr("PC")))
                                                   .arg(String(page.detail.emulateName))
                                             : qsTr("Bound to %1")
                                                   .arg(String(page.detail.boundLabel || qsTr("PC"))))
                                          : (Boolean(page.detail.waitingForController)
                                             ? qsTr("Receiver waiting for controller")
                                             : qsTr("Not bound"))
                                    font.pixelSize: Tokens.textDetail
                                    color: page.isLive ? Theme.success : Theme.mutedStrong
                                }
                            }
                        }
                    }
                }

                // Inline Input path (Standard | Direct) at top of flow
                ColumnLayout {
                    visible: Boolean(page.detail.pathSupported) && !Boolean(page.detail.bluetooth)
                    Layout.fillWidth: true
                    spacing: Tokens.s3

                    Rectangle {
                        Layout.fillWidth: true
                        height: Theme.bandBorderWidth
                        color: Theme.outlineSubtle
                    }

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
                                id: pathToggle
                                small: true
                                enabled: !App.applyInFlight
                                options: [qsTr("Standard"), qsTr("Direct")]
                                value: (page.isBindable
                                        ? page.draftPath === "direct"
                                        : Boolean(page.detail.usbDirect) || String(page.detail.desiredPath) === "direct")
                                       ? qsTr("Direct") : qsTr("Standard")
                                onPicked: function (option) {
                                    const chosen = option === qsTr("Direct") ? "direct" : "standard";
                                    if (!page.isBindable) {
                                        App.setSlotPath(page.effectiveSlotId, chosen);
                                        page.revision += 1;
                                        return;
                                    }
                                    if (chosen === page.draftPath)
                                        return;
                                    page.draftPath = chosen;
                                    page.userEditedPath = true;
                                    draftHelper.choosePath(chosen);
                                    page.revision += 1;
                                }
                            }

                            Kit.DishButton {
                                visible: page.isBindable && page.draftPath === "direct"
                                text: qsTr("Not responding?")
                                variant: Kit.DishButton.Outline
                                size: Kit.DishButton.Small
                                onClicked: page.pushSubpage("pages/InputInspectorPage.qml",
                                                          qsTr("Controller inspector"),
                                                          { slotId: page.effectiveSlotId,
                                                            slotName: page.controllerName })
                            }
                        }
                    }

                    Kit.Callout {
                        visible: !Boolean(page.detail.verifiedModel) && page.draftPath === "direct"
                        tone: Kit.Callout.Warning
                        text: qsTr("Direct layout for this controller model is guessed rather than verified. Switch back to Standard if buttons or sticks look wrong.")
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ── Unified Binding Section (Destination + Emulate as + Live 12-Feature Matrix)
        GridLayout {
            visible: page.isBindable
            Layout.fillWidth: true
            columns: page.stacked ? 1 : 2
            columnSpacing: Tokens.s6
            rowSpacing: Tokens.sectionGap

            // Left Column: Destination ("Sends to") & Emulate as
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: page.stacked ? -1 : 1
                Layout.alignment: Qt.AlignTop
                spacing: Tokens.sectionGap

                // Destination ("Sends to")
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.SectionHeader {
                            label: qsTr("Sends to")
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
                            readonly property string optId: String(modelData.id || "")
                            readonly property string optKind: String(modelData.kind || "satellite")

                            Layout.fillWidth: true
                            idleFill: Theme.surface
                            showRadio: true
                            enabled: !Boolean(modelData.boundElsewhere)
                            selected: page.draftHostId === pcOpt.optId
                            dotToken: String(modelData.dotColor || "muted")
                            title: String(modelData.label || "")
                            metaText: page.destinationMetaText(modelData)
                            badgeText: page.destinationBadgeText(modelData)
                            badgeTone: page.destinationBadgeTone(modelData)
                            body: page.destinationBodyText(modelData)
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
                            readonly property int optType: Number(modelData.type !== undefined
                                                                  ? modelData.type : -1)
                            readonly property bool isRememberedChoice:
                                page.rememberedForPc && typeOpt.optType === page.savedPerPcType

                            Layout.fillWidth: true
                            idleFill: Theme.surface
                            showRadio: true
                            selected: page.draftType === typeOpt.optType
                            title: page.draftHostKind === "moonlight"
                                   ? page.moonlightTypeTitle(String(modelData.token || ""))
                                   : String(modelData.name || modelData.shortName || "")
                            badgeText: typeOpt.isRememberedChoice
                                       ? qsTr("Last used on %1").arg(page.selectedHostLabel)
                                       : ""
                            badgeTone: Kit.CapabilityChip.Ok
                            body: page.draftHostKind === "moonlight"
                                  ? page.moonlightTypeSummary(String(modelData.token || ""))
                                  : String(modelData.description || "")
                            onClicked: {
                                page.draftType = typeOpt.optType;
                                page.userEditedType = true;
                                page.revision += 1;
                            }
                        }
                    }
                }
            }

            // Right Column: Live 12-Feature Canonical Capability Preview
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: page.stacked ? -1 : 1
                Layout.alignment: Qt.AlignTop
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("What reaches your game") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.CapabilityTable {
                        rows: page.canonicalRows
                        compact: false
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ── THIS CONTROLLER (Immediate Switches & Tuning) ───────────────────
        ColumnLayout {
            visible: !page.isGone
            Layout.fillWidth: true
            spacing: Tokens.sectionGap

            Rectangle {
                Layout.fillWidth: true
                height: Theme.bandBorderWidth
                color: Theme.outlineSubtle
            }

            Kit.SectionHeader { label: qsTr("This controller") }

            // Family-accurate Trackpad / Touchpad Routing
            Kit.Card {
                visible: page.steamTrackpads !== "none" || Boolean(page.detail.hasTouchpad)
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
                        enabled: App.touchpadForwardingEnabled
                        onPicked: function (option) {
                            const idx = page.steamPickLabels.indexOf(option);
                            if (idx >= 0 && idx < page.steamPickTokens.length) {
                                App.setTrackpadPick(page.effectiveSlotId, page.steamPickTokens[idx]);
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
                        text: qsTr("Off in Settings (Touchpad forwarding disabled).")
                        Layout.fillWidth: true

                        Kit.DishButton {
                            text: qsTr("Settings")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: page.pushSubpage("pages/SettingsPage.qml",
                                                        qsTr("Settings"), {})
                        }
                    }
                }
            }

            // Immediate Feature Switches (Motion, Rumble, Mic, Speaker)
            Kit.Card {
                visible: Boolean(page.detail.hasMotion)
                         || Boolean(page.detail.hasRumble)
                         || Boolean(page.detail.hasMic)
                         || Boolean(page.detail.hasSpeaker)
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s5

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasMotion)
                        label: qsTr("Motion (gyro & accelerometer)")
                        description: App.motionForwardingEnabled
                            ? qsTr("Forward gyro and accelerometer samples from this controller.")
                            : qsTr("Off in Settings › Forwarded features.")
                        enabled: App.motionForwardingEnabled
                        checked: Boolean(page.detail.motionOn)
                        onToggled: function (checked) {
                            App.setMotionEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasRumble)
                        label: qsTr("Rumble")
                        description: App.rumbleForwardingEnabled
                            ? qsTr("Drive vibration motors on this controller from game feedback.")
                            : qsTr("Off in Settings › Forwarded features.")
                        enabled: App.rumbleForwardingEnabled
                        checked: Boolean(page.detail.rumbleOn)
                        onToggled: function (checked) {
                            App.setRumbleEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasMic)
                        label: qsTr("Microphone")
                        description: qsTr("Stream this controller’s built-in or headset microphone to the PC.")
                        checked: Boolean(page.detail.micOn)
                        onToggled: function (checked) {
                            App.setMicEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: Boolean(page.detail.hasSpeaker)
                        label: qsTr("Speaker & haptics")
                        description: qsTr("Play game audio and HD haptics through this controller’s speaker or headset jack.")
                        checked: Boolean(page.detail.speakerOn)
                        onToggled: function (checked) {
                            App.setSpeakerEnabled(page.effectiveSlotId, checked);
                            page.revision += 1;
                        }
                    }

                    Kit.Callout {
                        visible: (!App.motionForwardingEnabled && Boolean(page.detail.hasMotion))
                                 || (!App.rumbleForwardingEnabled && Boolean(page.detail.hasRumble))
                        tone: Kit.Callout.Info
                        text: qsTr("Some features are off globally in Settings › Forwarded features.")
                        Layout.fillWidth: true

                        Kit.DishButton {
                            text: qsTr("Open Settings")
                            variant: Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            onClicked: page.pushSubpage("pages/SettingsPage.qml",
                                                        qsTr("Settings"), {})
                        }
                    }
                }
            }

            // Tuning & Diagnostics Rows
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Dead zones")
                    subtitle: qsTr("Adjust stick and trigger dead zones for this controller.")
                    onClicked: page.pushSubpage("pages/DeadzoneSettingsPage.qml",
                                              qsTr("Dead zones"), {})
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    visible: Boolean(page.detail.remappable)
                    title: qsTr("Remap controls")
                    subtitle: qsTr("Reassign buttons, sticks, and triggers for raw joystick devices.")
                    onClicked: page.pushSubpage("pages/ControlsRemapPage.qml",
                                              qsTr("Configure controls"),
                                              { slotId: page.effectiveSlotId,
                                                slotName: page.controllerName })
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Input inspector & Check buttons")
                    subtitle: qsTr("Verify live inputs and test rumble, light bar, triggers, and audio.")
                    onClicked: page.pushSubpage("pages/InputInspectorPage.qml",
                                              qsTr("Input inspector"),
                                              { slotId: page.effectiveSlotId,
                                                slotName: page.controllerName })
                }
            }
        }
    }

    // ── Pinned Draft Action Footer ──────────────────────────────────────────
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
                    enabled: !App.applyInFlight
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
                    enabled: !App.applyInFlight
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
            { label: qsTr("Input path"), meta: page.draftPath, state: App.applyConnectionState },
            { label: qsTr("Destination"), meta: page.selectedHostLabel, state: App.applyDestinationState }
        ]
        cancellable: App.applyCancellable
        onCancelRequested: App.cancelApply()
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
            moonlightPairDialog.openFor(hostId, hostName);
        }
    }
    PairingDialog { id: satPairDialog }
    MoonlightPairDialog { id: moonlightPairDialog }
}
