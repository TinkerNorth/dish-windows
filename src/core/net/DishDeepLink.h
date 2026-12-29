// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure allowlist parser and formatter for dish:// deep links (N-12) plus CLI
// launch-argument helpers. Security invariant: deep links may ONLY navigate or
// pre-fill a confirmation/connection dialog; they never auto-connect, auto-pair,
// auto-bind, auto-unbind, or auto-forget. Zero Qt and zero Win32.

#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dish::net {

inline constexpr std::size_t kMaxDeepLinkLength = 2048;
inline constexpr std::size_t kMaxDeepLinkIdLength = 128;
inline constexpr std::size_t kMaxDeepLinkFieldLength = 256;

enum class DeepLinkTarget : std::uint8_t {
    Home,
    BindingDetail,
    Controllers,
    ControllerDetail,
    Connections,
    PcDetail,
    Settings,
    Diagnostics,
    Setup,
    Scan,
    CustomConnection,
    PairRelay,
};

struct DishDeepLink {
    DeepLinkTarget target = DeepLinkTarget::Home;
    std::string id;
    std::string transport;
    std::string address;
    std::string name;
    // Optional explicit Satellite UDP streaming port (1..65535); 0 means omitted/default (9876).
    int udpPort = 0;
    // Pre-filled fields for confirmation-gated dish://pair-relay?code=...&host=...
    // (never auto-pairs or mutates state without explicit user confirmation).
    std::string code;
    std::string host;

    bool operator==(const DishDeepLink&) const = default;
};

namespace detail {

inline char asciiLower(char ch) noexcept {
    const auto u = static_cast<unsigned char>(ch);
    if (u >= static_cast<unsigned char>('A') && u <= static_cast<unsigned char>('Z')) {
        return static_cast<char>(u - static_cast<unsigned char>('A') +
                                 static_cast<unsigned char>('a'));
    }
    return ch;
}

inline std::string toAsciiLower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) { out.push_back(asciiLower(ch)); }
    return out;
}

inline bool isAsciiWhitespace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

inline std::string_view trimAscii(std::string_view input) noexcept {
    while (!input.empty() && isAsciiWhitespace(input.front())) { input.remove_prefix(1); }
    while (!input.empty() && isAsciiWhitespace(input.back())) { input.remove_suffix(1); }
    return input;
}

inline bool hasControlChars(std::string_view input) noexcept {
    for (const char ch : input) {
        const auto u = static_cast<unsigned char>(ch);
        if (u < 0x20U || u == 0x7FU) { return true; }
    }
    return false;
}

inline int hexDigitValue(char ch) noexcept {
    if (ch >= '0' && ch <= '9') { return ch - '0'; }
    if (ch >= 'a' && ch <= 'f') { return 10 + (ch - 'a'); }
    if (ch >= 'A' && ch <= 'F') { return 10 + (ch - 'A'); }
    return -1;
}

inline std::optional<std::string> percentDecode(std::string_view input, bool plusAsSpace) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        const char ch = input[i];
        if (ch == '+') {
            out.push_back(plusAsSpace ? ' ' : '+');
            ++i;
            continue;
        }
        if (ch == '%') {
            if (i + 2 >= input.size()) { return std::nullopt; }
            const int hi = hexDigitValue(input[i + 1]);
            const int lo = hexDigitValue(input[i + 2]);
            if (hi < 0 || lo < 0) { return std::nullopt; }
            const auto byte = static_cast<unsigned char>((static_cast<unsigned int>(hi) << 4U) |
                                                         static_cast<unsigned int>(lo));
            if (byte < 0x20U || byte == 0x7FU) { return std::nullopt; }
            out.push_back(static_cast<char>(byte));
            i += 3;
            continue;
        }
        const auto u = static_cast<unsigned char>(ch);
        if (u < 0x20U || u == 0x7FU) { return std::nullopt; }
        out.push_back(ch);
        ++i;
    }
    return out;
}

