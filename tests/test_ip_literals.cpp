// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/HostAddressParser.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using dish::net::isPrivateHostLiteral;

TEST_CASE("isPrivateHostLiteral accepts private IPv4 / IPv6 literals", "[iplit]") {
    CHECK(isPrivateHostLiteral("10.0.0.5"));        // 10/8
    CHECK(isPrivateHostLiteral("172.16.0.1"));      // bottom of 172.16/12
    CHECK(isPrivateHostLiteral("172.31.255.255"));  // top of 172.16/12
    CHECK(isPrivateHostLiteral("192.168.1.1"));     // 192.168/16
    CHECK(isPrivateHostLiteral("169.254.1.1"));     // 169.254/16 link-local
    CHECK(isPrivateHostLiteral("127.0.0.1"));       // 127/8 loopback
    CHECK(isPrivateHostLiteral("100.64.0.0"));      // bottom of 100.64/10 (RFC 6598 / Tailscale)
    CHECK(isPrivateHostLiteral("100.100.42.7"));    // interior of 100.64/10
    CHECK(isPrivateHostLiteral("100.127.255.255")); // top of 100.64/10
    CHECK(isPrivateHostLiteral("::1"));             // IPv6 loopback
    CHECK(isPrivateHostLiteral("fe80::1"));         // fe80::/10 link-local
    CHECK(isPrivateHostLiteral("[fe80::1]"));       // bracketed authority form
    CHECK(isPrivateHostLiteral("fc00::1"));         // fc00::/7 unique-local
}

TEST_CASE("isPrivateHostLiteral rejects public literals and hostnames", "[iplit]") {
    CHECK_FALSE(isPrivateHostLiteral("8.8.8.8"));        // public
    CHECK_FALSE(isPrivateHostLiteral("172.32.0.1"));     // just past 172.16/12
    CHECK_FALSE(isPrivateHostLiteral("11.0.0.1"));       // 11.x is public (only 10/8 private)
    CHECK_FALSE(isPrivateHostLiteral("172.15.0.1"));     // just below 172.16/12
    CHECK_FALSE(isPrivateHostLiteral("100.63.255.255")); // just below 100.64/10
    CHECK_FALSE(isPrivateHostLiteral("100.128.0.0"));    // just past 100.64/10
    CHECK_FALSE(isPrivateHostLiteral("example.com"));    // hostname, not a literal
    CHECK_FALSE(isPrivateHostLiteral(""));               // empty
    CHECK_FALSE(isPrivateHostLiteral("999.1.1.1"));      // octet out of range
    CHECK_FALSE(isPrivateHostLiteral("1.2.3"));          // too few octets
}

TEST_CASE("isPrivateHostLiteral handles IPv6 edge forms", "[iplit]") {
    CHECK(isPrivateHostLiteral("fd12:3456:789a::1"));          // fd00::/8 (part of fc00::/7)
    CHECK_FALSE(isPrivateHostLiteral("2001:4860:4860::8888")); // public IPv6
    CHECK_FALSE(isPrivateHostLiteral("fe80::1%eth0"));         // zone id rejected
    CHECK_FALSE(isPrivateHostLiteral("::ffff:8.8.8.8"));  // v4-mapped, high bytes 0 -> not private
    CHECK_FALSE(isPrivateHostLiteral("::ffff:10.0.0.1")); // v4-mapped, high bytes 0 -> not private
}

// The satellite binds AF_INET only (its UDP receiver, its HTTPS listener on
// 0.0.0.0, its beacon and mDNS responder), so a private IPv6 literal is local
// and still unreachable.
TEST_CASE("classifySatelliteHost: a private IPv4 literal is reachable", "[iplit][satellite]") {
    using dish::net::classifySatelliteHost;
    using dish::net::SatelliteHostVerdict;
    CHECK(classifySatelliteHost("10.0.0.5") == SatelliteHostVerdict::Reachable);
    CHECK(classifySatelliteHost("192.168.1.1") == SatelliteHostVerdict::Reachable);
    CHECK(classifySatelliteHost("127.0.0.1") == SatelliteHostVerdict::Reachable);
    CHECK(classifySatelliteHost("100.64.0.0") == SatelliteHostVerdict::Reachable);
    CHECK(classifySatelliteHost("100.127.255.255") == SatelliteHostVerdict::Reachable);
}

