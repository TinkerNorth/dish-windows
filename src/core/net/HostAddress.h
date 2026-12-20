// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure host[:port] parsing for Custom connection input across Satellite and
// Moonlight transports. Accepts bare IPv4, IPv4:port, hostnames, hostname:port,
// bracketed [IPv6], [IPv6]:port, and unbracketed IPv6 literals.

#pragma once

#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace dish::net {

struct ParsedHostPort {
    std::string host;
    int port = 0;
    bool explicitPort = false;

    bool operator==(const ParsedHostPort&) const = default;
};

namespace host_address_detail {

inline std::string_view trimAsciiWhitespace(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return sv;
}

inline bool containsWhitespaceOrControl(std::string_view sv) noexcept {
    for (const char ch : sv) {
        const auto uc = static_cast<unsigned char>(ch);
        if (std::isspace(uc) != 0 || uc < 0x20U || uc == 0x7FU) { return true; }
    }
    return false;
}

inline std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5) { return std::nullopt; }
    int value = 0;
    for (const char ch : sv) {
        if (ch < '0' || ch > '9') { return std::nullopt; }
        value = value * 10 + static_cast<int>(ch - '0');
    }
    if (value < 1 || value > 65535) { return std::nullopt; }
    return value;
}

} // namespace host_address_detail

inline std::optional<ParsedHostPort> parseHostPort(std::string_view raw, int defaultPort) {
    if (defaultPort < 1 || defaultPort > 65535) { return std::nullopt; }
    const std::string_view trimmed = host_address_detail::trimAsciiWhitespace(raw);
    if (trimmed.empty() || host_address_detail::containsWhitespaceOrControl(trimmed)) {
        return std::nullopt;
    }
    // Reject URI scheme prefixes (e.g. "https://192.168.1.50:9443") and path slashes
    // before colon counting so two colons are never misclassified as a bare IPv6 literal.
    if (trimmed.find("://") != std::string_view::npos ||
        trimmed.find('/') != std::string_view::npos) {
        return std::nullopt;
    }

    if (trimmed.front() == '[') {
        const std::size_t close = trimmed.find(']');
        if (close == std::string_view::npos || close <= 1) { return std::nullopt; }
        const std::string_view host = trimmed.substr(1, close - 1);
        const std::string_view tail = trimmed.substr(close + 1);
        if (tail.empty()) { return ParsedHostPort{std::string(host), defaultPort, false}; }
        if (tail.front() != ':') { return std::nullopt; }
        const std::optional<int> port = host_address_detail::parseStrictPort(tail.substr(1));
        if (!port.has_value()) { return std::nullopt; }
        return ParsedHostPort{std::string(host), *port, true};
    }

    if (trimmed.find(']') != std::string_view::npos) { return std::nullopt; }

    const std::size_t firstColon = trimmed.find(':');
    if (firstColon == std::string_view::npos) {
        return ParsedHostPort{std::string(trimmed), defaultPort, false};
    }

    const std::size_t lastColon = trimmed.rfind(':');
    if (firstColon != lastColon) {
        // Multiple colons without brackets denotes a literal IPv6 address.
        return ParsedHostPort{std::string(trimmed), defaultPort, false};
    }

    const std::string_view host = trimmed.substr(0, firstColon);
    const std::string_view portText = trimmed.substr(firstColon + 1);
    if (host.empty()) { return std::nullopt; }
    const std::optional<int> port = host_address_detail::parseStrictPort(portText);
    if (!port.has_value()) { return std::nullopt; }
    return ParsedHostPort{std::string(host), *port, true};
}

} // namespace dish::net
