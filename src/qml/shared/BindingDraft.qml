// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The in-flight binding: the UI's one deliberate piece of domain state, living
// exactly as long as the page that instantiates it (no persistence — two
// unbound pads are two independent wizard runs). Both editors instantiate THIS
// file, which is also why whyFor() lives here: the same pad must never get two
// different explanations of why its gyro is dead. Nothing here writes.
//
// REACTIVITY: a JS call is not a binding dependency. Every binding that calls
// capabilityRows() / rowsFor() / annotate() must also read `revision`, bumped
// by every mutator and by the owning page when something the solver reads
// (the type catalog, the radio) moves.

import QtQml
// For the App singleton whyFor() consults; see capabilityRows() below.
import Dish.Chrome

QtObject {
    id: draft

    property string slotId: ""
    property string hostId: ""
    property string hostKind: "satellite" // "satellite" | "bluetooth" | "moonlight"
    property int type: -1                 // -1 = unresolved; never guessed
    property string desiredPath: "standard" // "standard" | "direct" — never "auto"
    property bool motionOn: true
    property bool rumbleOn: true
    // The stores' defaults, restated: mic OFF until asked (privacy), speaker ON.
    property bool micOn: false
    property bool speakerOn: true
    property int touchpadMode: 0          // 0 off · 1 pad · 2 mouse
    // "none" | "2015" | "2026": a Steam Controller slot's surface follows its own
    // trackpad pick, never the host's touchpad routing.
    property string steamTrackpads: "none"
    // What Apply sends instead for a binding that cannot carry the touchpad.
    readonly property int touchpadKeep: -1

    // The solver vends tokens only, but every failure line names something.
    property string padName: ""
    property string hostName: ""
    property string typeName: ""
    // Raw-HID claimable, so "switch to Direct" is advice and not a dead end.
    property bool padClaimable: false

    // The app this binding will start on a Moonlight host, empty when it will
    // join one that is already running or start whatever the host lists first.
    // The app belongs to the SESSION, so only the binding that creates one picks
    // it and every later binding inherits it.
    property string appId: ""
    property string appName: ""
    // The catalog fetch failed outright — a Pending row is a retry, not a wait.
    property bool catalogFailed: false

    // See REACTIVITY above.
    property int revision: 0

    signal changed()

    readonly property bool hasInput: draft.slotId.length > 0
    readonly property bool hasDestination: draft.hostId.length > 0
    // A Bluetooth destination is Windows' own gamepad layer: there is no
    // catalog and so no type to resolve.
    readonly property bool hostIsBluetooth: draft.hostKind === "bluetooth"
    readonly property bool hostIsMoonlight: draft.hostKind === "moonlight"
    // A Moonlight type comes from a table rather than a catalog, and Auto is
    // 0xFF rather than a small index, so it is resolved the moment a host is
    // picked and never Pending.
    readonly property bool hasType: draft.hostIsBluetooth
                                    || (draft.hostIsMoonlight && draft.type !== -1)
                                    || draft.type >= 0
    readonly property bool complete: draft.hasInput && draft.hasDestination && draft.hasType

    // The type step compares three of these side by side without committing.
    function rowsFor(candidateType) {
        if (draft.slotId.length === 0)
            return [];
        return App.setup.capabilityForCandidate(draft.slotId, candidateType, draft.hostKind,
                                          draft.hostId, draft.desiredPath, draft.motionOn,
                                          draft.rumbleOn, draft.touchpadMode, draft.micOn,
                                          draft.speakerOn);
    }

    function capabilityRows() {
        return draft.rowsFor(draft.type);
    }

    function canonicalRowsFor(candidateType) {
        if (draft.slotId.length === 0)
            return [];
        return App.setup.canonicalCapabilityForCandidate(draft.slotId, candidateType, draft.hostKind,
                                                   draft.hostId, draft.desiredPath, draft.motionOn,
                                                   draft.rumbleOn, draft.touchpadMode, draft.micOn,
                                                   draft.speakerOn);
    }

    function canonicalCapabilityRows() {
        return draft.canonicalRowsFor(draft.type);
    }

    // Adds the display fields Kit.CapabilityTable expects. `includeWhy` is
    // false for the compact table, which has no room for a reason line.
    function annotate(rows, includeWhy) {
        const out = [];
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i];
            row.name = draft.featureName(row.feature);
            row.why = includeWhy ? draft.whyFor(row) : "";
            out.push(row);
        }
        return out;
    }

    function verdictOf(rows, feature) {
        for (let i = 0; i < rows.length; ++i) {
            if (rows[i].feature === feature)
                return rows[i].verdict;
        }
        return "pending";
    }

    // Do the four layers carry it at all, ignoring the user gate? Pending is
    // "not read yet", never "no" — an unresolved catalog must not destroy a
    // choice the user already made.
    function layersCarry(rows, feature) {
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i];
            if (row.feature !== feature)
                continue;
            if (row.verdict === "pending")
                return true;
            return row.inOk && row.linkOk && row.typeOk && row.hostOk;
        }
        return true;
    }

    // The draft's number for a choice the host's pick reads as ("off" | "pad" |
    // "mouse"): the inverse of the numbering Apply reads back.
    function touchpadModeForChoice(choice) {
        if (choice === "pad")
            return 1;
        if (choice === "mouse")
            return 2;
        return 0;
    }

    // The pick is the host's, shared by every pad bound there, so a binding
    // that carries neither the touchpad nor the mouse keeps it rather than
    // writing the Off its draft collapsed to.
    function touchpadModeToApply() {
        if (draft.steamTrackpads !== "none")
            return draft.touchpadKeep;
        const rows = draft.capabilityRows();
        const carried = draft.layersCarry(rows, "touchpad") || draft.layersCarry(rows, "mouse");
        return carried ? draft.touchpadMode : draft.touchpadKeep;
    }

    // Offered only where every layer carries it, so no editor offers a routing
    // the runtime would turn off.
    function offersMouse(rows) {
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i];
            if (row.feature === "mouse")
                return row.inOk && row.linkOk && row.typeOk && row.hostOk;
        }
        return false;
    }

    function featureName(feature) {
        switch (feature) {
        case "gamepad":
            return qsTr("Buttons & sticks");
        case "triggers":
            return qsTr("Analog triggers");
        case "motion":
            return qsTr("Gyro");
        case "touchpad":
            return qsTr("Touchpad");
        case "mouse":
            return qsTr("Mouse");
        case "rumble":
            return qsTr("Rumble");
        case "triggerRumble":
            return qsTr("Trigger rumble");
        case "lightbar":
            return qsTr("Lightbar");
        case "triggerEffects":
            return qsTr("Adaptive triggers");
        case "playerLeds":
            return qsTr("Player LEDs");
        case "mic":
            return qsTr("Microphone");
        case "micLed":
            return qsTr("Mic LED");
        case "speaker":
            return qsTr("Controller sound");
        case "hapticAudio":
            return qsTr("Haptic audio");
        case "extendedButtons":
            return qsTr("Extra buttons");
        }
        return feature;
    }

    // The lowercase noun the failure sentences read as "<x> has no <noun>".
    function featureNoun(feature) {
        switch (feature) {
        case "gamepad":
            return qsTr("buttons or sticks");
        case "triggers":
            return qsTr("analog triggers");
        case "motion":
            return qsTr("gyro");
        case "touchpad":
            return qsTr("touchpad");
        case "mouse":
            return qsTr("mouse control");
        case "rumble":
            return qsTr("rumble motors");
        case "triggerRumble":
            return qsTr("trigger rumble motors");
        case "lightbar":
            return qsTr("lightbar");
        case "triggerEffects":
            return qsTr("adaptive triggers");
        case "playerLeds":
            return qsTr("player LEDs");
        case "mic":
            return qsTr("microphone");
        case "micLed":
            return qsTr("microphone mute LED");
        case "speaker":
            return qsTr("speaker");
        case "hapticAudio":
            return qsTr("haptic audio");
        case "extendedButtons":
            return qsTr("extra buttons");
        }
        return feature;
    }

    // Name the FIRST failing layer and what to do about it. An available row
    // returns "" — there is nothing to explain.
    function whyFor(row) {
        if (row.verdict === "pending") {
            if (draft.hostId.length === 0)
                return qsTr("Waiting on a destination.");
            if (draft.catalogFailed)
                return qsTr("Couldn’t read the catalog from %1. Retry to resolve it.")
                          .arg(draft.hostName);
            return qsTr("Resolving from %1’s catalog…").arg(draft.hostName);
        }
        if (row.verdict === "off") {
            if (row.feature === "motion" && !App.controllers.motionForwardingEnabled)
                return qsTr("Turned off globally in Settings.");
            if ((row.feature === "rumble" || row.feature === "triggerRumble" || row.feature === "hapticAudio")
                && !App.controllers.rumbleForwardingEnabled)
                return qsTr("Turned off globally in Settings.");
            if ((row.feature === "touchpad" || row.feature === "mouse") && !App.controllers.touchpadForwardingEnabled)
                return qsTr("Turned off globally in Settings.");
            if (row.feature === "lightbar" && !App.controllers.lightbarFollowGame)
                return qsTr("Turned off globally in Settings.");
            if (row.feature === "touchpad" && draft.touchpadMode === 2)
                return qsTr("Routed to mouse instead.");
            return qsTr("Turned off for this binding.");
        }
        if (row.verdict !== "unavailable" || !row.hasFailingLayer)
            return "";

        switch (row.failingLayer) {
        case "input":
            if (row.feature === "mouse")
                return qsTr("No touchpad on this controller to drive a mouse.");
            return qsTr("%1 has no %2.").arg(draft.padName).arg(draft.featureNoun(row.feature));
        case "link":
            if (row.feature === "mouse")
                return qsTr("Dish can’t use the touchpad as a mouse.");
            // Which path refuses depends on the feature: Standard reaches the
            // adaptive triggers and the player LEDs only through SDL's own
            // DualSense driver, and Direct always can. Naming the wrong one
            // sends the user to switch the connection the wrong way — and a
            // pad with no Direct to switch to (Bluetooth) gets the reason
            // instead of a path it cannot take.
            if (draft.desiredPath === "direct")
                return qsTr("Direct mode can’t drive it. Switch the connection to Standard.");
            if (!draft.padClaimable)
                return qsTr("The driver this controller is on can’t drive it.");
            return qsTr("Standard mode can’t drive it. Switch the connection to Direct.");
        case "type":
            return qsTr("%1 doesn’t carry %2.").arg(draft.typeName)
                                               .arg(draft.featureNoun(row.feature));
        case "host":
            if (draft.hostIsBluetooth)
                return qsTr("A Bluetooth host has no channel for it. Bind to a Satellite host.");
            if (row.feature === "mouse")
                return qsTr("%1 doesn’t advertise mouse control.").arg(draft.hostName);
            return qsTr("%1 doesn’t advertise %2.").arg(draft.hostName)
                                                   .arg(draft.featureNoun(row.feature));
        }
        return "";
    }

    // Sanitise the DRAFT, not the render: a touchpad mode the candidate cannot
    // carry collapses to Off here, or a mode the user saw as Off ships and
    // resurrects later. Runs after every host / type / path change.

    function sanitize() {
        const rows = draft.capabilityRows();
        let mode = draft.touchpadMode;
        if (mode === 1 && !draft.layersCarry(rows, "touchpad"))
            mode = 0;
        if (mode === 2 && !draft.layersCarry(rows, "mouse"))
            mode = 0;
        if (mode !== draft.touchpadMode)
            draft.touchpadMode = mode;
        draft.revision += 1;
        draft.changed();
    }

    function chooseInput(id, name, path, claimable) {
        draft.slotId = id;
        draft.padName = name;
        draft.desiredPath = path;
        draft.padClaimable = claimable;
        draft.sanitize();
    }

    function choosePath(path) {
        draft.desiredPath = path;
        draft.sanitize();
    }

    function chooseDestination(id, name, kind) {
        draft.hostId = id;
        draft.hostName = name;
        draft.hostKind = kind;
        // A different host means a different catalog: the old type is a guess
        // until the new catalog resolves it.
        draft.type = -1;
        draft.typeName = "";
        // And a different host runs a different session, so the app it would
        // start is not this host's to inherit.
        draft.appId = "";
        draft.appName = "";
        // A satellite's touchpad pick is its own, so the draft starts from what
        // the host already forwards: starting from Off would quietly turn its
        // touch off on Apply.
        if (kind === "satellite")
            draft.touchpadMode = draft.touchpadModeForChoice(App.controllers.touchpadModeFor(id));
        draft.sanitize();
    }

    // The app the session this binding creates should run. Empty is a real
    // answer: the host starts whatever it lists first.
    function chooseApp(id, name) {
        draft.appId = id;
        draft.appName = name;
        draft.sanitize();
    }

    function chooseType(candidateType, name) {
        draft.type = candidateType;
        draft.typeName = name;
        draft.sanitize();
    }

    function setMotion(on) {
        draft.motionOn = on;
        draft.sanitize();
    }

    function setRumble(on) {
        draft.rumbleOn = on;
        draft.sanitize();
    }

    function setMic(on) {
        draft.micOn = on;
        draft.sanitize();
    }

    function setSpeaker(on) {
        draft.speakerOn = on;
        draft.sanitize();
    }

    function setTouchpad(mode) {
        draft.touchpadMode = mode;
        draft.sanitize();
    }
}
