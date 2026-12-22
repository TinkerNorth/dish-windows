// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The single owner of the capability vocabulary shared by the wizard's type table
// and Configure binding's WHAT CARRIES matrix, so the two surfaces cannot drift.
//
//     available = input n link n type n host
//
//   Input  what the pad itself reports
//   Link   the path. Standard (SDL) carries everything the pad's driver
//          exposes — the input layer's per-pad probe is what constrains it —
//          and the adaptive triggers and player LEDs only where SDL's own
//          HIDAPI driver has the pad, since SDL_GameControllerSendEffect is
//          the one call that reaches them and no other SDL backend implements
//          it (`linkStandardEffects`). Direct reads everything the pad sends
//          AND writes its OUT reports, so it carries every actuator its
//          family has. Neither path carries the mouse while this client does
//          not route the touchpad as one. Mirrors dish-android's per-path
//          rule: a capability shows only where it fires.
//   Type   the catalog type's features: an Xbox 360 type carries no gyro however
//          good the pad is
//   Host   the satellite's hostFeatures. A Bluetooth host is Windows' own gamepad
//          layer and carries only the gamepad, its triggers and rumble
//
// Off means every layer carries it and the user switched it off, which is why it
// is distinct from Unavailable. Pending means the host or catalog has not
// resolved; an unread layer never refuses, so a cross is never drawn from a
// guess. Returns tokens only; localized copy lives in QML.

#pragma once

#include <cstdint>
#include <vector>

namespace dish::reducer {

enum class CapLayer : std::uint8_t { Input, Link, Type, Host };
enum class CapVerdict : std::uint8_t { Available, Unavailable, Pending, Off };

// Declaration order is the render order both surfaces use.
enum class CapFeature : std::uint8_t {
    Gamepad,
    Triggers,
    Motion,
    Touchpad,
    Mouse,
    Rumble,
    TriggerRumble,
    Lightbar,
    TriggerEffects,
    PlayerLeds,
    ExtendedButtons,
    MicLed,
    Mic,
    Speaker,
    HapticAudio
};

struct CapabilityInputs {
    bool padMotion = false;
    bool padTouchpad = false;
    bool padRumble = true;
    bool padTriggerRumble = false;
    bool padLightbar = false;
    bool padTriggerEffects = false;
    bool padPlayerLeds = false;
    bool padExtendedButtons = false;
    bool padMicLed = false;
    bool padMic = false;
    bool padSpeaker = false;
    bool padHapticAudio = false;

    bool linkDirect = false;   // usb && directCapable && the draft wants Direct
    bool linkUsb = false;      // false means Bluetooth transport
    bool padClaimable = false; // pathSupported
    bool linkStandardEffects = false;
    bool linkRoutesMouse = false;

    bool typeResolved = false; // false means the type layer refuses nothing
    bool typeMotion = false, typeTouchpad = false, typeRumble = false, typeLightbar = false;
    bool typeTriggerRumble = false;
    bool typeTriggerEffects = false, typePlayerLeds = false;
    bool typeExtendedButtons = false, typeMicLed = false;
    bool typeMic = false, typeSpeaker = false, typeHapticAudio = false;

    bool hostResolved = false; // false means Pending
    bool hostIsBluetooth = false;
    bool hostMouseControl = false;
    bool hostRumble = false;
    bool hostMic = false, hostSpeaker = false, hostHapticAudio = false;

    // D-4 global switches (Settings > Forwarded features): effective = global AND own.
    bool globalMotionOn = true;
    bool globalRumbleOn = true;
    bool globalTouchpadOn = true;
    bool globalLightbarOn = true;

