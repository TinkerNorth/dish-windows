// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/InstallIdentityVerdict.h"

#include "core/net/Tofu.h"

#include <cstddef>
#include <cstdint>

namespace dish::reducer {

namespace {

constexpr std::string_view kMarkDomainPrefix = "com.tinkernorth.dish.windows.install-machine:";
constexpr std::size_t kSha256HexLen = 64;
constexpr std::size_t kMinAnchorTokenLen = 32;
constexpr std::size_t kMaxAnchorTokenLen = 64;
constexpr std::size_t kMinDeviceIdLen = 16;
constexpr std::size_t kMoonlightUniqueIdLen = 16;

bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

bool isAsciiHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

char upperAscii(char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; }

char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) { return false; }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lowerAscii(a[i]) != lowerAscii(b[i])) { return false; }
    }
    return true;
}

bool allHex(std::string_view s) {
    for (const char c : s) {
        if (!isAsciiHex(c)) { return false; }
    }
    return true;
}

} // namespace

std::string normalizeMachineGuid(std::string_view raw) {
    std::size_t start = 0;
    std::size_t end = raw.size();
    while (start < end && isAsciiSpace(raw[start])) { ++start; }
    while (end > start && isAsciiSpace(raw[end - 1])) { --end; }
    if (end - start >= 2 && raw[start] == '{' && raw[end - 1] == '}') {
        ++start;
        --end;
    }
    std::string out;
    out.reserve(end - start);
    for (std::size_t i = start; i < end; ++i) {
        const char c = raw[i];
        if (isAsciiSpace(c)) { continue; }
        out.push_back(upperAscii(c));
    }
    return out;
}

bool isValidSha256Hex(std::string_view value) {
    return value.size() == kSha256HexLen && allHex(value);
}

bool isValidAnchorToken(std::string_view value) {
    return value.size() >= kMinAnchorTokenLen && value.size() <= kMaxAnchorTokenLen &&
           allHex(value);
}

bool isValidDeviceId(std::string_view value) {
    return value.size() >= kMinDeviceIdLen && allHex(value);
}

bool isValidMoonlightUniqueId(std::string_view value) {
    return value.size() == kMoonlightUniqueIdLen && allHex(value);
}

std::string computeInstallMachineMark(std::string_view machineGuid,
                                      std::string_view localAnchorToken) {
    const std::string normalizedGuid = normalizeMachineGuid(machineGuid);
    std::string payload;
    payload.reserve(kMarkDomainPrefix.size() + normalizedGuid.size() + 1U +
                    localAnchorToken.size());
    payload.append(kMarkDomainPrefix);
    payload.append(normalizedGuid);
    payload.push_back(':');
    for (const char c : localAnchorToken) { payload.push_back(lowerAscii(c)); }
    return net::sha256FingerprintHex(reinterpret_cast<const std::uint8_t*>(payload.data()),
                                     payload.size());
}

InstallIdentityVerdict resolveInstallIdentityVerdict(const InstallIdentitySnapshot& snap) {
    // 1. Fail closed against data loss (X-15): any transient unreadable store,
    // unreadable machine GUID, unreadable/corrupt local anchor, or corrupt
    // recorded mark defers without wiping pairings or rotating identity.
    if (snap.settingsUnreadable) { return InstallIdentityVerdict::DeferUnreadable; }
    if (snap.machineGuid.status != AnchorReadStatus::Ok ||
        normalizeMachineGuid(snap.machineGuid.value).empty()) {
        return InstallIdentityVerdict::DeferUnreadable;
    }
    if (snap.localAnchor.status == AnchorReadStatus::Unreadable) {
        return InstallIdentityVerdict::DeferUnreadable;
    }
    if (snap.localAnchor.status == AnchorReadStatus::Ok &&
        !isValidAnchorToken(snap.localAnchor.value)) {
        return InstallIdentityVerdict::DeferUnreadable;
    }
    const bool hasRecordedMark = snap.recordedMark.has_value() && !snap.recordedMark->empty();
    if (hasRecordedMark && !isValidSha256Hex(*snap.recordedMark)) {
        return InstallIdentityVerdict::DeferUnreadable;
    }

    // 2. Recorded mark present: verify it against this machine's GUID + local anchor.
    if (hasRecordedMark) {
        if (snap.localAnchor.status == AnchorReadStatus::Ok) {
            const std::string expected =
                computeInstallMachineMark(snap.machineGuid.value, snap.localAnchor.value);
            if (equalsIgnoreCaseAscii(*snap.recordedMark, expected)) {
                return InstallIdentityVerdict::Keep;
            }
        }
        return InstallIdentityVerdict::Renew;
    }

    // 3. No recorded mark yet: adopt an existing pre-anchor install in place on
    // this PC, or mint a fresh identity on a brand-new install.
    if (snap.hasExistingDeviceId || snap.hasExistingMoonlightId || snap.hasExistingSecrets) {
        return InstallIdentityVerdict::Adopt;
    }
    return InstallIdentityVerdict::MintFresh;
}

} // namespace dish::reducer
