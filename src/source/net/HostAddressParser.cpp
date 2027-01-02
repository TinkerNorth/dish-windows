// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/HostAddressParser.h"

#include <ws2tcpip.h>

#include <QHostAddress>
#include <QUrl>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>

namespace dish::net {

namespace {

std::string_view trimAscii(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1U);
    }
    return sv;
}

bool hasWhitespaceOrControl(std::string_view sv) noexcept {
    return std::any_of(sv.begin(), sv.end(), [](char ch) {
        const auto uc = static_cast<unsigned char>(ch);
        return std::isspace(uc) != 0 || uc < 0x20U || uc == 0x7FU;
    });
}

std::string stripBrackets(const std::string& host) {
    if (host.size() >= 2U && host.front() == '[' && host.back() == ']') {
        return host.substr(1U, host.size() - 2U);
    }
    return host;
}

// Strict decimal dotted-quad IPv4 via inet_pton plus canonical roundtrip check, which rejects
// leading-zero octal forms ("010.8.8.8", "100.064.0.1"), shorthand forms, and trailing garbage.
std::optional<QHostAddress> parseStrictIpv4(const std::string& host) {
    if (host.empty() || host.find('\0') != std::string::npos) { return std::nullopt; }
    in_addr addr{};
    if (::inet_pton(AF_INET, host.c_str(), &addr) != 1) { return std::nullopt; }
    QHostAddress qa(ntohl(addr.s_addr));
    if (qa.toString().toStdString() != host) { return std::nullopt; }
    return qa;
}

// Strict RFC 4291 IPv6 via inet_pton: rejects zone IDs ('%'), embedded octal IPv4, and
// malformed compression (e.g. 8 groups with "::").
std::optional<QHostAddress> parseStrictIpv6(const std::string& host) {
    if (host.empty() || host.find('\0') != std::string::npos ||
        host.find('%') != std::string::npos) {
        return std::nullopt;
    }
    // RFC 4291 §2.2: "::" must compress at least one 16-bit group (8 explicit groups with "::"
    // is illegal even if a platform inet_pton is lenient).
    if (const std::size_t comp = host.find("::"); comp != std::string::npos) {
        const auto head = std::string_view(host).substr(0U, comp);
        const auto tail = std::string_view(host).substr(comp + 2U);
        const bool hasEmbeddedV4 = tail.find('.') != std::string_view::npos;
        const std::size_t headGroups =
            head.empty() ? 0U
                         : static_cast<std::size_t>(std::count(head.begin(), head.end(), ':')) + 1U;
        const std::size_t tailGroups =
            tail.empty() ? 0U
                         : static_cast<std::size_t>(std::count(tail.begin(), tail.end(), ':')) +
                               1U + (hasEmbeddedV4 ? 1U : 0U);
        if (headGroups + tailGroups >= 8U) { return std::nullopt; }
    }
    if (const std::size_t dot = host.find('.'); dot != std::string::npos) {
        const std::size_t lastColon = host.rfind(':');
        if (lastColon == std::string::npos || !parseStrictIpv4(host.substr(lastColon + 1U))) {
            return std::nullopt;
        }
    }
    in6_addr addr{};
    if (::inet_pton(AF_INET6, host.c_str(), &addr) != 1) { return std::nullopt; }
    return QHostAddress(addr.s6_addr);
}

bool isPrivateIpv4(const QHostAddress& addr) {
    static const auto kCgnat = QHostAddress::parseSubnet(QStringLiteral("100.64.0.0/10"));
    return addr.isLoopback() || addr.isLinkLocal() || addr.isPrivateUse() ||
           addr.isInSubnet(kCgnat);
}

// Strict IPv6 private check: loopback (::1), unique-local (fc00::/7), link-local (fe80::/10).
// Explicitly excludes IPv4-mapped IPv6 (::ffff:10.0.0.1).
bool isPrivateIpv6(const QHostAddress& addr) {
    return addr.isLoopback() || addr.isUniqueLocalUnicast() || addr.isLinkLocal();
}

