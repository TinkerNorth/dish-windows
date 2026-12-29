// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which connections a slot's bind picker offers, and which catalog controller
// types are pickable for it. Pure C++20 (zero Qt); Qt DTO adapters live in
// Models/CoreAdapters.h.

#pragma once

#include "core/catalog/CatalogTypes.h"
#include "core/model/Protocol.h"
#include "core/reducer/EmulateSeed.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

enum class PickerLinkKind : std::uint8_t {
    Connected,
    Unstable,
    Connecting,
    Ready,
    Found,
    Saved,
    Stale,
};

struct PickerConnectionFact {
    std::string id;
    PickerLinkKind live = PickerLinkKind::Saved;
};

inline constexpr bool isAvailableForPickerKind(PickerLinkKind live) noexcept {
    switch (live) {
    case PickerLinkKind::Connected:
    case PickerLinkKind::Unstable:
        return true;
    case PickerLinkKind::Connecting:
    case PickerLinkKind::Ready:
    case PickerLinkKind::Found:
    case PickerLinkKind::Saved:
    case PickerLinkKind::Stale:
        return false;
    }
    return false;
}

inline std::vector<std::size_t>
pickerVisibleIndices(const std::vector<PickerConnectionFact>& all,
                     const std::optional<std::string>& boundConnectionId) {
    std::vector<std::size_t> visible;
    visible.reserve(all.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool bound = boundConnectionId.has_value() && all[i].id == *boundConnectionId;
        if (isAvailableForPickerKind(all[i].live) || bound) { visible.push_back(i); }
    }
    return visible;
}

inline bool isTypeOfferable(const catalog::CatalogTypeFact& type) {
    return !type.name.empty() || !type.shortName.empty();
}

inline int seedControllerType(std::optional<int> userOverride,
                              const std::optional<catalog::CatalogFact>& catalog,
                              std::string_view sdlTypeSlug, std::string_view vidPid) {
    if (userOverride) { return *userOverride; }
    if (catalog) {
        std::vector<catalog::CatalogTypeFact> offered;
        offered.reserve(catalog->controllerTypes.size());
        for (const auto& t : catalog->controllerTypes) {
            if (isTypeOfferable(t)) { offered.push_back(t); }
        }
        if (const auto match = seedFromEmulates(offered, sdlTypeSlug, vidPid)) { return *match; }
        if (!offered.empty()) { return offered.front().id; }
    }
    return proto::kControllerTypeXbox;
}

inline int seedControllerType(std::optional<int> userOverride,
                              const std::optional<catalog::CatalogFact>& catalog) {
    return seedControllerType(userOverride, catalog, {}, {});
}

inline bool isFeatureOffered(const catalog::CatalogTypeFact& type, std::string_view featureSlug,
                             const std::vector<std::string_view>& known) {
    if (std::find(known.begin(), known.end(), featureSlug) == known.end()) { return false; }
    const auto it = type.features.find(std::string(featureSlug));
    return it != type.features.end() && it->second.supported;
}

} // namespace dish::reducer
