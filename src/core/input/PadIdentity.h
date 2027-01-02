// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a saved binding knows a pad by. SDL gives a pad's serial number, or the path of the port
// Windows found it on. For a pad on XInput it has neither: only the model, and the pad's place
// among four, the lowest that was free when it connected. A binding saved for such a pad is saved
// for that place, so its text names the place, and whoever applies one can say so.

#pragma once

#include "core/input/PadTransport.h"
#include "core/reducer/HostBuiltInPad.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::input {

inline constexpr std::string_view kGuidIdentity = "guid:";
inline constexpr std::size_t kGuidDigits = 32;

// How reliably a saved Moonlight binding can tell one controller apart from another (WIN-31).
enum class PadIdentityKind : std::uint8_t {
    Unique,     // serial number or built-in handheld controller (unambiguous)
    XInputSlot, // external XInput controller known only by slot 1..4
    PortOnly,   // USB/HID device path only, without a serial number
    ModelOnly,  // model GUID only (e.g. Windows.Gaming.Input with no serial or path)
    SlotOnly,   // identity-less (e.g. directly driven USB pad or pre-identity legacy record)
};

inline std::optional<std::uint8_t> guidHexByte(std::string_view two) noexcept {
    const auto nibble = [](char c) noexcept -> int {
        if (c >= '0' && c <= '9') { return c - '0'; }
        if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
        if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
        return -1;
    };
    if (two.size() < 2) { return std::nullopt; }
    const int hi = nibble(two[0]);
    const int lo = nibble(two[1]);
    if (hi < 0 || lo < 0) { return std::nullopt; }
    return static_cast<std::uint8_t>((static_cast<unsigned>(hi) << 4U) | static_cast<unsigned>(lo));
}

inline std::optional<int> guidLittleEndian16(std::string_view guid, std::size_t offset) noexcept {
    if (guid.size() < offset + 4) { return std::nullopt; }
    const auto lo = guidHexByte(guid.substr(offset, 2));
    const auto hi = guidHexByte(guid.substr(offset + 2, 2));
    if (!lo.has_value() || !hi.has_value()) { return std::nullopt; }
    return static_cast<int>(static_cast<unsigned>(*lo) | (static_cast<unsigned>(*hi) << 8U));
}

// True when SDL's 32-hex-digit GUID names a controller built into the handheld itself.
inline bool isBuiltInPadGuid(std::string_view guid) noexcept {
    constexpr std::size_t kVendor = 8;
    constexpr std::size_t kProduct = 16;
    if (guid.size() != kGuidDigits) { return false; }
    const auto vendorId = guidLittleEndian16(guid, kVendor);
    const auto productId = guidLittleEndian16(guid, kProduct);
    return vendorId.has_value() && productId.has_value() &&
           reducer::isHostBuiltInPad(*vendorId, *productId);
}

// `guid` is SDL's, two digits to a byte. Two parts of it are not the model: the checksum of SDL's
// name for the pad, which numbers XInput's places, and the version, which a firmware update moves.
// A controller built into a handheld is the only one of its model on the machine, so it is known
// by its model alone and never tied to an XInput place.
inline std::string xinputPadIdentity(std::string guid, std::uint8_t slot) {
    constexpr std::size_t kChecksum = 4;
    constexpr std::size_t kVersion = 24;
    if (guid.size() == kGuidDigits) {
        guid.replace(kChecksum, 4, "0000").replace(kVersion, 4, "0000");
    }
    if (isBuiltInPadGuid(guid)) { return std::string(kGuidIdentity) + guid; }
    return std::string(kGuidIdentity) + guid + "/xinput:" + std::to_string(slot);
}

// The number Windows and games give the place `identity` names, 1 to 4. None for a pad that is
// known by itself.
inline std::optional<int> xboxControllerOf(std::string_view identity) {
    constexpr std::string_view kPlace = "/xinput:";
    constexpr std::size_t kLength = kGuidIdentity.size() + kGuidDigits + kPlace.size() + 1;
    if (identity.size() != kLength || !identity.starts_with(kGuidIdentity)) { return std::nullopt; }
    if (!identity.substr(kGuidIdentity.size() + kGuidDigits).starts_with(kPlace)) {
        return std::nullopt;
    }
    const char slot = identity.back();
    if (slot < '0' || slot > '3') { return std::nullopt; }
    return slot - '0' + 1;
}

// Dish up to 2.9.0 saved a pad on XInput by SDL's whole GUID and "/path:XInput#0", and older
// records for a built-in handheld controller carried "/xinput:<n>". This is the same pad as it is
// saved now; any other record comes back as it is.
inline std::string currentPadIdentity(const std::string& saved) {
    constexpr std::string_view kPath = "/path:";
    constexpr std::size_t kPathAt = kGuidIdentity.size() + kGuidDigits;
    if (!saved.starts_with(kGuidIdentity) || saved.size() < kPathAt) { return saved; }
    const std::string guid = saved.substr(kGuidIdentity.size(), kGuidDigits);
    if (const auto xbox = xboxControllerOf(saved); xbox.has_value() && isBuiltInPadGuid(guid)) {
        return xinputPadIdentity(guid, static_cast<std::uint8_t>(*xbox - 1));
    }
    const std::string_view rest = std::string_view(saved).substr(kPathAt);
    if (!rest.starts_with(kPath)) { return saved; }
    const auto slot = xinputSlotOfPath(rest.substr(kPath.size()));
    if (!slot.has_value()) { return saved; }
    return xinputPadIdentity(guid, *slot);
}

// Classifies how reliably a saved Moonlight binding identifies a specific physical controller
// (WIN-31). Built-in handheld controls and serial-identified pads are Unique; everything else
// (XInput slot, USB path, model-only WGI, or identity-less / direct slot) is surfaced with a note.
inline PadIdentityKind classifyPadIdentity(std::string_view identity,
                                           bool hostBuiltIn = false) noexcept {
    if (hostBuiltIn) { return PadIdentityKind::Unique; }
    if (identity.empty()) { return PadIdentityKind::SlotOnly; }
    if (xboxControllerOf(identity).has_value()) { return PadIdentityKind::XInputSlot; }
    if (identity.starts_with(kGuidIdentity) &&
        identity.size() >= kGuidIdentity.size() + kGuidDigits) {
        const std::string_view guid = identity.substr(kGuidIdentity.size(), kGuidDigits);
        if (isBuiltInPadGuid(guid)) { return PadIdentityKind::Unique; }
        const std::string_view rest = identity.substr(kGuidIdentity.size() + kGuidDigits);
        if (rest.empty()) { return PadIdentityKind::ModelOnly; }
        constexpr std::string_view kSerial = "/serial:";
        if (rest.starts_with(kSerial) && rest.size() > kSerial.size()) {
            return PadIdentityKind::Unique;
        }
        constexpr std::string_view kPath = "/path:";
        if (rest.starts_with(kPath) && rest.size() > kPath.size()) {
            return PadIdentityKind::PortOnly;
        }
    }
    return PadIdentityKind::SlotOnly;
}

} // namespace dish::input
