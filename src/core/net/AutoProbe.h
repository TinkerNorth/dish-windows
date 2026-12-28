// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure address parser and parallel auto-probe decision engine for Custom
// Connection (D-98): single host[:port] entry retiring the explicit protocol
// picker, 800 ms LAN deadline (2500 ms WAN/VPN), explicit-port fast routing,
// and priority tie-breaking when a PC runs multiple protocols simultaneously.

#pragma once

#include "core/moonlight/HostVendor.h"
#include "core/net/HostProtocolAdapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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

inline bool isPrivateLanIpv4(std::string_view host) noexcept {
    // Parse a.b.c.d
    std::array<int, 4> octets{};
    std::size_t pos = 0U;
    for (int i = 0; i < 4; ++i) {
        const std::size_t dot = (i < 3) ? host.find('.', pos) : host.size();
        if (dot == std::string_view::npos || dot <= pos) { return false; }
        int val = -1;
        const auto [end, ec] = std::from_chars(host.data() + pos, host.data() + dot, val);
        if (ec != std::errc{} || end != host.data() + dot || val < 0 || val > 255) { return false; }
        octets[static_cast<std::size_t>(i)] = val;
        pos = dot + 1U;
    }
    if (octets[0] == 10 || octets[0] == 127) { return true; }
    if (octets[0] == 192 && octets[1] == 168) { return true; }
    if (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) { return true; }
    if (octets[0] == 169 && octets[1] == 254) { return true; }
    return false;
}

inline bool isPrivateLanIpv6(std::string_view host) noexcept {
    if (host == "::1") { return true; }
    if (host.size() < 4U) { return false; }
    const auto lower = [](char c) noexcept {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    const char c0 = lower(host[0]);
    const char c1 = lower(host[1]);
    const char c2 = lower(host[2]);
    const char c3 = lower(host[3]);
    // Link-local fe80::/10 (fe80..febf)
    if (c0 == 'f' && c1 == 'e' && (c2 == '8' || c2 == '9' || c2 == 'a' || c2 == 'b') &&
        std::isxdigit(static_cast<unsigned char>(c3)) != 0 &&
        host.find(':') != std::string_view::npos) {
        return true;
    }
    // Unique Local Address fc00::/7 (fc.. / fd..)
    if (c0 == 'f' && (c1 == 'c' || c1 == 'd') &&
        std::isxdigit(static_cast<unsigned char>(c2)) != 0 &&
        std::isxdigit(static_cast<unsigned char>(c3)) != 0 &&
        host.find(':') != std::string_view::npos) {
        return true;
    }
    return false;
}

inline bool isLikelyLanHostname(std::string_view host) noexcept {
    if (isPrivateLanIpv4(host) || isPrivateLanIpv6(host)) { return true; }
    if (host == "localhost") { return true; }
    // Bare hostname without dots or `.local` mDNS name is LAN (guard against
    // global IPv6 literals containing ':' which have no dots).
    if (host.find('.') == std::string_view::npos && host.find(':') == std::string_view::npos) {
        return true;
    }
    constexpr std::string_view kLocal = ".local";
    return host.size() > kLocal.size() && host.substr(host.size() - kLocal.size()) == kLocal;
}

inline ParsedHostAddress parseAddressTarget(std::string_view raw) {
    ParsedHostAddress out{};
    // Trim leading/trailing whitespace.
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())) != 0) {
        raw.remove_prefix(1U);
    }
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())) != 0) {
        raw.remove_suffix(1U);
    }
    if (raw.empty()) { return out; }

    // Strip optional http:// or https:// scheme.
    if (raw.rfind("https://", 0U) == 0U) {
        raw.remove_prefix(8U);
    } else if (raw.rfind("http://", 0U) == 0U) {
        raw.remove_prefix(7U);
    }
    // Strip trailing path.
    if (const std::size_t slash = raw.find('/'); slash != std::string_view::npos) {
        raw = raw.substr(0U, slash);
    }
    if (raw.empty()) { return out; }

    // Support bracketed IPv6 [::1]:port or host:port.
    if (raw.front() == '[') {
        const std::size_t close = raw.find(']');
        if (close == std::string_view::npos || close <= 1U) { return out; }
        out.host = std::string(raw.substr(1U, close - 1U));
        if (close + 1U < raw.size()) {
            if (raw[close + 1U] != ':') { return out; }
            const std::string_view portStr = raw.substr(close + 2U);
            int port = 0;
            const auto [end, ec] =
                std::from_chars(portStr.data(), portStr.data() + portStr.size(), port);
            if (ec != std::errc{} || end != portStr.data() + portStr.size() || port < 1 ||
                port > 65535) {
                return out;
            }
            out.explicitPort = port;
        }
        out.valid = !out.host.empty();
        out.isLan = isPrivateLanIpv6(out.host);
        return out;
    }

    const std::size_t colon = raw.rfind(':');
    if (colon != std::string_view::npos && raw.find(':') == colon) {
        const std::string_view hostPart = raw.substr(0U, colon);
        const std::string_view portPart = raw.substr(colon + 1U);
        if (hostPart.empty() || portPart.empty()) { return out; }
        int port = 0;
        const auto [end, ec] =
            std::from_chars(portPart.data(), portPart.data() + portPart.size(), port);
        if (ec != std::errc{} || end != portPart.data() + portPart.size() || port < 1 ||
            port > 65535) {
            return out;
        }
        out.host = std::string(hostPart);
        out.explicitPort = port;
    } else {
        out.host = std::string(raw);
    }
    out.valid = !out.host.empty();
    out.isLan = isLikelyLanHostname(out.host);
    return out;
}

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
