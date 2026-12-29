// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/net/WakeOnLan.h"

#include "core/util/Hex.h"

#include <sodium.h>

#include <algorithm>
#include <cstring>

namespace dish::net {

std::optional<MacBytes> parseMacAddress(std::string_view text) noexcept {
    MacBytes mac{};
    std::size_t binLen = 0U;
    const char* hexEnd = nullptr;
    if (sodium_hex2bin(mac.data(), mac.size(), text.data(), text.size(), ":-. ", &binLen,
                       &hexEnd) != 0 ||
        binLen != kMacAddressBytes || hexEnd == nullptr) {
        return std::nullopt;
    }
    const char* const end = text.data() + text.size();
    while (hexEnd < end && (*hexEnd == ':' || *hexEnd == '-' || *hexEnd == '.' || *hexEnd == ' ')) {
        ++hexEnd;
    }
    if (hexEnd != end) { return std::nullopt; }
    bool allZero = true;
    bool allOnes = true;
    for (const std::uint8_t b : mac) {
        if (b != 0x00U) { allZero = false; }
        if (b != 0xFFU) { allOnes = false; }
    }
    if (allZero || allOnes) { return std::nullopt; }
    return mac;
}

std::string formatMacAddress(const MacBytes& mac) {
    const std::string hex = util::toHexUpper(mac.data(), mac.size());
    std::string out;
    out.reserve(17U);
    for (std::size_t i = 0U; i < kMacAddressBytes; ++i) {
        if (i > 0U) { out.push_back(':'); }
        out.append(hex, i * 2U, 2U);
    }
    return out;
}

WolMagicPacket buildWolMagicPacket(const MacBytes& mac) noexcept {
    WolMagicPacket pkt{};
    std::fill_n(pkt.begin(), 6U, std::uint8_t{0xFFU});
    for (std::size_t rep = 0U; rep < 16U; ++rep) {
        std::memcpy(pkt.data() + 6U + (rep * kMacAddressBytes), mac.data(), kMacAddressBytes);
    }
    return pkt;
}

std::string directedBroadcastForIpv4(std::string_view ipv4) {
    const std::size_t lastDot = ipv4.rfind('.');
    if (lastDot == std::string_view::npos || lastDot == 0U) { return "255.255.255.255"; }
    int dots = 0;
    for (const char c : ipv4) {
        if (c == '.') { ++dots; }
    }
    if (dots != 3) { return "255.255.255.255"; }
    return std::string(ipv4.substr(0U, lastDot + 1U)) + "255";
}

} // namespace dish::net
