// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure, Qt-free helpers for dynamic PC slot capacity (up to 16 on Satellite,
// 4 on Moonlight), Satellite privacy-isolated occupancy ("elsewhere"), and
// Protocol v5 mouse-control denial classification (D-66, D-75).

#pragma once

#include "core/model/Protocol.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <string_view>

namespace dish::reducer {

inline constexpr int kDefaultSatelliteMaxControllers = 16;
inline constexpr int kMaxSatelliteControllers = 16;
inline constexpr int kMoonlightMaxControllers = 4;

inline constexpr int clampSatelliteSlotCapacity(int reportedMax) noexcept {
    if (reportedMax <= 0) { return kDefaultSatelliteMaxControllers; }
    return std::min(reportedMax, kMaxSatelliteControllers);
}

// Strict client privacy isolation on Satellite (D-66): Satellite never names
// peer devices or peer counts. Occupancy held by other devices is derived
// strictly from HEARTBEAT_ACK as totalActiveControllers - popcount(activeBitmap).
inline constexpr int otherSlotsCount(int totalActiveControllers,
                                     std::uint16_t activeBitmap) noexcept {
    if (totalActiveControllers <= 0) { return 0; }
    const int ownSlots = static_cast<int>(std::popcount(activeBitmap));
    return std::max(0, totalActiveControllers - ownSlots);
}

inline constexpr int ownSlotsCount(std::uint16_t activeBitmap) noexcept {
    return static_cast<int>(std::popcount(activeBitmap));
}

enum class MouseControlStatus : std::uint8_t {
    Unknown,
    Granted,
    DisabledByHost,
    NotSupported,
    BackendUnavailable,
    Denied,
};

inline constexpr MouseControlStatus classifyMouseControlStatus(bool granted,
                                                               std::string_view reason) noexcept {
    if (granted) { return MouseControlStatus::Granted; }
    if (reason == proto::kHostDenyDisabledByHost) { return MouseControlStatus::DisabledByHost; }
    if (reason == proto::kHostDenyNotSupported) { return MouseControlStatus::NotSupported; }
    if (reason == proto::kHostDenyBackendUnavailable) {
        return MouseControlStatus::BackendUnavailable;
    }
    if (reason == proto::kHostDenyDenied) { return MouseControlStatus::Denied; }
    return MouseControlStatus::Unknown;
}

inline constexpr std::string_view mouseControlStatusToken(MouseControlStatus status) noexcept {
    switch (status) {
    case MouseControlStatus::Granted:
        return "granted";
    case MouseControlStatus::DisabledByHost:
        return "disabledByHost";
    case MouseControlStatus::NotSupported:
        return "notSupported";
    case MouseControlStatus::BackendUnavailable:
        return "backendUnavailable";
    case MouseControlStatus::Denied:
        return "denied";
    case MouseControlStatus::Unknown:
        break;
    }
    return "unknown";
}

} // namespace dish::reducer