bool isAllDigitsAndDots(std::string_view sv) noexcept {
    if (sv.empty()) { return false; }
    return std::all_of(sv.begin(), sv.end(),
                       [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
}

bool isHexNumericLabel(std::string_view label) noexcept {
    if (label.size() < 3U || label[0] != '0' || (label[1] != 'x' && label[1] != 'X')) {
        return false;
    }
    return std::all_of(label.begin() + 2, label.end(), [](char c) {
        const auto uc = static_cast<unsigned char>(c);
        return std::isxdigit(uc) != 0;
    });
}

bool isValidHostnameViaUrl(std::string_view host) {
    if (host.empty() || host.front() == '.' || host.back() == '.' ||
        host.find('%') != std::string_view::npos) {
        return false;
    }
    if (isAllDigitsAndDots(host)) { return parseStrictIpv4(std::string(host)).has_value(); }
    // Reject hex/mixed-radix IPv4 literals ("0x7f000001", "0x7f.0.0.1", "192.168.1.0x1",
    // "0177.0.0.0x1") and any non-canonical host that WHATWG QUrl normalizes to IPv4.
    const std::size_t lastDot = host.rfind('.');
    const std::string_view lastLabel =
        (lastDot == std::string_view::npos) ? host : host.substr(lastDot + 1U);
    if (isHexNumericLabel(lastLabel) || isAllDigitsAndDots(lastLabel)) { return false; }

    const QByteArray raw =
        QByteArrayLiteral("http://") + QByteArray(host.data(), static_cast<qsizetype>(host.size()));
    const QUrl url = QUrl::fromEncoded(raw, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || url.port() != -1 ||
        !url.path().isEmpty() || !url.query().isEmpty() || !url.fragment().isEmpty()) {
        return false;
    }
    return !parseStrictIpv4(url.host().toStdString()).has_value();
}

bool isLikelyLanHost(const std::string& host) {
    if (isPrivateHostLiteral(host)) { return true; }
    if (isIpLiteral(host)) { return false; }
    if (host == "localhost") { return true; }
    if (host.find('.') == std::string::npos && host.find(':') == std::string::npos) { return true; }
    constexpr std::string_view kLocal = ".local";
    return host.size() > kLocal.size() &&
           host.compare(host.size() - kLocal.size(), kLocal.size(), kLocal) == 0;
}

} // namespace

bool isPrivateHostLiteral(const std::string& host) {
    const std::string h = stripBrackets(host);
    if (const auto v4 = parseStrictIpv4(h)) { return isPrivateIpv4(*v4); }
    if (const auto v6 = parseStrictIpv6(h)) { return isPrivateIpv6(*v6); }
    return false;
}

bool isIpLiteral(const std::string& host) {
    const std::string h = stripBrackets(host);
    return parseStrictIpv4(h).has_value() || parseStrictIpv6(h).has_value();
}

SatelliteHostVerdict classifySatelliteHost(const std::string& host) {
    if (!isPrivateHostLiteral(host)) { return SatelliteHostVerdict::NotLocal; }
    return parseStrictIpv4(host).has_value() ? SatelliteHostVerdict::Reachable
                                             : SatelliteHostVerdict::NotIpv4;
}

ResolvedSatelliteChoice pickPrivateIpv4ForSatellite(const std::vector<std::string>& candidates) {
    bool sawPublic = false;
    bool sawPrivateIpv6 = false;
    for (const std::string& raw : candidates) {
        const std::string h = stripBrackets(raw);
        if (const auto v4 = parseStrictIpv4(h)) {
            if (isPrivateIpv4(*v4)) { return {ResolvedSatelliteHostKind::ValidPrivateIpv4, h}; }
            sawPublic = true;
            continue;
        }
        if (const auto v6 = parseStrictIpv6(h)) {
            if (isPrivateIpv6(*v6)) {
                sawPrivateIpv6 = true;
            } else {
                sawPublic = true;
            }
        }
    }
    if (sawPublic) { return {ResolvedSatelliteHostKind::PublicOnly, {}}; }
    if (sawPrivateIpv6) { return {ResolvedSatelliteHostKind::Ipv6Only, {}}; }
    return {ResolvedSatelliteHostKind::Unresolved, {}};
}

std::optional<std::string>
pickMoonlightResolvedAddress(const std::vector<std::string>& candidates) {
    std::optional<std::string> anyV4;
    std::optional<std::string> privateV6;
    std::optional<std::string> anyV6;
    for (const std::string& raw : candidates) {
        std::string h = stripBrackets(raw);
        if (const auto v4 = parseStrictIpv4(h)) {
            if (isPrivateIpv4(*v4)) { return h; }
            if (!anyV4.has_value()) { anyV4 = h; }
            continue;
        }
        if (const auto v6 = parseStrictIpv6(h)) {
            if (isPrivateIpv6(*v6) && !privateV6.has_value()) { privateV6 = h; }
            if (!anyV6.has_value()) { anyV6 = h; }
        }
    }
    if (anyV4.has_value()) { return anyV4; }
    if (privateV6.has_value()) { return privateV6; }
    return anyV6;
}

std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5U) { return std::nullopt; }
    int value = 0;
    const auto [end, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (ec != std::errc{} || end != sv.data() + sv.size() || value < 1 || value > 65535) {
        return std::nullopt;
    }
    return value;
}

