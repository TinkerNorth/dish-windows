// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which discovered satellites the Connections page's FOUND card offers.
// Pure C++20 (zero Qt); Qt DiscoveredServer adapter lives in Models/CoreAdapters.h.

#pragma once

#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

namespace dish::reducer {

// Returns the indices (preserving scan order) of discovered server ids that do
// not already have a connection row.
inline std::vector<std::size_t>
foundVisibleIndices(const std::vector<std::string>& discoveredIds,
                    const std::unordered_set<std::string>& connectionRowIds) {
    std::vector<std::size_t> visible;
    visible.reserve(discoveredIds.size());
    for (std::size_t i = 0; i < discoveredIds.size(); ++i) {
        if (connectionRowIds.count(discoveredIds[i]) == 0) { visible.push_back(i); }
    }
    return visible;
}

} // namespace dish::reducer