TEST_CASE("classifySatelliteHost: a private IPv6 literal is local but not IPv4",
          "[iplit][satellite]") {
    using dish::net::classifySatelliteHost;
    using dish::net::SatelliteHostVerdict;
    CHECK(classifySatelliteHost("fd00::5") == SatelliteHostVerdict::NotIpv4);
    CHECK(classifySatelliteHost("[fd00::5]") == SatelliteHostVerdict::NotIpv4);
    CHECK(classifySatelliteHost("fe80::1") == SatelliteHostVerdict::NotIpv4);
    CHECK(classifySatelliteHost("::1") == SatelliteHostVerdict::NotIpv4);
}

TEST_CASE("classifySatelliteHost: a public literal or a hostname is not local, whatever its family",
          "[iplit][satellite]") {
    using dish::net::classifySatelliteHost;
    using dish::net::SatelliteHostVerdict;
    CHECK(classifySatelliteHost("8.8.8.8") == SatelliteHostVerdict::NotLocal);
    CHECK(classifySatelliteHost("100.63.255.255") == SatelliteHostVerdict::NotLocal);
    CHECK(classifySatelliteHost("100.128.0.0") == SatelliteHostVerdict::NotLocal);
    CHECK(classifySatelliteHost("2001:4860:4860::8888") == SatelliteHostVerdict::NotLocal);
    CHECK(classifySatelliteHost("example.com") == SatelliteHostVerdict::NotLocal);
    CHECK(classifySatelliteHost("") == SatelliteHostVerdict::NotLocal);
}

TEST_CASE("isIpLiteral distinguishes numeric literals from hostnames", "[iplit]") {
    using dish::net::isIpLiteral;
    CHECK(isIpLiteral("192.168.1.50"));
    CHECK(isIpLiteral("8.8.8.8"));
    CHECK(isIpLiteral("fe80::1"));
    CHECK(isIpLiteral("[fd00::5]"));
    CHECK_FALSE(isIpLiteral("den-pc.local"));
    CHECK_FALSE(isIpLiteral("localhost"));
    CHECK_FALSE(isIpLiteral(""));
    CHECK_FALSE(isIpLiteral("999.1.1.1"));
}

TEST_CASE("pickPrivateIpv4ForSatellite validates resolved addresses post-lookup",
          "[iplit][satellite]") {
    using dish::net::pickPrivateIpv4ForSatellite;
    using dish::net::ResolvedSatelliteHostKind;

    // Prefers private IPv4 even when IPv6 or public IPv4 is also present.
    const auto lanHit = pickPrivateIpv4ForSatellite({"fe80::1", "203.0.113.5", "192.168.1.42"});
    CHECK(lanHit.kind == ResolvedSatelliteHostKind::ValidPrivateIpv4);
    CHECK(lanHit.ipv4 == "192.168.1.42");

    const auto publicOnly = pickPrivateIpv4ForSatellite({"203.0.113.5"});
    CHECK(publicOnly.kind == ResolvedSatelliteHostKind::PublicOnly);
    CHECK(publicOnly.ipv4.empty());

    const auto publicV6Only = pickPrivateIpv4ForSatellite({"2001:4860:4860::8888"});
    CHECK(publicV6Only.kind == ResolvedSatelliteHostKind::PublicOnly);

    const auto ipv6Only = pickPrivateIpv4ForSatellite({"fe80::1", "[fd00::5]"});
    CHECK(ipv6Only.kind == ResolvedSatelliteHostKind::Ipv6Only);

    // Tailscale MagicDNS (*.ts.net) commonly returns both ULA IPv6 and 100.64.0.0/10 IPv4.
    const auto tailscaleHit = pickPrivateIpv4ForSatellite({"fd7a:115c:a1e0::1", "100.64.12.34"});
    CHECK(tailscaleHit.kind == ResolvedSatelliteHostKind::ValidPrivateIpv4);
    CHECK(tailscaleHit.ipv4 == "100.64.12.34");

    const auto cgnatEdges =
        pickPrivateIpv4ForSatellite({"100.63.255.255", "100.128.0.0", "100.127.255.255"});
    CHECK(cgnatEdges.kind == ResolvedSatelliteHostKind::ValidPrivateIpv4);
    CHECK(cgnatEdges.ipv4 == "100.127.255.255");

    const auto cgnatOutside = pickPrivateIpv4ForSatellite({"100.63.255.255", "100.128.0.0"});
    CHECK(cgnatOutside.kind == ResolvedSatelliteHostKind::PublicOnly);
    CHECK(cgnatOutside.ipv4.empty());

    const auto empty = pickPrivateIpv4ForSatellite({});
    CHECK(empty.kind == ResolvedSatelliteHostKind::Unresolved);
}