inline bool isSafeEntityId(std::string_view id) noexcept {
    if (id.empty() || id.size() > kMaxDeepLinkIdLength) { return false; }
    if (id == "." || id == "..") { return false; }
    for (const char ch : id) {
        const auto u = static_cast<unsigned char>(ch);
        if (u < 0x20U || u == 0x7FU || ch == '/' || ch == '\\') { return false; }
    }
    return true;
}

inline bool isUnreservedUriChar(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
           ch == '-' || ch == '_' || ch == '.' || ch == '~';
}

inline std::string percentEncode(std::string_view input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) {
        const auto u = static_cast<unsigned char>(ch);
        if (isUnreservedUriChar(u)) {
            out.push_back(ch);
        } else {
            const unsigned int bits = u;
            out.push_back('%');
            out.push_back(kHex[(bits >> 4U) & 0x0FU]);
            out.push_back(kHex[bits & 0x0FU]);
        }
    }
    return out;
}

inline std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5U) { return std::nullopt; }
    int value = 0;
    for (const char ch : sv) {
        if (ch < '0' || ch > '9') { return std::nullopt; }
        value = value * 10 + static_cast<int>(ch - '0');
    }
    if (value < 1 || value > 65535) { return std::nullopt; }
    return value;
}

inline std::string combineHostAndPort(std::string_view base, std::string_view port) {
    if (base.empty() || port.empty()) { return std::string(base); }
    if (base.front() == '[') {
        const std::size_t close = base.find(']');
        if (close == std::string_view::npos || close + 1U < base.size()) {
            return std::string(base);
        }
        return std::string(base) + ":" + std::string(port);
    }
    const std::size_t firstColon = base.find(':');
    if (firstColon == std::string_view::npos) {
        return std::string(base) + ":" + std::string(port);
    }
    const std::size_t lastColon = base.rfind(':');
    if (firstColon != lastColon) {
        // Bare IPv6 literal needs brackets before appending ":port".
        if (base.find("://") != std::string_view::npos) { return std::string(base); }
        return "[" + std::string(base) + "]:" + std::string(port);
    }
    return std::string(base);
}

inline bool parseQueryParams(std::string_view query,
                             std::vector<std::pair<std::string, std::string>>& out) {
    if (query.empty()) { return true; }
    std::size_t pos = 0;
    while (pos <= query.size()) {
        const std::size_t amp = query.find('&', pos);
        const std::string_view pair =
            amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
        if (!pair.empty()) {
            const std::size_t eq = pair.find('=');
            const std::string_view rawKey =
                eq == std::string_view::npos ? pair : pair.substr(0, eq);
            const std::string_view rawVal =
                eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1);
            const auto key = percentDecode(rawKey, /*plusAsSpace=*/true);
            const auto val = percentDecode(rawVal, /*plusAsSpace=*/true);
            if (!key.has_value() || !val.has_value()) { return false; }
            out.emplace_back(toAsciiLower(*key), *val);
        }
        if (amp == std::string_view::npos) { break; }
        pos = amp + 1;
    }
    return true;
}

} // namespace detail

