// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure parallel auto-probe decision engine for Custom Connection (D-98):
// 800 ms LAN deadline (2500 ms WAN/VPN), explicit-port fast routing, and
// priority tie-breaking when a PC runs multiple protocols simultaneously.
// Address parsing & private-IP classification live in
// source/net/HostAddressParser.{h,cpp}.

#pragma once

#include "core/moonlight/HostVendor.h"
#include "core/net/HostProtocolAdapter.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dish::net {

inline constexpr int kAutoProbeLanTimeoutMs = 800;
inline constexpr int kAutoProbeWanTimeoutMs = 2500;
inline constexpr int kSatelliteDefaultPort = 9443;
inline constexpr int kGameStreamDefaultHttpPort = 47989;
inline constexpr int kGameStreamDefaultHttpsPort = 47984;
inline constexpr int kPunktfunkDefaultPort = 47990;
inline constexpr int kPunktfunkAltPort = 9777;

enum class ExplicitProtocolChoice : std::uint8_t {
    Auto = 0U,
    Satellite = 1U,
    GameStream = 2U,
    Punktfunk = 3U,
};

struct ParsedHostAddress {
    bool valid = false;
    std::string host;
    std::optional<int> explicitPort;
    bool isLan = true;
};

struct ProbeTarget {
    HostProtocolKind protocol = HostProtocolKind::Satellite;
    std::string host;
    int port = 0;
    int timeoutMs = kAutoProbeLanTimeoutMs;
};

struct ProbeAnswer {
    HostProtocolKind protocol = HostProtocolKind::Satellite;
    moonlight::HostVendor vendor = moonlight::HostVendor::Unknown;
    std::string hostName;
    std::string ipv4;
    std::string macAddress;
    int port = 0;
    bool paired = false;
};

struct AutoProbeOutcome {
    enum class Kind : std::uint8_t {
        Unreachable,
        SingleMatch,
        MultipleMatches,
    };
    Kind kind = Kind::Unreachable;
    ProbeAnswer primary{};
    std::vector<ProbeAnswer> matches;
};

inline std::vector<ProbeTarget>
buildAutoProbePlan(const ParsedHostAddress& parsed,
                   ExplicitProtocolChoice overrideChoice = ExplicitProtocolChoice::Auto) {
    std::vector<ProbeTarget> plan;
    if (!parsed.valid) { return plan; }
    const int timeoutMs = parsed.isLan ? kAutoProbeLanTimeoutMs : kAutoProbeWanTimeoutMs;

    if (overrideChoice == ExplicitProtocolChoice::Satellite) {
        plan.push_back(ProbeTarget{HostProtocolKind::Satellite, parsed.host,
                                   parsed.explicitPort.value_or(kSatelliteDefaultPort), timeoutMs});
        return plan;
    }
    if (overrideChoice == ExplicitProtocolChoice::GameStream) {
        plan.push_back(ProbeTarget{HostProtocolKind::GameStream, parsed.host,
                                   parsed.explicitPort.value_or(kGameStreamDefaultHttpPort),
                                   timeoutMs});
        return plan;
    }
    if (overrideChoice == ExplicitProtocolChoice::Punktfunk) {
        plan.push_back(ProbeTarget{HostProtocolKind::Punktfunk, parsed.host,
                                   parsed.explicitPort.value_or(kPunktfunkDefaultPort), timeoutMs});
        return plan;
    }

    // Auto mode: explicit port routes directly to matching protocol.
    if (parsed.explicitPort.has_value()) {
        const int port = *parsed.explicitPort;
        if (port == kGameStreamDefaultHttpPort || port == kGameStreamDefaultHttpsPort) {
            plan.push_back(ProbeTarget{HostProtocolKind::GameStream, parsed.host, port, timeoutMs});
            return plan;
        }
        if (port == kPunktfunkAltPort || port == kPunktfunkDefaultPort) {
            plan.push_back(ProbeTarget{HostProtocolKind::Punktfunk, parsed.host, port, timeoutMs});
            return plan;
        }
        plan.push_back(ProbeTarget{HostProtocolKind::Satellite, parsed.host, port, timeoutMs});
        return plan;
    }

    // No explicit port: fire all 3 probes concurrently within the LAN 800 ms budget.
    plan.push_back(
        ProbeTarget{HostProtocolKind::Satellite, parsed.host, kSatelliteDefaultPort, timeoutMs});
    plan.push_back(ProbeTarget{HostProtocolKind::GameStream, parsed.host,
                               kGameStreamDefaultHttpPort, timeoutMs});
    plan.push_back(
        ProbeTarget{HostProtocolKind::Punktfunk, parsed.host, kPunktfunkDefaultPort, timeoutMs});
    return plan;
}

inline int probePriority(const ProbeAnswer& a) noexcept {
    int score = a.paired ? 1000 : 0;
    switch (a.protocol) {
    case HostProtocolKind::Satellite:
        return score + 50;
    case HostProtocolKind::Punktfunk:
        return score + 40;
    case HostProtocolKind::GameStream:
        return score + ((a.vendor == moonlight::HostVendor::Apollo ||
                         a.vendor == moonlight::HostVendor::Vibepollo)
                            ? 30
                            : 20);
    }
    return score;
}

inline AutoProbeOutcome resolveAutoProbeOutcome(std::vector<ProbeAnswer> answers) {
    AutoProbeOutcome out{};
    if (answers.empty()) {
        out.kind = AutoProbeOutcome::Kind::Unreachable;
        return out;
    }
    std::sort(answers.begin(), answers.end(), [](const ProbeAnswer& a, const ProbeAnswer& b) {
        return probePriority(a) > probePriority(b);
    });
    out.primary = answers.front();
    out.kind = (answers.size() == 1U) ? AutoProbeOutcome::Kind::SingleMatch
                                      : AutoProbeOutcome::Kind::MultipleMatches;
    out.matches = std::move(answers);
    return out;
}

} // namespace dish::net
