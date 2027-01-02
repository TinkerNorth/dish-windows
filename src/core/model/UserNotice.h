// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Typed user-facing notices and connection error codes carried from pure,
// network, and app layers to the UI projection layer (src/qml/UserNoticeCopy).
// Keeping non-UI layers strictly free of tr()/translate() lets every message
// be tested structurally and localized in one UI edge.

#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace dish::models {

enum class UserNoticeKind : std::uint8_t {
    None,

    // Raw text provided verbatim by a remote host or transport reply (arg1).
    RawDetail,

    // Satellite / network reachability, auth, protocol, and address validation.
    ServerUnreachable,
    PcUnreachable,
    SatelliteNotListening,
    SatelliteTimedOut,
    SatelliteTlsFailed,
    SatelliteRePairNeeded,
    ProtocolVersionMismatch,
    ProtocolUpdateDish,
    ProtocolUpdateSatellite,
    SatelliteIdentityChanged,
    WrongPin,
    PairPending,
    ReversePairingDeclined,
    ReversePairingTimedOut,
    ReversePairingRateLimited, // intArg = retryAfterSec (>0 uses countdown wording)
    PinBurnedRateLimited,      // intArg = retryAfterSec (>0 uses countdown wording)
    NonLocalAddress,           // arg1 = address/host
    Ipv6NotSupported,          // arg1 = ip
    Ipv6OnlyHost,              // arg1 = host
    HostResolveFailed,         // arg1 = host
    InvalidSatelliteAddress,
    InvalidUdpPort,
    WireLinkFailed,
    PcBusy,
    DisconnectedOnHost, // arg1 = host label

    // Moonlight custom probe validation & reachability.
    MoonlightHostUnreachable, // arg1 = displayHost, intArg = httpPort
    InvalidMoonlightAddress,

    // AppModel controller & USB path notices.
    SatelliteRejectedController,
    UsbSwitchToDirectFailed,       // arg1 = controller name (empty -> fallback "Controller")
    UsbNeedsReplug,                // arg1 = controller name (empty -> fallback "Controller")
    UsbRolledBackToDirect,         // arg1 = controller name (empty -> fallback "Controller")
    UsbRestoreFailed,              // arg1 = controller name (empty -> fallback "Controller")
    ControllerDisconnectedUnbound, // arg1 = host label (empty -> generic binding removed)

    // Device-bound install identity (X-1 / WIN-10).
    InstallIdentityRenewed,
    InstallIdentityResetIncomplete,
};

struct UserNotice {
    UserNoticeKind kind = UserNoticeKind::None;
    std::string arg1;
    int intArg = 0;

    UserNotice() = default;
    UserNotice(UserNoticeKind k, std::string a = {}, int i = 0)
        : kind(k), arg1(std::move(a)), intArg(i) {}

    bool empty() const noexcept { return kind == UserNoticeKind::None; }
    bool operator==(const UserNotice&) const = default;
};

} // namespace dish::models