inline std::optional<DishDeepLink> parseDishDeepLink(std::string_view raw) {
    const std::string_view trimmed = detail::trimAscii(raw);
    if (trimmed.empty() || trimmed.size() > kMaxDeepLinkLength) { return std::nullopt; }
    if (detail::hasControlChars(trimmed)) { return std::nullopt; }

    constexpr std::string_view kSchemeSep = "://";
    const std::size_t sep = trimmed.find(kSchemeSep);
    if (sep != 4U) { return std::nullopt; }
    if (detail::toAsciiLower(trimmed.substr(0, 4U)) != "dish") { return std::nullopt; }

    std::string_view rest = trimmed.substr(sep + kSchemeSep.size());
    if (const std::size_t hash = rest.find('#'); hash != std::string_view::npos) {
        rest = rest.substr(0, hash);
    }

    std::string_view query;
    if (const std::size_t qmark = rest.find('?'); qmark != std::string_view::npos) {
        query = rest.substr(qmark + 1);
        rest = rest.substr(0, qmark);
    }

    while (!rest.empty() && rest.back() == '/') { rest.remove_suffix(1); }
    if (rest.empty()) { return std::nullopt; }

    std::vector<std::string_view> segments;
    std::size_t pos = 0;
    while (pos <= rest.size()) {
        const std::size_t slash = rest.find('/', pos);
        const std::string_view seg =
            slash == std::string_view::npos ? rest.substr(pos) : rest.substr(pos, slash - pos);
        if (seg.empty()) { return std::nullopt; }
        segments.push_back(seg);
        if (slash == std::string_view::npos) { break; }
        pos = slash + 1;
    }
    if (segments.empty() || segments.size() > 2U) { return std::nullopt; }

    std::vector<std::pair<std::string, std::string>> params;
    if (!detail::parseQueryParams(query, params)) { return std::nullopt; }

    const auto simpleTarget = [](DeepLinkTarget target) {
        DishDeepLink link;
        link.target = target;
        return link;
    };

    const std::string route = detail::toAsciiLower(segments[0]);
    if (route == "home" && segments.size() == 1U) { return simpleTarget(DeepLinkTarget::Home); }
    if (route == "controllers" && segments.size() == 1U) {
        return simpleTarget(DeepLinkTarget::Controllers);
    }
    if (route == "connections" && segments.size() == 1U) {
        return simpleTarget(DeepLinkTarget::Connections);
    }
    if (route == "settings" && segments.size() == 1U) {
        return simpleTarget(DeepLinkTarget::Settings);
    }
    if (route == "diagnostics" && segments.size() == 1U) {
        return simpleTarget(DeepLinkTarget::Diagnostics);
    }
    if (route == "scan" && segments.size() == 1U) { return simpleTarget(DeepLinkTarget::Scan); }

    if ((route == "binding" || route == "bindings") && segments.size() == 2U) {
        const auto decoded = detail::percentDecode(segments[1], /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeEntityId(*decoded)) { return std::nullopt; }
        DishDeepLink link;
        link.target = DeepLinkTarget::BindingDetail;
        link.id = *decoded;
        return link;
    }

    if ((route == "controller" || route == "controllers") && segments.size() == 2U) {
        const auto decoded = detail::percentDecode(segments[1], /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeEntityId(*decoded)) { return std::nullopt; }
        DishDeepLink link;
        link.target = DeepLinkTarget::ControllerDetail;
        link.id = *decoded;
        return link;
    }

    if ((route == "pc" || route == "connections") && segments.size() == 2U) {
        const auto decoded = detail::percentDecode(segments[1], /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeEntityId(*decoded)) { return std::nullopt; }
        DishDeepLink link;
        link.target = DeepLinkTarget::PcDetail;
        link.id = *decoded;
        return link;
    }

    if (route == "setup" && segments.size() == 1U) {
        DishDeepLink link;
        link.target = DeepLinkTarget::Setup;
        for (const auto& [k, v] : params) {
            if (k == "slot" && detail::isSafeEntityId(v)) { link.id = v; }
        }
        return link;
    }

    if (route == "custom-connection" && segments.size() == 1U) {
        DishDeepLink link;
        link.target = DeepLinkTarget::CustomConnection;
        link.transport = "satellite";
        std::string host;
        std::string port;
        for (const auto& [k, v] : params) {
            if (k == "transport" || k == "protocol") {
                const std::string lower = detail::toAsciiLower(v);
                if (lower == "moonlight" || lower == "satellite") { link.transport = lower; }
            } else if (k == "address" && v.size() <= kMaxDeepLinkFieldLength) {
                link.address = v;
            } else if (k == "host" && v.size() <= kMaxDeepLinkFieldLength) {
                host = v;
            } else if (k == "port") {
                if (const auto parsedPort = detail::parseStrictPort(v)) {
                    port = std::to_string(*parsedPort);
                }
            } else if (k == "udp" || k == "udpport") {
                if (const auto parsedUdp = detail::parseStrictPort(v)) {
                    link.udpPort = *parsedUdp;
                }
            } else if (k == "name" && v.size() <= kMaxDeepLinkFieldLength) {
                link.name = v;
            }
        }
        if (link.transport != "satellite") { link.udpPort = 0; }
        if (link.address.empty() && !host.empty()) { link.address = std::move(host); }
        if (!link.address.empty() && !port.empty()) {
            std::string combined = detail::combineHostAndPort(link.address, port);
            if (combined.size() <= kMaxDeepLinkFieldLength) { link.address = std::move(combined); }
        }
        return link;
    }

    if (route == "pair-relay" && segments.size() == 1U) {
        DishDeepLink link;
        link.target = DeepLinkTarget::PairRelay;
        for (const auto& [k, v] : params) {
            if ((k == "pin" || k == "code") && v.size() <= kMaxDeepLinkFieldLength) {
                link.code = v;
            } else if ((k == "host" || k == "address") && v.size() <= kMaxDeepLinkFieldLength) {
                link.host = v;
            } else if ((k == "name" || k == "pc") && v.size() <= kMaxDeepLinkFieldLength) {
                link.name = v;
            }
        }
        if (link.code.empty() && link.host.empty()) { return std::nullopt; }
        return link;
    }

    return std::nullopt;
}

