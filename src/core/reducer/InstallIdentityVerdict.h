// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure, IO-free decision logic for device-bound install identity (X-1 / WIN-10).
// Decides whether startup keeps, adopts, mints, renews, or defers identity on
// unreadable machine/store errors without ever touching OS APIs or QSettings.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::reducer {

enum class AnchorReadStatus : std::uint8_t {
    Ok,
    Missing,
    Unreadable,
};

struct AnchorRead {
    AnchorReadStatus status = AnchorReadStatus::Missing;
    std::string value;

    bool operator==(const AnchorRead&) const = default;
};

enum class InstallIdentityVerdict : std::uint8_t {
    // Recorded machine mark matches this machine's GUID + local anchor.
    Keep,
    // Pre-anchor install on this PC (no recorded mark yet, existing ids/secrets present):
    // preserve existing identity & pairings and bind them to this machine.
    Adopt,
    // Fresh install (no recorded mark, no existing ids/secrets):
    // mint fresh identity and write this machine's anchor & mark.
    MintFresh,
    // Recorded mark exists but local anchor is absent or bound to another machine:
    // clear device-bound secrets & old ids, mint fresh identity, and rebind to this machine.
    Renew,
    // Machine GUID, local anchor, or settings store was transiently unreadable or corrupt:
    // preserve everything untouched (X-15) and never wipe pairings.
    DeferUnreadable,
};

struct InstallIdentitySnapshot {
    bool settingsUnreadable = false;
    std::optional<std::string> recordedMark;
    AnchorRead machineGuid;
    AnchorRead localAnchor;
    bool hasExistingDeviceId = false;
    bool hasExistingMoonlightId = false;
    bool hasExistingSecrets = false;
};

// Strips optional surrounding whitespace and `{...}` braces, uppercasing ASCII hex
// so registry spelling differences never look like a different machine.
std::string normalizeMachineGuid(std::string_view raw);

bool isValidSha256Hex(std::string_view value);
bool isValidAnchorToken(std::string_view value);
bool isValidDeviceId(std::string_view value);
bool isValidMoonlightUniqueId(std::string_view value);

// Domain-separated SHA-256 commitment binding a Windows MachineGuid and a
// non-roaming local anchor token. Never stores or exposes the raw MachineGuid.
std::string computeInstallMachineMark(std::string_view machineGuid,
                                      std::string_view localAnchorToken);

InstallIdentityVerdict resolveInstallIdentityVerdict(const InstallIdentitySnapshot& snap);

} // namespace dish::reducer