std::optional<ParsedHostPort> parseHostPort(std::string_view raw, int defaultPort) {
    if (defaultPort < 1 || defaultPort > 65535) { return std::nullopt; }
    const std::string_view trimmed = trimAscii(raw);
    if (trimmed.empty() || hasWhitespaceOrControl(trimmed)) { return std::nullopt; }
    if (trimmed.find("://") != std::string_view::npos ||
        trimmed.find('/') != std::string_view::npos ||
        trimmed.find('@') != std::string_view::npos ||
        trimmed.find('?') != std::string_view::npos ||
        trimmed.find('#') != std::string_view::npos) {
        return std::nullopt;
    }

    if (trimmed.front() == '[') {
        const std::size_t close = trimmed.find(']');
        if (close == std::string_view::npos || close <= 1U) { return std::nullopt; }
        const std::string host(trimmed.substr(1U, close - 1U));
        if (!parseStrictIpv6(host).has_value()) { return std::nullopt; }
        const std::string_view tail = trimmed.substr(close + 1U);
        if (tail.empty()) { return ParsedHostPort{host, defaultPort, false}; }
        if (tail.front() != ':') { return std::nullopt; }
        const auto port = parseStrictPort(tail.substr(1U));
        if (!port.has_value()) { return std::nullopt; }
        return ParsedHostPort{host, *port, true};
    }

    if (trimmed.find(']') != std::string_view::npos) { return std::nullopt; }

    const std::size_t firstColon = trimmed.find(':');
    if (firstColon == std::string_view::npos) {
        if (!isValidHostnameViaUrl(trimmed)) { return std::nullopt; }
        return ParsedHostPort{std::string(trimmed), defaultPort, false};
    }
    if (firstColon != trimmed.rfind(':')) {
        const std::string host(trimmed);
        if (!parseStrictIpv6(host).has_value()) { return std::nullopt; }
        return ParsedHostPort{host, defaultPort, false};
    }

    const std::string_view host = trimmed.substr(0U, firstColon);
    const auto port = parseStrictPort(trimmed.substr(firstColon + 1U));
    if (host.empty() || !port.has_value() || !isValidHostnameViaUrl(host)) { return std::nullopt; }
    return ParsedHostPort{std::string(host), *port, true};
}

ParsedHostAddress parseAddressTarget(std::string_view raw) {
    ParsedHostAddress out{};
    raw = trimAscii(raw);
    if (raw.empty()) { return out; }
    if (raw.rfind("https://", 0U) == 0U) {
        raw.remove_prefix(8U);
    } else if (raw.rfind("http://", 0U) == 0U) {
        raw.remove_prefix(7U);
    }
    if (const std::size_t slash = raw.find('/'); slash != std::string_view::npos) {
        raw = raw.substr(0U, slash);
    }
    const auto parsed = parseHostPort(raw, kSatelliteDefaultPort);
    if (!parsed.has_value()) { return out; }
    out.valid = true;
    out.host = parsed->host;
    if (parsed->explicitPort) { out.explicitPort = parsed->port; }
    out.isLan = isLikelyLanHost(out.host);
    return out;
}

} // namespace dish::net
