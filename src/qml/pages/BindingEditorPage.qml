// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// BindingEditorPage — Dish 1.0 M-2 drafted binding editor (D-5, D-66, D-70, D-71).
// Edits ONLY Destination and Emulate-as type, with per-PC memory ("Last used on <PC>"),
// the canonical 12-feature CapabilityTable, ApplyOverlay surfacing real receiver
// failures (backendUnavailable, replugFailed, HTTP 503), and N-14 dirty leave guard.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: qsTr("Configure binding")

    property string slotId: ""
    property string initialHostId: ""
    property int revision: 0

    property string draftHostId: ""
    property string draftHostKind: "satellite"
    property int draftType: -1
    property string initialSavedHostId: ""
    property int initialSavedType: -1
    property string applyErrorTitle: ""
    property string applyErrorDetail: ""
    property var pendingLeaveAction: null

    readonly property var slotInfo: page.revision >= 0 ? App.slotDetail(page.slotId) : ({})
    readonly property var pcChoices: page.revision >= 0 ? App.unifiedPcCards() : []
    readonly property bool dirty: page.draftHostId !== page.initialSavedHostId
                                  || page.draftType !== page.initialSavedType
    // N-14 leave guard read by AppShell.requestNavigation()
    readonly property bool blocksLeave: page.dirty && !App.applyInFlight

    readonly property string headerTitle: qsTr("Configure binding")
    readonly property string headerSub: String(page.slotInfo.name || "")

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    // D-080 Law 5: activate 2-column side-by-side against pre-inset content
    // pane width (>= 720 px at 1.0x), so widening past 993 px stays
    // monotonically 2-column while narrow or scaled panes stack cleanly.
    readonly property bool stacked: page.width < Math.round(720 * Tokens.textScale)

    BindingDraft {
        id: draftHelper
        slotId: page.slotId
        hostId: page.draftHostId
        hostKind: page.draftHostKind
        type: page.draftType
        desiredPath: String(page.slotInfo.desiredPath || "standard")
        motionOn: Boolean(page.slotInfo.motionOn)
        rumbleOn: Boolean(page.slotInfo.rumbleOn)
        micOn: Boolean(page.slotInfo.micOn)
        speakerOn: Boolean(page.slotInfo.speakerOn)
        touchpadMode: draftHelper.touchpadModeForChoice(String(page.slotInfo.touchpadMode || "pad"))
        padName: String(page.slotInfo.name || "")
        hostName: page.selectedHostLabel
    }

    readonly property string selectedHostLabel: {
        for (let i = 0; i < page.pcChoices.length; ++i) {
            if (String(page.pcChoices[i].id) === page.draftHostId)
                return String(page.pcChoices[i].label || "");
        }
        return "";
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
                                            && App.hasPerPcEmulateMemory(page.draftHostId, page.slotId)

    // Canonical 12-feature capability rows in exact D-70 order
    readonly property var canonicalRows: {
        void page.revision;
        if (page.slotId.length === 0)
            return [];
        const raw = App.canonicalCapabilityForCandidate(
            page.slotId, page.draftType, page.draftHostKind, page.draftHostId,
            draftHelper.desiredPath, draftHelper.motionOn, draftHelper.rumbleOn,
            draftHelper.touchpadMode, draftHelper.micOn, draftHelper.speakerOn);
        return draftHelper.annotate(raw, true);
    }

    function requestLeave(action) {
        if (!page.blocksLeave) {
            action();
            return;
        }
        page.pendingLeaveAction = action;
        leaveGuardDialog.open();
    }

    function selectHost(hostId, kind) {
        page.draftHostId = hostId;
        page.draftHostKind = kind;
        page.applyErrorTitle = "";
        page.applyErrorDetail = "";
        if (kind === "moonlight") {
            page.draftType = App.moonlightBindingType(page.slotId);
        } else {
            App.refreshEmulateForHost(hostId);
            page.draftType = App.emulateCurrentTypeForHost(hostId, page.slotId);
        }
        page.revision += 1;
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

    function commitApply() {
        page.applyErrorTitle = "";
        page.applyErrorDetail = "";
        applyOverlay.open();
        App.applyBinding(
            page.slotId, page.draftHostId, page.draftType,
            draftHelper.desiredPath, draftHelper.motionOn, draftHelper.rumbleOn,
            draftHelper.touchpadModeToApply(), draftHelper.micOn, draftHelper.speakerOn);
    }

    Component.onCompleted: {
        const currentHost = page.initialHostId.length > 0
                            ? page.initialHostId
                            : String(page.slotInfo.boundConnectionId || "");
        const currentKind = currentHost.length > 0 && App.isMoonlightHost(currentHost)
                            ? "moonlight" : "satellite";
        if (currentHost.length > 0) {
            page.selectHost(currentHost, currentKind);
        } else if (page.pcChoices.length > 0) {
            page.selectHost(String(page.pcChoices[0].id || ""),
                            String(page.pcChoices[0].kind || "satellite"));
        }
        page.initialSavedHostId = page.draftHostId;
        page.initialSavedType = page.draftType;
    }

    Connections {
        target: App
        function onStateChanged() { page.revision += 1; }
        function onEmulateStateChanged() { page.revision += 1; }
        function onForwardedFeaturesChanged() { page.revision += 1; }
        function onApplyFinished(ok, reasonToken, directFellBack) {
            applyOverlay.close();
            if (ok) {
                page.initialSavedHostId = page.draftHostId;
                page.initialSavedType = page.draftType;
                if (page.shellApi) {
                    page.shellApi.toast(
                        directFellBack
                            ? qsTr("Bound to %1 (fell back to Standard path).").arg(page.selectedHostLabel)
                            : qsTr("Bound to %1.").arg(page.selectedHostLabel),
                        directFellBack ? "warning" : "success");
                }
                if (page.shellStack && page.shellStack.depth > 1)
                    page.shellStack.pop();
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
        id: editorBody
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

        GridLayout {
            Layout.fillWidth: true
            columns: page.stacked ? 1 : 2
            columnSpacing: Tokens.sectionGap
            rowSpacing: Tokens.sectionGap

            // ── Left column: Destination PC + Emulate as ────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: page.stacked ? -1 : 1
                Layout.alignment: Qt.AlignTop
                spacing: Tokens.sectionGap

                // ── Destination PC picker ───────────────────────────────────
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.SectionHeader {
                        glyph: "satellite"
                        label: qsTr("Destination PC")
                    }

                    Repeater {
                        model: page.pcChoices
                        delegate: Kit.OptionCard {
                            id: pcOpt
                            required property var modelData
                            readonly property string optId: String(modelData.id || "")
                            readonly property string optKind: String(modelData.kind || "satellite")
                            readonly property int cap: App.hostSlotCapacityFor(optId)
                            readonly property int used: App.hostBoundSlotCount(optId) + App.hostOtherSlotCount(optId)
                            readonly property int freeSlots: Math.max(0, cap - used)

                            Layout.fillWidth: true
                            title: String(modelData.label || "")
                            body: qsTr("%1 · %2 of %3 slots used · %n free", "", pcOpt.freeSlots)
                                .arg(pcOpt.optKind === "moonlight" ? qsTr("Moonlight") : qsTr("Satellite"))
                                .arg(pcOpt.used).arg(pcOpt.cap)
                            selected: page.draftHostId === pcOpt.optId
                            onClicked: page.selectHost(pcOpt.optId, pcOpt.optKind)
                        }
                    }
                }

                // ── Emulate as (with D-5 per-PC memory note) ────────────────
                ColumnLayout {
                    visible: page.draftHostId.length > 0
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s3
                        Kit.SectionHeader { label: qsTr("Emulate as") }
                        Kit.CapabilityChip {
                            visible: page.rememberedForPc
                            text: qsTr("Last used on %1").arg(page.selectedHostLabel)
                            tone: Kit.CapabilityChip.Present
                        }
                    }

                    Repeater {
                        model: page.typeOptions
                        delegate: Kit.OptionCard {
                            id: typeOpt
                            required property var modelData
                            readonly property int optType: Number(modelData.type !== undefined ? modelData.type : -1)

                            Layout.fillWidth: true
                            title: page.draftHostKind === "moonlight"
                                   ? page.moonlightTypeTitle(String(modelData.token || ""))
                                   : String(modelData.name || "")
                            body: page.draftHostKind === "moonlight"
                                  ? qsTr("Moonlight virtual controller")
                                  : String(modelData.description || "")
                            selected: page.draftType === typeOpt.optType
                            onClicked: {
                                page.draftType = typeOpt.optType;
                                page.revision += 1;
                            }
                        }
                    }
                }
            }

            // ── Right column: Live 12-Feature Canonical Capability Matrix (D-70)
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: page.stacked ? -1 : 1
                Layout.alignment: Qt.AlignTop
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("What carries (12 features)") }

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

        // ── Footer Save / Cancel ────────────────────────────────────────────
        Flow {
            Layout.alignment: Qt.AlignRight
            Layout.maximumWidth: editorBody.width
            spacing: Tokens.s4

            Kit.DishButton {
                text: qsTr("Cancel")
                variant: Kit.DishButton.Outline
                onClicked: page.requestLeave(function () {
                    if (page.shellStack && page.shellStack.depth > 1)
                        page.shellStack.pop();
                })
            }

            Kit.DishButton {
                text: qsTr("Apply binding")
                variant: Kit.DishButton.Primary
                enabled: page.draftHostId.length > 0 && page.draftType >= 0 && !App.applyInFlight
                onClicked: page.commitApply()
            }
        }
    }

    Kit.ApplyOverlay {
        id: applyOverlay
        steps: [
            { label: qsTr("Connection"), meta: draftHelper.desiredPath, state: App.applyConnectionState },
            { label: qsTr("Destination"), meta: page.selectedHostLabel, state: App.applyDestinationState }
        ]
        cancellable: App.applyCancellable
        onCancelRequested: App.cancelApply()
    }

    Kit.ConfirmDialog {
        id: leaveGuardDialog
        eyebrow: qsTr("Unsaved changes")
        heading: qsTr("Discard binding changes?")
        bodyText: qsTr("Your changes to destination or emulated controller type haven’t been applied yet.")
        acceptText: qsTr("Discard")
        rejectText: qsTr("Keep editing")
        destructiveAccept: true
        onAccepted: {
            leaveGuardDialog.close();
            page.initialSavedHostId = page.draftHostId;
            page.initialSavedType = page.draftType;
            const fn = page.pendingLeaveAction;
            page.pendingLeaveAction = null;
            if (typeof fn === "function")
                fn();
        }
        onRejected: {
            page.pendingLeaveAction = null;
        }
    }
}