inline std::string formatDishDeepLink(const DishDeepLink& link) {
    switch (link.target) {
    case DeepLinkTarget::Home:
        return "dish://home";
    case DeepLinkTarget::BindingDetail:
        return "dish://binding/" + detail::percentEncode(link.id);
    case DeepLinkTarget::Controllers:
        return "dish://controllers";
    case DeepLinkTarget::ControllerDetail:
        return "dish://controller/" + detail::percentEncode(link.id);
    case DeepLinkTarget::Connections:
        return "dish://connections";
    case DeepLinkTarget::PcDetail:
        return "dish://pc/" + detail::percentEncode(link.id);
    case DeepLinkTarget::Settings:
        return "dish://settings";
    case DeepLinkTarget::Diagnostics:
        return "dish://diagnostics";
    case DeepLinkTarget::Setup:
        if (!link.id.empty()) { return "dish://setup?slot=" + detail::percentEncode(link.id); }
        return "dish://setup";
    case DeepLinkTarget::Scan:
        return "dish://scan";
    case DeepLinkTarget::CustomConnection: {
        std::string url = "dish://custom-connection";
        char sep = '?';
        const auto addParam = [&](std::string_view key, std::string_view value) {
            if (value.empty()) { return; }
            url.push_back(sep);
            sep = '&';
            url.append(key);
            url.push_back('=');
            url.append(detail::percentEncode(value));
        };
        addParam("transport", link.transport);
        addParam("address", link.address);
        addParam("name", link.name);
        if (link.udpPort >= 1 && link.udpPort <= 65535 &&
            (link.transport.empty() || link.transport == "satellite")) {
            addParam("udp", std::to_string(link.udpPort));
        }
        return url;
    }
    case DeepLinkTarget::PairRelay: {
        std::string url = "dish://pair-relay";
        char sep = '?';
        const auto addParam = [&](std::string_view key, std::string_view value) {
            if (value.empty()) { return; }
            url.push_back(sep);
            sep = '&';
            url.append(key);
            url.push_back('=');
            url.append(detail::percentEncode(value));
        };
        addParam("code", link.code);
        addParam("host", link.host);
        addParam("name", link.name);
        return url;
    }
    }
    return "dish://home";
}

inline std::optional<std::string> findDeepLinkArg(const std::vector<std::string>& args) {
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (parseDishDeepLink(args[i]).has_value()) { return args[i]; }
    }
    return std::nullopt;
}

inline bool hasBackgroundArg(const std::vector<std::string>& args) {
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (detail::toAsciiLower(args[i]) == "--background") { return true; }
    }
    return false;
}

} // namespace dish::net
