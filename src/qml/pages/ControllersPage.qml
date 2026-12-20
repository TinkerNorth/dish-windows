// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Controllers destination — the inventory of pads: everything that belongs
// to the DEVICE, nothing that belongs to a binding. Binding writes all live on
// Home and in the setup wizard; the card's one binding-aware element is the
// `Bound · <host> ›` hand-off into the binding editor.

// Bound: the slot delegate references the outer `page` id and its `required`
// model props statically.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Controllers")
    readonly property bool needsLiveTelemetry: true

    // Rendered by AppShell, not by this body; the page owns only the wording.
    readonly property string headerTitle: qsTr("Controllers")
    // Each half is its own %n message: plural forms do not survive a join.
    readonly property string headerSub: qsTr("%n connected", "", App.slotCount)
                                        + " · " + qsTr("%n bound", "", App.boundSlotCount)
    readonly property string headerDot: App.slotCount > 0 ? "success" : "muted"

    // var-typed so the shell's dynamic `shellApi` resolves without lint warnings.
    property var hostShellApi: null
    readonly property var shellStack: StackView.view
    readonly property var shellApi: hostShellApi ? hostShellApi : (shellStack ? shellStack.shellApi : null)

    // At or under this charge the battery chip turns amber.
    readonly property int batteryLowLevel: 20

    // Pending target for D-71 live-unbind confirmation from a card context menu.
    property string pendingUnbindSlotId: ""
    property string pendingUnbindPadName: ""
    property string pendingUnbindHostLabel: ""

    function controllerContextMenu(row) {
        const raw = App.controllerContextMenuItems(
            row.bound, row.bindable, row.registering, row.micArmed, row.micMuted,
            row.pathSupported, row.desiredPath === "direct", row.claimInProgress);
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "open") label = qsTr("Open");
            else if (id === "bind") label = qsTr("Bind…");
            else if (id === "configure") label = qsTr("Configure");
            else if (id === "muteMic") label = qsTr("Mute microphone");
            else if (id === "unmuteMic") label = qsTr("Unmute microphone");
            else if (id === "useDirect") label = qsTr("Use Direct input");
            else if (id === "useStandard") label = qsTr("Use Standard input");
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
        const connId = String(detail.boundConnectionId || "");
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
            page.openControllerDetail(row.slotId, row.name);
        } else if (actionId === "bind" || actionId === "configure") {
            page.openBindingEditor(row.slotId);
        } else if (actionId === "muteMic" || actionId === "unmuteMic") {
            App.toggleSlotMicMute(row.slotId);
        } else if (actionId === "useDirect") {
            App.setSlotPath(row.slotId, "direct");
        } else if (actionId === "useStandard") {
            App.setSlotPath(row.slotId, "standard");
        } else if (actionId === "unbind") {
            if (row.live) {
                page.pendingUnbindSlotId = row.slotId;
                page.pendingUnbindPadName = row.name;
                page.pendingUnbindHostLabel = row.boundLabel;
                unbindConfirm.open();
            } else {
                page.unbindSlotWithUndo(row);
            }
        }
    }

    // LiveStat owns the one rate formatter in the app; the composed meta line
    // borrows this instance for it.
    Kit.LiveStat { id: rateFormat; visible: false }

    // Centred in the content viewport: the wrapper spans the ScrollView's
    // height, and with the list hidden it is the only laid-out child.
    Item {
        visible: App.slotCount === 0
        width: parent ? parent.width : implicitWidth
        height: page.contentItem.height

        Kit.EmptyState {
            anchors.centerIn: parent
            width: parent.width
            glyph: "dish-off"
            title: qsTr("No controllers connected")
            body: qsTr("Plug in an Xbox, PlayStation, or generic pad over USB or Bluetooth. Windows detects it and Dish lists it here automatically.")
            actionText: qsTr("Add a controller")
            showAction: true
            onActionRequested: if (page.shellApi) page.shellApi.openSetupWizard("")
        }
    }

    ColumnLayout {
        id: bodyColumn
        visible: App.slotCount > 0
        // D-080 Law 5: single-column ListView rows cap at contentMaxReading (680 px).
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : Tokens.contentMaxReading)
        spacing: Tokens.s5

        // Eligible USB Direct HID pads and wireless receivers (D-67, D-70).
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

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Connected") }
            Item { Layout.fillWidth: true }
            Kit.LiveStat { text: qsTr("%n connected", "", App.slotCount) }
        }

        // Single-Tab-stop roving card grid (D-65), full width per controller card.
        Kit.CardGrid {
            id: slotList
            Layout.fillWidth: true
            spacing: Tokens.s5

            Repeater {
                model: App.slotModel

                delegate: Kit.Card {
                    id: card
                    width: slotList.width > 0 ? slotList.width : bodyColumn.width

                    required property string slotId
                    required property string name
                    required property bool bound
                    required property string boundLabel
                    required property bool registering
                    required property bool live
                    required property string dotColor
                    required property bool bluetooth
                    required property bool remappable
                    required property bool hasMotion
                    required property bool hasTouchpad
                    required property bool hasLightbar
                    required property int batteryLevel
                    required property int batteryStatus
                    required property bool batteryKnown
                    required property int gamepadHz
                    required property bool gamepadHzLive
                    required property bool gamepadHzShown
                    required property int motionHz
                    required property bool motionHzShown
                    required property int pollHz
                    required property bool pollHzShown
                    required property string pathPhase
                    required property string desiredPath
                    required property bool pathSupported
                    required property bool claimInProgress
                    required property string directFailure
                    required property bool waitingForController
                    required property bool bindable
                    required property bool micArmed
                    required property bool micMuted

                    readonly property string pathNote:
                        pathSupported ? page.pathNoteText(pathPhase, directFailure,
                                                          waitingForController) : ""

                    focusPolicy: Qt.StrongFocus
                    hoverEnabled: true
                    showFocusRing: card.visualFocus
                    fillColor: cardLeftTap.pressed ? Qt.tint(Theme.surface, Theme.pressWash)
                             : cardHover.hovered ? Qt.tint(Theme.surface, Theme.hoverWash)
                             : Theme.surface
                    borderColor: cardHover.hovered ? Theme.outlineStrong : Theme.outline

                    Accessible.role: Accessible.ListItem
                    Accessible.name: card.bound
                                     ? qsTr("%1, bound to %2").arg(card.name).arg(card.boundLabel)
                                     : qsTr("%1, not bound").arg(card.name)

                    Keys.onReturnPressed: page.openControllerDetail(card.slotId, card.name)
                    Keys.onEnterPressed: page.openControllerDetail(card.slotId, card.name)
                    Keys.onSpacePressed: page.openControllerDetail(card.slotId, card.name)
                    Keys.onPressed: function (event) {
                        if (event.key === Qt.Key_Menu
                                || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                            cardMenu.popup(Tokens.s6, card.height - Tokens.s6);
                            event.accepted = true;
                        }
                    }

                    HoverHandler {
                        id: cardHover
                        cursorShape: Qt.ArrowCursor
                    }

                    Item {
                        anchors.fill: parent
                        z: -1

                        TapHandler {
                            id: cardLeftTap
                            acceptedButtons: Qt.LeftButton
                            onTapped: page.openControllerDetail(card.slotId, card.name)
                        }

                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            onTapped: function (eventPoint) {
                                cardMenu.popup(eventPoint.position.x, eventPoint.position.y);
                            }
                        }
                    }

                    Kit.DishContextMenu {
                        id: cardMenu
                        itemsProvider: function () {
                            return page.controllerContextMenu(card);
                        }
                        onActionTriggered: function (actionId) {
                            page.runControllerContextAction(card, actionId);
                        }
                    }

                // A Qt layout skips hidden items AND their spacing, so the
                // registering variant really replaces the card rather than
                // leaving a gap where the other bands were.
                contentItem: ColumnLayout {
                    spacing: Tokens.s5

                    RowLayout {
                        visible: card.registering
                        Layout.fillWidth: true
                        spacing: Tokens.s6

                        Kit.BrandGlyph {
                            // The shipped `*-animated` SVGs carry no <animate>
                            // element, so the bar below is the transient.
                            glyph: "dish"
                            Layout.preferredWidth: Tokens.glyphLg
                            Layout.preferredHeight: Tokens.glyphLg
                            Layout.alignment: Qt.AlignVCenter
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                text: card.name
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Label {
                                text: qsTr("Registering controller…")
                                color: Theme.mutedStrong
                                font.pixelSize: Tokens.textDetail
                            }
                        }
                    }
                    Kit.DishProgressBar {
                        visible: card.registering
                        indeterminate: true
                        Layout.fillWidth: true
                    }

                    GridLayout {
                        visible: !card.registering
                        Layout.fillWidth: true
                        columns: card.availableWidth < Math.round(580 * Tokens.textScale) ? 1 : 2
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s2

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.StatusDot {
                                token: card.dotColor
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                text: card.name
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }

                        Flow {
                            Layout.fillWidth: card.availableWidth < Math.round(580 * Tokens.textScale)
                            Layout.alignment: Qt.AlignVCenter
                            spacing: Tokens.s4

                            Kit.LiveStat {
                                live: card.live
                                text: page.metaText(card)
                            }

                            Kit.DishButton {
                                visible: card.bound
                                text: qsTr("Bound · %1 ›").arg(card.boundLabel)
                                variant: Kit.DishButton.Outline
                                size: Kit.DishButton.Small
                                onClicked: page.openBindingEditor(card.slotId)
                            }
                            // A card that carries no binding (a receiver's) is neither.
                            Kit.LiveStat {
                                visible: !card.bound && card.bindable
                                text: qsTr("not bound")
                            }
                        }
                    }

                    Flow {
                        visible: !card.registering
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.CapabilityChip {
                            text: card.hasMotion ? qsTr("Gyro") : qsTr("No gyro")
                            tone: card.hasMotion ? Kit.CapabilityChip.Present
                                                 : Kit.CapabilityChip.Absent
                        }
                        Kit.CapabilityChip {
                            text: card.hasTouchpad ? qsTr("Touchpad") : qsTr("No touchpad")
                            tone: card.hasTouchpad ? Kit.CapabilityChip.Present
                                                   : Kit.CapabilityChip.Absent
                        }
                        // Named only when present: "no lightbar" is the normal
                        // case, not a finding.
                        Kit.CapabilityChip {
                            visible: card.hasLightbar
                            text: qsTr("Lightbar")
                            tone: Kit.CapabilityChip.Present
                        }
                        // On a Bluetooth pad a status-4 ("wired") reading is the
                        // HOST battery substitute, and would contradict the
                        // wireless link — drop it rather than show it.
                        Kit.CapabilityChip {
                            visible: card.batteryKnown
                                     && !(card.bluetooth && card.batteryStatus === 4)
                            text: page.batteryLabel(card.batteryLevel, card.batteryStatus)
                            tone: page.batteryLow(card.batteryLevel, card.batteryStatus)
                                  ? Kit.CapabilityChip.Low : Kit.CapabilityChip.Neutral
                        }

                        // The mic state, LOCAL truth, shown only where the
                        // slot's descriptor actually claims a microphone — a
                        // mute over no mic is dead chrome. A button, not a
                        // chip: mute is a live control, and the pad's own mute
                        // button lands on the same state so the two can never
                        // disagree.
                        Kit.DishButton {
                            visible: card.micArmed
                            text: card.micMuted ? qsTr("Mic muted") : qsTr("Mic live")
                            variant: card.micMuted ? Kit.DishButton.Primary
                                                   : Kit.DishButton.Outline
                            size: Kit.DishButton.Small
                            Accessible.name: card.micMuted
                                             ? qsTr("Microphone muted, click to unmute")
                                             : qsTr("Microphone live, click to mute")
                            onClicked: App.toggleSlotMicMute(card.slotId)
                        }

                        Kit.LiveStat {
                            visible: card.motionHzShown
                            live: card.live
                            text: qsTr("Motion %1 Hz").arg(card.motionHz)
                        }
                        Kit.LiveStat {
                            visible: card.pollHzShown
                            live: card.live && card.pathPhase === "direct"
                            text: qsTr("Poll %1 Hz").arg(card.pollHz)
                        }
                    }

                    GridLayout {
                        visible: !card.registering
                        Layout.fillWidth: true
                        columns: card.availableWidth < Math.round(640 * Tokens.textScale) ? 1 : 2
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s3

                        Flow {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignVCenter
                            spacing: Tokens.s4

                            Kit.DishButton {
                                text: qsTr("Dead zones…")
                                variant: Kit.DishButton.Outline
                                onClicked: page.openDeadzones()
                            }
                            // Raw-DirectInput pads only: slotRemap() returns {} for
                            // anything SDL already maps.
                            Kit.DishButton {
                                visible: card.remappable
                                text: qsTr("Remap…")
                                variant: Kit.DishButton.Outline
                                onClicked: page.openRemap(card.slotId, card.name)
                            }
                        }

                        // Hidden entirely, never disabled, for a pad the raw-HID
                        // path cannot claim (a Bluetooth pad never can).
                        Flow {
                            visible: card.pathSupported
                            Layout.fillWidth: card.availableWidth < Math.round(640 * Tokens.textScale)
                            Layout.alignment: Qt.AlignVCenter
                            spacing: Tokens.s4

                            Kit.Eyebrow {
                                mutedTone: true
                                text: qsTr("Input path")
                            }
                            // Two segments only: `auto` is a setSlotPath INPUT and
                            // never appears in desiredPath, so it is never offered.
                            Kit.SegmentedControl {
                                small: true
                                busy: card.claimInProgress
                                options: [qsTr("Standard"), qsTr("Direct")]
                                value: card.desiredPath === "direct" ? qsTr("Direct")
                                                                     : qsTr("Standard")
                                onPicked: function(option) {
                                    App.setSlotPath(card.slotId,
                                                    option === qsTr("Direct") ? "direct"
                                                                              : "standard");
                                }
                            }
                        }
                    }

                    // Every path failure is an inline reason. Never a toast.
                    RowLayout {
                        visible: !card.registering && card.pathSupported
                                 && (card.claimInProgress || card.pathNote.length > 0)
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.DishProgressBar {
                            visible: card.claimInProgress
                            indeterminate: true
                            Layout.preferredWidth: Tokens.s11 * 2
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Label {
                            visible: card.claimInProgress
                            text: qsTr("Claiming controller…")
                            color: Theme.mutedStrong
                            font.pixelSize: Tokens.textDetail
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Label {
                            visible: !card.claimInProgress && card.pathNote.length > 0
                            text: card.pathNote
                            color: page.pathNoteIsError(card.pathPhase, card.directFailure)
                                   ? Theme.error : Theme.warning
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignVCenter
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
            unbindConfirm.close();
            if (page.pendingUnbindSlotId.length > 0)
                App.unbindSlot(page.pendingUnbindSlotId);
        }
    }

    // Pinned outside the scroller so it holds while the slot list moves.
    footer: Item {
        implicitHeight: telemetryFlow.implicitHeight + Tokens.s8

        Flow {
            id: telemetryFlow
            x: Tokens.pagePadding
            y: Tokens.s0
            width: Math.min(Tokens.contentMaxReading,
                            Math.max(0, (parent ? parent.width : 0) - 2 * Tokens.pagePadding))
            spacing: Tokens.s6

            Kit.LiveStat {
                text: qsTr("%n connected", "", App.slotCount)
                      + " · " + qsTr("%n bound", "", App.boundSlotCount)
            }
            Kit.LiveStat {
                text: qsTr("events/s %1   sends/s %2")
                          .arg(App.eventsPerSec).arg(App.sendsPerSec)
            }
            Kit.LiveStat {
                text: qsTr("total %1").arg(App.totalSent)
            }
        }
    }

    function openControllerDetail(slotId, slotName) {
        if (!page.shellApi)
            return;
        page.shellApi.openControllerDetail(slotId, slotName);
    }

    function openBindingEditor(slotId) {
        if (!page.shellApi)
            return;
        page.shellApi.openBindingEditor(slotId, "");
    }

    // Needs slotId / slotName BEFORE load — pushDetail's initial-property map.
    function openRemap(slotId, slotName) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("ControlsRemapPage.qml"),
                                 qsTr("Configure controls"),
                                 { slotId: slotId, slotName: slotName });
    }

    function openDeadzones() {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("DeadzoneSettingsPage.qml"),
                                 qsTr("Dead zones & motion"), {});
    }

    function metaText(row) {
        var parts = [];
        parts.push(row.bluetooth ? qsTr("Bluetooth") : qsTr("USB"));
        if (row.gamepadHzShown) {
            var rate = rateFormat.rateText(row.gamepadHz, row.gamepadHzLive);
            if (rate.length > 0)
                parts.push(rate);
        }
        return parts.join(" · ");
    }

    // Wire status codes: 2=charging, 3=full, 4=wired.
    function batteryLabel(level, status) {
        if (status === 4) { return qsTr("Battery wired"); }
        if (status === 2) { return qsTr("Battery %1% ↑").arg(level); }
        if (status === 3) { return qsTr("Battery full"); }
        return qsTr("Battery %1%").arg(level);
    }
    function batteryLow(level, status) {
        return level <= page.batteryLowLevel && status !== 2;
    }

    // The inline note for the non-happy path states; empty for the steady
    // routed / direct / claiming ones.
    function pathNoteText(phase, failure, waitingForController) {
        if (waitingForController) {
            return qsTr("Dish is reading this receiver directly. Turn on a controller paired with it.");
        }
        if (phase === "needsReplug") {
            return qsTr("Unplug and replug the controller to finish switching.");
        }
        if (phase === "restoreStuck") {
            return qsTr("Standard mode isn’t responding. Switch to Direct, retry, or replug.");
        }
        if (failure === "permissionDenied") {
            return qsTr("Direct access denied. Another app owns this device.");
        }
        if (failure === "busy") {
            return qsTr("Direct claim is busy. Another app or driver holds the device.");
        }
        if (failure === "initFailed") {
            return qsTr("Direct read nothing it could use from the controller, so it stays on Standard.");
        }
        if (failure === "dropped") {
            return qsTr("The device dropped during the claim. A replug is needed.");
        }
        return "";
    }
    // Phase notes are warning-toned; only a claim failure reads as an error.
    function pathNoteIsError(phase, failure) {
        return phase !== "needsReplug" && phase !== "restoreStuck"
               && failure.length > 0;
    }
}
