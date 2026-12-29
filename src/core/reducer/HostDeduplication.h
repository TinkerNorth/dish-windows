// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure LAN PC deduplication across _satellite._udp, _nvstream._tcp, and
// _punktfunk._udp (D-98). Merges records sharing the same normalized MAC
// address OR same LAN IPv4 address into ONE PC card, selecting active protocol
// priority: (1) already-paired, (2) Satellite, (3) Punktfunk,
// (4) Apollo/Vibepollo, (5) Sunshine/Wolf, with per-PC manual override.

#pragma once

#include "core/moonlight/HostVendor.h"
#include "core/net/HostProtocolAdapter.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

struct DiscoveredEndpoint {
    std::string id;
    std::string name;
    std::string ipv4;
    std::string macAddress; // any format ("AA:BB:...", "aabb...")
    net::HostProtocolKind protocol = net::HostProtocolKind::Satellite;
    moonlight::HostVendor vendor = moonlight::HostVendor::Satellite;
    bool paired = false;
    bool online = false;
    int httpPort = 0;
};

struct UnifiedPcCard {
    std::string primaryId;
    std::string displayName;
    std::string ipv4;
    std::string normalizedMac; // 12 lowercase hex chars, or empty
    DiscoveredEndpoint active;
    std::vector<DiscoveredEndpoint> endpoints;

    bool hasMultipleProtocols() const noexcept { return endpoints.size() > 1U; }
};

inline std::string normalizeMacAddress(std::string_view raw) {
    std::string hex;
    hex.reserve(12U);
    for (char c : raw) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isxdigit(u) != 0) {
            hex.push_back(static_cast<char>(std::tolower(u)));
        } else if (c != ':' && c != '-' && c != '.' && std::isspace(u) == 0) {
            return {};
        }
    }
    if (hex.size() != 12U) { return {}; }
    if (hex == "000000000000" || hex == "ffffffffffff") { return {}; }
    return hex;
}

inline std::string formatMacColonUpper(std::string_view raw) {
    const std::string norm = normalizeMacAddress(raw);
    if (norm.empty()) { return {}; }
    std::string out;
    out.reserve(17U);
    for (std::size_t i = 0U; i < 12U; i += 2U) {
        if (i > 0U) { out.push_back(':'); }
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(norm[i]))));
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(norm[i + 1U]))));
    }
    return out;
}

inline int protocolPriorityScore(const DiscoveredEndpoint& ep) noexcept {
    int score = 0;
    if (ep.paired) { score += 1000; }
    if (ep.online) { score += 100; }
    switch (ep.protocol) {
    case net::HostProtocolKind::Satellite:
        score += 50;
        break;
    case net::HostProtocolKind::Punktfunk:
        score += 40;
        break;
    case net::HostProtocolKind::GameStream:
        if (ep.vendor == moonlight::HostVendor::Apollo ||
            ep.vendor == moonlight::HostVendor::Vibepollo) {
            score += 30;
        } else {
            score += 20;
        }
        break;
    }
    return score;
}

inline std::vector<UnifiedPcCard> deduplicateHosts(
    const std::vector<DiscoveredEndpoint>& rawEndpoints,
    const std::vector<std::pair<std::string, net::HostProtocolKind>>& userOverrides = {}) {
    std::vector<UnifiedPcCard> cards;
    for (const auto& ep : rawEndpoints) {
        const std::string normMac = normalizeMacAddress(ep.macAddress);
        auto matchIt = std::find_if(cards.begin(), cards.end(), [&](const UnifiedPcCard& card) {
            if (!normMac.empty() && !card.normalizedMac.empty() && card.normalizedMac == normMac) {
                return true;
            }
            if (!ep.ipv4.empty() && !card.ipv4.empty() && card.ipv4 == ep.ipv4) { return true; }
            return false;
        });

        if (matchIt == cards.end()) {
            UnifiedPcCard card{};
            card.primaryId = ep.id;
            card.displayName = ep.name;
            card.ipv4 = ep.ipv4;
            card.normalizedMac = normMac;
            card.active = ep;
            card.endpoints.push_back(ep);
            cards.push_back(std::move(card));
            continue;
        }

        if (matchIt->normalizedMac.empty() && !normMac.empty()) {
            matchIt->normalizedMac = normMac;
        }
        if (matchIt->ipv4.empty() && !ep.ipv4.empty()) { matchIt->ipv4 = ep.ipv4; }
        if (matchIt->displayName.empty() && !ep.name.empty()) { matchIt->displayName = ep.name; }

        // Avoid duplicating the exact same protocol+id entry in one card.
        const bool alreadyHasProto = std::any_of(
            matchIt->endpoints.begin(), matchIt->endpoints.end(), [&](const DiscoveredEndpoint& e) {
                return e.protocol == ep.protocol && e.id == ep.id;
            });
        if (!alreadyHasProto) { matchIt->endpoints.push_back(ep); }
    }

    for (auto& card : cards) {
        // Check whether the user pinned an explicit protocol for this PC.
        std::optional<net::HostProtocolKind> overrideProto;
        for (const auto& [key, proto] : userOverrides) {
            if (key == card.primaryId ||
                (!card.normalizedMac.empty() && key == card.normalizedMac) ||
                (!card.ipv4.empty() && key == card.ipv4)) {
                overrideProto = proto;
                break;
            }
        }

        const DiscoveredEndpoint* chosen = &card.endpoints.front();
        if (overrideProto.has_value()) {
            for (const auto& ep : card.endpoints) {
                if (ep.protocol == *overrideProto) {
                    chosen = &ep;
                    break;
                }
            }
        } else {
            int bestScore = protocolPriorityScore(*chosen);
            for (const auto& ep : card.endpoints) {
                const int s = protocolPriorityScore(ep);
                if (s > bestScore) {
                    bestScore = s;
                    chosen = &ep;
                }
            }
        }
        card.active = *chosen;
        card.primaryId = chosen->id;
        if (!chosen->name.empty()) { card.displayName = chosen->name; }
    }
    return cards;
}

} // namespace dish::reducer
