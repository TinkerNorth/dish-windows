// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Render-key -> QML token-string mappers. One switch per enum, shared by every
// surface that vends these tokens, so the vocabulary cannot drift; QML
// localizes and colours FROM the tokens and never re-derives them.

#pragma once

#include "core/moonlight/MoonlightSessionUi.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/DirectClaimFailure.h"
#include "core/reducer/LinkTier.h"
#include "core/reducer/MicIndicatorState.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/SatelliteLinkState.h"
#include "core/reducer/UsbPathMachine.h"

#include <QString>

namespace dish::qml::tokens {

inline QString linkStateToken(reducer::UiLinkState s) {
    switch (s) {
    case reducer::UiLinkState::Found:
        return QStringLiteral("found");
    case reducer::UiLinkState::Stale:
        return QStringLiteral("stale");
    case reducer::UiLinkState::Saved:
        return QStringLiteral("saved");
    case reducer::UiLinkState::Ready:
        return QStringLiteral("ready");
    case reducer::UiLinkState::Connecting:
        return QStringLiteral("connecting");
    case reducer::UiLinkState::Connected:
        return QStringLiteral("connected");
    case reducer::UiLinkState::Unstable:
        return QStringLiteral("unstable");
    }
    return {};
}

inline QString satelliteTrustToken(reducer::SatelliteTrust t) {
    switch (t) {
    case reducer::SatelliteTrust::NotPaired:
        return QStringLiteral("notPaired");
    case reducer::SatelliteTrust::Paired:
        return QStringLiteral("paired");
    case reducer::SatelliteTrust::Refused:
        return QStringLiteral("refused");
    }
    return {};
}

inline QString chipToken(reducer::StatusChipKey c) {
    switch (c) {
    case reducer::StatusChipKey::Found:
        return QStringLiteral("found");
    case reducer::StatusChipKey::NeedsPairing:
        return QStringLiteral("needsPairing");
    case reducer::StatusChipKey::Offline:
        return QStringLiteral("offline");
    case reducer::StatusChipKey::Ready:
        return QStringLiteral("ready");
    case reducer::StatusChipKey::Connecting:
        return QStringLiteral("connecting");
    case reducer::StatusChipKey::Online:
        return QStringLiteral("online");
    case reducer::StatusChipKey::Unstable:
        return QStringLiteral("unstable");
    }
    return {};
}

inline QString dotToken(reducer::DotColor d) {
    switch (d) {
    case reducer::DotColor::Success:
        return QStringLiteral("success");
    case reducer::DotColor::Primary:
        return QStringLiteral("primary");
    case reducer::DotColor::Warning:
        return QStringLiteral("warning");
    case reducer::DotColor::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

inline QString glyphToken(reducer::ConnectionGlyph g) {
    switch (g) {
    case reducer::ConnectionGlyph::SatelliteBase:
        return QStringLiteral("satelliteBase");
    case reducer::ConnectionGlyph::SatelliteConnected:
        return QStringLiteral("satelliteConnected");
    case reducer::ConnectionGlyph::SatelliteOff:
        return QStringLiteral("satelliteOff");
    }
    return {};
}

// The token table, one line per state, and long for exactly that reason. A switch rather than
// an array so the compiler checks that every state has a word.
inline QString moonlightSessionToken(moonlight::SessionUiState s) {
    switch (s) {
    case moonlight::SessionUiState::Checking:
        return QStringLiteral("checking");
    case moonlight::SessionUiState::NotPaired:
        return QStringLiteral("notPaired");
    case moonlight::SessionUiState::PairingPin:
        return QStringLiteral("pairingPin");
    case moonlight::SessionUiState::PairingRefused:
        return QStringLiteral("pairingRefused");
    case moonlight::SessionUiState::Unreachable:
        return QStringLiteral("unreachable");
    case moonlight::SessionUiState::Remembered:
        return QStringLiteral("remembered");
    case moonlight::SessionUiState::TrustLost:
        return QStringLiteral("trustLost");
    case moonlight::SessionUiState::HostReplaced:
        return QStringLiteral("hostReplaced");
    case moonlight::SessionUiState::AppsLoading:
        return QStringLiteral("appsLoading");
    case moonlight::SessionUiState::NewSession:
        return QStringLiteral("newSession");
    case moonlight::SessionUiState::NoApps:
        return QStringLiteral("noApps");
    case moonlight::SessionUiState::AppsFailed:
        return QStringLiteral("appsFailed");
    case moonlight::SessionUiState::Joining:
        return QStringLiteral("joining");
    case moonlight::SessionUiState::HostFull:
        return QStringLiteral("hostFull");
    case moonlight::SessionUiState::BusyOther:
        return QStringLiteral("busyOther");
    case moonlight::SessionUiState::ResumeFailed:
        return QStringLiteral("resumeFailed");
    case moonlight::SessionUiState::Refused:
        return QStringLiteral("refused");
    case moonlight::SessionUiState::SetupFailed:
        return QStringLiteral("setupFailed");
    case moonlight::SessionUiState::Live:
        return QStringLiteral("live");
    case moonlight::SessionUiState::Dropped:
        return QStringLiteral("dropped");
    case moonlight::SessionUiState::EndedByHost:
        return QStringLiteral("endedByHost");
    case moonlight::SessionUiState::PickRemoved:
        return QStringLiteral("pickRemoved");
    }
    return {};
}

// Why a bind did not take, as the token the binding flow turns into a sentence.
// `Bound` has no token: there is nothing to report about a bind that worked.
inline QString moonlightBindOutcomeToken(moonlight::BindOutcome outcome) {
    switch (outcome) {
    case moonlight::BindOutcome::Bound:
        return {};
    case moonlight::BindOutcome::UnknownHost:
        return QStringLiteral("hostGone");
    case moonlight::BindOutcome::NoIdentity:
        return QStringLiteral("identityFailed");
    case moonlight::BindOutcome::HostFull:
        return QStringLiteral("hostFull");
    }
    return {};
}

inline QString moonlightTrustToken(moonlight::TrustState t) {
    switch (t) {
    case moonlight::TrustState::Paired:
        return QStringLiteral("paired");
    case moonlight::TrustState::Remembered:
        return QStringLiteral("remembered");
    case moonlight::TrustState::NotPaired:
        return QStringLiteral("notPaired");
    }
    return {};
}

inline QString tierToken(reducer::LinkTier t) {
    switch (t) {
    case reducer::LinkTier::Fastest:
        return QStringLiteral("fastest");
    case reducer::LinkTier::Fast:
        return QStringLiteral("fast");
    case reducer::LinkTier::Basic:
        return QStringLiteral("basic");
    }
    return {};
}

// "unknown" and "current" both render as no chip; they are distinct tokens so
// a test can tell "never negotiated" from "negotiated and fine".
inline QString compatToken(reducer::ProtocolCompat c) {
    switch (c) {
    case reducer::ProtocolCompat::Unknown:
        return QStringLiteral("unknown");
    case reducer::ProtocolCompat::Current:
        return QStringLiteral("current");
    case reducer::ProtocolCompat::SatelliteUpdateAvailable:
        return QStringLiteral("satelliteUpdateAvailable");
    case reducer::ProtocolCompat::SatelliteUpdateRequired:
        return QStringLiteral("satelliteUpdateRequired");
    case reducer::ProtocolCompat::DishUpdateRequired:
        return QStringLiteral("dishUpdateRequired");
    }
    return {};
}

// Only two strings appear: the value is always the FSM's RESOLVED choice.
// "auto" is an input to setSlotPath, never a reflected desired path. The slot
// card and the capability rows of a diagnosed binding read the same one.
inline QString desiredPathToken(reducer::PathChoice choice) {
    switch (choice) {
    case reducer::PathChoice::Direct:
        return QStringLiteral("direct");
    case reducer::PathChoice::Standard:
        return QStringLiteral("standard");
    }
    return {};
}

// "vvvv:pppp" for a pad whose transport reported its USB identity, empty otherwise.
inline QString usbIdToken(int vendorId, int productId) {
    if (vendorId == 0 && productId == 0) { return {}; }
    return QStringLiteral("%1:%2")
        .arg(vendorId, 4, 16, QLatin1Char('0'))
        .arg(productId, 4, 16, QLatin1Char('0'));
}

inline QString pathPhaseToken(reducer::UsbPhase phase) {
    switch (phase) {
    case reducer::UsbPhase::Routed:
        return QStringLiteral("routed");
    case reducer::UsbPhase::Claiming:
        return QStringLiteral("claiming");
    case reducer::UsbPhase::Direct:
        return QStringLiteral("direct");
    case reducer::UsbPhase::AwaitingFramework:
        return QStringLiteral("awaitingFramework");
    case reducer::UsbPhase::RestoreStuck:
        return QStringLiteral("restoreStuck");
    case reducer::UsbPhase::NeedsReplug:
        return QStringLiteral("needsReplug");
    }
    return QStringLiteral("routed"); // unreachable; total switch
}

// Why a Direct claim did not complete. The slot card and the diagnostics log
// name the same failures, so they read the one switch.
inline QString directFailureToken(reducer::DirectClaimFailure f) {
    switch (f) {
    case reducer::DirectClaimFailure::PermissionDenied:
        return QStringLiteral("permissionDenied");
    case reducer::DirectClaimFailure::Busy:
        return QStringLiteral("busy");
    case reducer::DirectClaimFailure::InitFailed:
        return QStringLiteral("initFailed");
    case reducer::DirectClaimFailure::Dropped:
        return QStringLiteral("dropped");
    }
    return {};
}

inline QString micIndicatorToken(reducer::MicIndicatorState s) {
    switch (s) {
    case reducer::MicIndicatorState::Hidden:
        return QStringLiteral("hidden");
    case reducer::MicIndicatorState::Live:
        return QStringLiteral("live");
    case reducer::MicIndicatorState::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

} // namespace dish::qml::tokens
