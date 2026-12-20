// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Private-IP-literal classification, from the string alone with no DNS. Both
// discovery and the connect guard vet addresses through this, so a hostile beacon
// cannot point a dish at an arbitrary internet host.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dish::net {

// True iff `host` is a private/loopback/link-local/CGNAT(100.64.0.0/10)/unique-local
// IPv4 or IPv6 literal. Surrounding "[...]" brackets (IPv6 URL-authority form) are
// stripped first. Returns false for hostnames, malformed literals, and public addresses.
bool isPrivateHostLiteral(const std::string& host);

// True iff `host` parses as an IPv4 or IPv6 literal (with optional "[...]"
// brackets stripped for IPv6). Returns false for DNS/mDNS hostnames.
bool isIpLiteral(const std::string& host);

// Whether a satellite at `host` can be dialled at all. A satellite is LAN-only, and it listens on
// IPv4 alone (every socket it opens is AF_INET), so a private IPv6 literal is local and still
// unreachable.
enum class SatelliteHostVerdict : std::uint8_t { Reachable, NotLocal, NotIpv4 };
SatelliteHostVerdict classifySatelliteHost(const std::string& host);

// Outcome of validating DNS/mDNS resolution results for a Satellite hostname:
// prefers the first private IPv4 address and otherwise distinguishes unresolved
// hosts, public-only results, and IPv6-only results.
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

// Picks the best resolved IP literal for a Moonlight hostname (prefers private
// IPv4, then any IPv4, then private/any IPv6).
std::optional<std::string> pickMoonlightResolvedAddress(const std::vector<std::string>& candidates);

} // namespace dish::net