TEST_CASE("octal-ambiguous IPv4 leading zeros are rejected everywhere", "[iplit][security]") {
    using dish::net::classifySatelliteHost;
    using dish::net::isIpLiteral;
    using dish::net::pickPrivateIpv4ForSatellite;
    using dish::net::ResolvedSatelliteHostKind;
    using dish::net::SatelliteHostVerdict;

    // Leading-zero octets like 010.8.8.8 would parse as decimal 10.8.8.8 in a naive
    // parser while QUrl/WHATWG/WinSock inet_aton treat 010 as octal 8.8.8.8 (public).
    for (const char* const bad :
         {"010.8.8.8", "100.064.0.1", "0127.0.0.1", "127.0.0.01", "00.0.0.0", "192.168.01.1"}) {
        CHECK_FALSE(isPrivateHostLiteral(bad));
        CHECK_FALSE(isIpLiteral(bad));
        CHECK(classifySatelliteHost(bad) == SatelliteHostVerdict::NotLocal);
    }

    const auto picked = pickPrivateIpv4ForSatellite({"010.8.8.8", "100.064.0.1", "0127.0.0.1"});
    CHECK(picked.kind == ResolvedSatelliteHostKind::Unresolved);
    CHECK(picked.ipv4.empty());

    const auto pickedFallback = pickPrivateIpv4ForSatellite({"010.8.8.8", "10.0.0.5"});
    CHECK(pickedFallback.kind == ResolvedSatelliteHostKind::ValidPrivateIpv4);
    CHECK(pickedFallback.ipv4 == "10.0.0.5");

    // Single-digit zero octets remain valid.
    CHECK(isPrivateHostLiteral("10.0.0.5"));
    CHECK(isPrivateHostLiteral("100.64.0.0"));
    CHECK(isPrivateHostLiteral("127.0.0.1"));
    CHECK(isPrivateHostLiteral("192.168.0.1"));
}

TEST_CASE("pickMoonlightResolvedAddress prefers private IPv4, falls back to IPv4 or IPv6",
          "[iplit][moonlight]") {
    using dish::net::pickMoonlightResolvedAddress;

    CHECK(pickMoonlightResolvedAddress({"fe80::1", "10.0.0.15"}) ==
          std::optional<std::string>{"10.0.0.15"});
    CHECK(pickMoonlightResolvedAddress({"fe80::1", "203.0.113.5"}) ==
          std::optional<std::string>{"203.0.113.5"});
    CHECK(pickMoonlightResolvedAddress({"2001:4860:4860::8888", "[fd00::5]"}) ==
          std::optional<std::string>{"fd00::5"});
    CHECK_FALSE(pickMoonlightResolvedAddress({}).has_value());
}

TEST_CASE("parseAddressTarget classifies Tailscale/ULA as LAN and rejects octal/malformed literals",
          "[iplit][security]") {
    using dish::net::parseAddressTarget;

    const auto tailscale = parseAddressTarget("100.64.0.1");
    CHECK(tailscale.valid);
    CHECK(tailscale.isLan);

    const auto ula = parseAddressTarget("fd00::1");
    CHECK(ula.valid);
    CHECK(ula.isLan);

    CHECK_FALSE(parseAddressTarget("010.8.8.8").valid);
    CHECK_FALSE(parseAddressTarget("100.064.0.1").valid);
    CHECK_FALSE(parseAddressTarget("fd00:garbage").valid);
}
