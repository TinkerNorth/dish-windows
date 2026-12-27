// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/net/WakeOnLan.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>

namespace dish::net {

namespace {

int hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'a' && c <= 'f') { return (c - 'a') + 10; }
    if (c >= 'A' && c <= 'F') { return (c - 'A') + 10; }
    return -1;
}

} // namespace

std::optional<MacBytes> parseMacAddress(std::string_view text) noexcept {
    std::array<char, 12> hex{};
    std::size_t count = 0U;
    for (const char c : text) {
        if (c == ':' || c == '-' || c == '.' || c == ' ') { continue; }
        if (hexValue(c) < 0 || count >= 12U) { return std::nullopt; }
        hex[count++] = c;
    }
    if (count != 12U) { return std::nullopt; }

    MacBytes mac{};
    bool allZero = true;
    bool allOnes = true;
    for (std::size_t i = 0U; i < kMacAddressBytes; ++i) {
        const auto hi = static_cast<unsigned int>(hexValue(hex[i * 2U]));
        const auto lo = static_cast<unsigned int>(hexValue(hex[(i * 2U) + 1U]));
        mac[i] = static_cast<std::uint8_t>((hi << 4U) | lo);
        if (mac[i] != 0x00U) { allZero = false; }
        if (mac[i] != 0xFFU) { allOnes = false; }
    }
    if (allZero || allOnes) { return std::nullopt; }
    return mac;
}

std::string formatMacAddress(const MacBytes& mac) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(17U);
    for (std::size_t i = 0U; i < kMacAddressBytes; ++i) {
        if (i > 0U) { out.push_back(':'); }
        out.push_back(kHex[(static_cast<unsigned int>(mac[i]) >> 4U) & 0x0FU]);
        out.push_back(kHex[static_cast<unsigned int>(mac[i]) & 0x0FU]);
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
