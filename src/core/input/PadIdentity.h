// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a saved binding knows a pad by. SDL gives a pad's serial number, or the path of the port
// Windows found it on. For a pad on XInput it has neither: only the model, and the pad's place
// among four, the lowest that was free when it connected. A binding saved for such a pad is saved
// for that place, so its text names the place, and whoever applies one can say so.

#pragma once

#include "core/input/PadTransport.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::input {

inline constexpr std::string_view kGuidIdentity = "guid:";
inline constexpr std::size_t kGuidDigits = 32;

// `guid` is SDL's, two digits to a byte. Two parts of it are not the model: the checksum of SDL's
// name for the pad, which numbers XInput's places, and the version, which a firmware update moves.
inline std::string xinputPadIdentity(std::string guid, std::uint8_t slot) {
    constexpr std::size_t kChecksum = 4;
    constexpr std::size_t kVersion = 24;
    guid.replace(kChecksum, 4, "0000").replace(kVersion, 4, "0000");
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
    return identity.back() - '0' + 1;
}

// Dish up to 2.9.0 saved a pad on XInput by SDL's whole GUID and "/path:XInput#0". This is the same
// pad as it is saved now; any other record comes back as it is.
inline std::string currentPadIdentity(const std::string& saved) {
    constexpr std::string_view kPath = "/path:";
    constexpr std::size_t kPathAt = kGuidIdentity.size() + kGuidDigits;
    if (!saved.starts_with(kGuidIdentity) || saved.size() < kPathAt) { return saved; }
    const std::string_view rest = std::string_view(saved).substr(kPathAt);
    if (!rest.starts_with(kPath)) { return saved; }
    const auto slot = xinputSlotOfPath(rest.substr(kPath.size()));
    if (!slot.has_value()) { return saved; }
    return xinputPadIdentity(saved.substr(kGuidIdentity.size(), kGuidDigits), *slot);
}

} // namespace dish::input