    // User gates drive Off, never Unavailable.
    bool userMotionOn = true, userRumbleOn = true, userLightbarOn = true;
    bool userMicOn = false, userSpeakerOn = true;
    int userTouchpadMode = 0; // 0=off 1=pad 2=mouse
};

struct CapabilityRow {
    CapFeature feature{};
    bool inOk = false, linkOk = false, typeOk = false, hostOk = false;
    CapVerdict verdict = CapVerdict::Pending;
    CapLayer failingLayer = CapLayer::Input; // meaningful iff verdict == Unavailable
    bool hasFailingLayer = false;
};

namespace detail {

// `linkUsb` and `padClaimable` never change the carried set, only `linkDirect`
// does; they are carried so the caller can pick the right reason to show.
inline bool inputCarries(const CapabilityInputs& in, CapFeature f) {
    switch (f) {
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
        return true;
    case CapFeature::Motion:
        return in.padMotion;
    case CapFeature::Touchpad:
    // Mouse is a routing of the touchpad, so the pad needs one to drive it.
    case CapFeature::Mouse:
        return in.padTouchpad;
    case CapFeature::Rumble:
        return in.padRumble;
    case CapFeature::TriggerRumble:
        return in.padTriggerRumble;
    case CapFeature::Lightbar:
        return in.padLightbar;
    case CapFeature::TriggerEffects:
        return in.padTriggerEffects;
    case CapFeature::PlayerLeds:
        return in.padPlayerLeds;
    case CapFeature::ExtendedButtons:
        return in.padExtendedButtons;
    case CapFeature::MicLed:
        return in.padMicLed;
    case CapFeature::Mic:
        return in.padMic;
    case CapFeature::Speaker:
        return in.padSpeaker;
    case CapFeature::HapticAudio:
        return in.padHapticAudio;
    }
    return false;
}

inline bool linkCarries(const CapabilityInputs& in, CapFeature f) {
    if (f == CapFeature::Mouse) { return in.linkRoutesMouse; }
    if (f == CapFeature::TriggerRumble) { return !in.linkDirect; }
    if (in.linkDirect) {
        // A raw-HID claim both reads the pad's IN reports and writes its OUT
        // ones, so every actuator the family has is reachable.
        return true;
    }
    if (f == CapFeature::TriggerEffects || f == CapFeature::PlayerLeds || f == CapFeature::MicLed) {
        return in.linkStandardEffects;
    }
    return true;
}

inline bool typeCarries(const CapabilityInputs& in, CapFeature f) {
    // An unread catalog refuses nothing: a guessed "unsupported" is worse than no
    // table, and the Pending verdict is what says we do not know yet.
    if (!in.typeResolved) { return true; }
    switch (f) {
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
        return true;
    case CapFeature::Motion:
        return in.typeMotion;
    case CapFeature::Touchpad:
        return in.typeTouchpad;
    case CapFeature::Mouse: // a routing, not a catalog type feature
        return true;
    case CapFeature::Rumble:
        return in.typeRumble;
    case CapFeature::TriggerRumble:
        return in.typeTriggerRumble;
    case CapFeature::Lightbar:
        return in.typeLightbar;
    case CapFeature::TriggerEffects:
        return in.typeTriggerEffects;
    case CapFeature::PlayerLeds:
        return in.typePlayerLeds;
    case CapFeature::ExtendedButtons:
        return in.typeExtendedButtons;
    case CapFeature::MicLed:
        return in.typeMicLed;
    case CapFeature::Mic:
        return in.typeMic;
    case CapFeature::Speaker:
        return in.typeSpeaker;
    case CapFeature::HapticAudio:
        return in.typeHapticAudio;
    }
    return false;
}

inline bool hostCarries(const CapabilityInputs& in, CapFeature f) {
    if (!in.hostResolved) { return true; } // same rule as the type layer
    if (in.hostIsBluetooth) {
        // Windows' own gamepad layer has no motion, touch, lightbar, trigger
        // effect, player-LED or controller-audio channel.
        return f == CapFeature::Gamepad || f == CapFeature::Triggers || f == CapFeature::Rumble;
    }
    switch (f) {
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
    case CapFeature::Motion:
    case CapFeature::Touchpad:
    case CapFeature::Lightbar:
    case CapFeature::TriggerEffects:
    case CapFeature::PlayerLeds:
    case CapFeature::ExtendedButtons:
        return true;
    case CapFeature::Mouse:
        return in.hostMouseControl;
    case CapFeature::Rumble:
    case CapFeature::TriggerRumble:
        return in.hostRumble;
    case CapFeature::MicLed:
    case CapFeature::Mic:
        return in.hostMic;
    case CapFeature::Speaker:
        return in.hostSpeaker;
    case CapFeature::HapticAudio:
        return in.hostHapticAudio;
    }
    return false;
}

// Only reached once all four layers carry the feature, so a user switch can never
// masquerade as unsupported.
inline bool userEnabled(const CapabilityInputs& in, CapFeature f) {
    switch (f) {
    case CapFeature::Motion:
        return in.globalMotionOn && in.userMotionOn;
    case CapFeature::Rumble:
    case CapFeature::TriggerRumble:
        return in.globalRumbleOn && in.userRumbleOn;
    case CapFeature::Touchpad:
        return in.globalTouchpadOn && in.userTouchpadMode == 1;
    case CapFeature::Mouse:
        return in.globalTouchpadOn && in.userTouchpadMode == 2;
    case CapFeature::Lightbar:
        return in.globalLightbarOn && in.userLightbarOn;
    case CapFeature::Mic:
    case CapFeature::MicLed:
        return in.userMicOn;
    case CapFeature::Speaker:
    case CapFeature::HapticAudio:
        return in.userSpeakerOn;
    default:
        return true;
    }
}

inline CapabilityRow solveOne(const CapabilityInputs& in, CapFeature f, bool pending) {
    CapabilityRow row;
    row.feature = f;
    row.inOk = inputCarries(in, f);
    row.linkOk = linkCarries(in, f);
    row.typeOk = typeCarries(in, f);
    row.hostOk = hostCarries(in, f);

    if (pending) {
        row.verdict = CapVerdict::Pending;
    } else if (row.inOk && row.linkOk && row.typeOk && row.hostOk) {
        row.verdict = userEnabled(in, f) ? CapVerdict::Available : CapVerdict::Off;
    } else {
        row.verdict = CapVerdict::Unavailable;
        row.hasFailingLayer = true;
        row.failingLayer = !row.inOk     ? CapLayer::Input
                           : !row.linkOk ? CapLayer::Link
                           : !row.typeOk ? CapLayer::Type
                                         : CapLayer::Host;
    }
    return row;
}

} // namespace detail

// A Bluetooth host is not a satellite and offers no types, so only a satellite
// host waits on a catalog.
inline bool capabilitiesPending(const CapabilityInputs& in) {
    return !in.hostResolved || (!in.hostIsBluetooth && !in.typeResolved);
}

inline std::vector<CapabilityRow> solveCapabilities(const CapabilityInputs& in) {
    static constexpr CapFeature kOrder[] = {
        CapFeature::Gamepad,  CapFeature::Triggers,       CapFeature::Motion,
        CapFeature::Touchpad, CapFeature::Mouse,          CapFeature::Rumble,
        CapFeature::Lightbar, CapFeature::TriggerEffects, CapFeature::PlayerLeds,
        CapFeature::Mic,      CapFeature::Speaker};
    const bool pending = capabilitiesPending(in);

    std::vector<CapabilityRow> rows;
    rows.reserve(sizeof(kOrder) / sizeof(kOrder[0]));
    for (const CapFeature f : kOrder) { rows.push_back(detail::solveOne(in, f, pending)); }
    return rows;
}

// Dish 1.0 canonical 12-feature capability matrix in exact D-70 order:
// Motion, Touchpad, Rumble, Trigger rumble, Adaptive triggers, Light bar,
// Player LEDs, Extended buttons, Mic mute LED, Microphone, Speaker, Haptic audio.
inline std::vector<CapabilityRow> solveCanonicalCapabilities(const CapabilityInputs& in) {
    static constexpr CapFeature kCanonicalOrder[] = {
        CapFeature::Motion,        CapFeature::Touchpad,        CapFeature::Rumble,
        CapFeature::TriggerRumble, CapFeature::TriggerEffects,  CapFeature::Lightbar,
        CapFeature::PlayerLeds,    CapFeature::ExtendedButtons, CapFeature::MicLed,
        CapFeature::Mic,           CapFeature::Speaker,         CapFeature::HapticAudio};
    const bool pending = capabilitiesPending(in);

    std::vector<CapabilityRow> rows;
    rows.reserve(sizeof(kCanonicalOrder) / sizeof(kCanonicalOrder[0]));
    for (const CapFeature f : kCanonicalOrder) { rows.push_back(detail::solveOne(in, f, pending)); }
    return rows;
}

} // namespace dish::reducer
