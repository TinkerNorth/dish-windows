// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unified IP-literal classification, host[:port] parsing, and Custom Connection
// address-target parsing backed by strict octal-free inet_pton, QHostAddress,
// and QUrl::StrictMode. Header stays QtNetwork-free so dish_composer may
// include it directly.

#pragma once

#include "core/net/AutoProbe.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::net {

struct ParsedHostPort {
    std::string host;
    int port = 0;
    bool explicitPort = false;

    bool operator==(const ParsedHostPort&) const = default;
};

// True iff `host` is a private/loopback/link-local/CGNAT(100.64.0.0/10)/unique-local
// IPv4 or IPv6 literal. Surrounding "[...]" brackets (IPv6 URL-authority form) are
// stripped first. Rejects octal-ambiguous IPv4, IPv6 zone IDs, and v4-mapped IPv6.
bool isPrivateHostLiteral(const std::string& host);

// True iff `host` parses as a strict IPv4 or IPv6 literal (with optional "[...]"
// brackets stripped for IPv6). Returns false for DNS/mDNS hostnames and octal IPv4.
bool isIpLiteral(const std::string& host);

enum class SatelliteHostVerdict : std::uint8_t { Reachable, NotLocal, NotIpv4 };
SatelliteHostVerdict classifySatelliteHost(const std::string& host);

enum class ResolvedSatelliteHostKind : std::uint8_t {
    ValidPrivateIpv4,
    Unresolved,
    PublicOnly,
    Ipv6Only,
};

struct ResolvedSatelliteChoice {
    ResolvedSatelliteHostKind kind = ResolvedSatelliteHostKind::Unresolved;
    std::string ipv4;

    bool operator==(const ResolvedSatelliteChoice&) const = default;
};

ResolvedSatelliteChoice pickPrivateIpv4ForSatellite(const std::vector<std::string>& candidates);

std::optional<std::string> pickMoonlightResolvedAddress(const std::vector<std::string>& candidates);

// Strict port parser: accepts decimal integers in [1, 65535] with no extra characters.
std::optional<int> parseStrictPort(std::string_view sv) noexcept;

// Strict host[:port] parser for Satellite/Moonlight addresses. Rejects URI schemes,
// paths, whitespace/control chars, invalid ports, and octal-ambiguous IPv4.
std::optional<ParsedHostPort> parseHostPort(std::string_view raw, int defaultPort);

// Custom Connection address parser (D-98): accepts optional http(s):// scheme and
// trailing path, classifies LAN vs WAN (including Tailscale 100.64.0.0/10 and
// IPv6 ULA/link-local), and rejects malformed IPv6 or octal-ambiguous IPv4.
ParsedHostAddress parseAddressTarget(std::string_view raw);

} // namespace dish::net
