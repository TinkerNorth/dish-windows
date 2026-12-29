// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Controls built into the handheld machine Dish runs on (D-100): Steam Deck,
// ASUS ROG Ally / Ally X, Lenovo Legion Go / Go S, MSI Claw, GPD, AYANEO, and
// OneXPlayer. Identified by USB VID:PID so the setup wizard and Handheld Mode
// detector recognize built-in gaming handheld controls automatically.

#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

inline bool isSteamDeckProductName(std::string_view productName) {
    if (productName.empty()) { return false; }
    std::string lower(productName.size(), '\0');
    std::transform(productName.begin(), productName.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("steam deck") != std::string::npos ||
           lower.find("jupiter") != std::string::npos || lower.find("galileo") != std::string::npos;
}

inline bool isHostBuiltInPad(int vendorId, int productId) {
    // Valve Steam Deck built-in controls (Neptune)
    if (vendorId == 0x28DE && productId == 0x1205) { return true; }
    // ASUS ROG Ally / ROG Ally X embedded controller
    if (vendorId == 0x0B05 && (productId == 0x1ABE || productId == 0x1B4C || productId == 0x1B2C)) {
        return true;
    }
    // Lenovo Legion Go / Legion Go S detachable/built-in controllers
    if (vendorId == 0x17EF && (productId == 0x6182 || productId == 0x6183 || productId == 0x6184 ||
                               productId == 0x6185 || productId == 0x61EB)) {
        return true;
    }
    // MSI Claw embedded controller
    if (vendorId == 0x0DB0 && (productId == 0x1901 || productId == 0x1902)) { return true; }
    // GPD Win / Win Mini / Win Max built-in controller
    if (vendorId == 0x2F24 && (productId == 0x0135 || productId == 0x00F6)) { return true; }
    return false;
}

// The pad the setup wizard adopts when nothing seeded it: when preferBuiltIn is
// true (e.g. Windows handheld mode), prefer the host's built-in controls;
// otherwise prefer the first external controller, else the first at all, else -1.
inline int defaultPadIndex(const std::vector<bool>& hostBuiltIn, bool preferBuiltIn = false) {
    if (preferBuiltIn) {
        for (std::size_t i = 0; i < hostBuiltIn.size(); ++i) {
            if (hostBuiltIn[i]) { return static_cast<int>(i); }
        }
        return hostBuiltIn.empty() ? -1 : 0;
    }
    for (std::size_t i = 0; i < hostBuiltIn.size(); ++i) {
        if (!hostBuiltIn[i]) { return static_cast<int>(i); }
    }
    return hostBuiltIn.empty() ? -1 : 0;
}

} // namespace dish::reducer
