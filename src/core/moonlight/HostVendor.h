// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room host vendor identification and /serverinfo XML capability parsing
// for Satellite, Apollo, Vibepollo, Sunshine, Wolf, and Punktfunk (D-98).
// Pure Qt-free C++20.

#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::moonlight {

enum class HostVendor : std::uint8_t {
    Unknown = 0U,
    Satellite = 1U,
    Apollo = 2U,
    Vibepollo = 3U,
    Sunshine = 4U,
    Wolf = 5U,
    Punktfunk = 6U,
};

struct ServerInfoMetadata {
    std::string hostname;
    std::string uniqueId;
    std::string appVersion;
    std::string gfeVersion;
    std::string macAddress;
    std::string serverSoftware;
    std::uint32_t codecModeSupport = 0U;
    int httpsPort = 47984;
    int maxControllers = 4;
    bool hasPermissionTag = false;
    std::uint32_t permissionMask = 0U;
    bool supportsOtpPairing = false;
    bool supportsVirtualDisplay = false;
    bool supportsDoubleRefresh = false;
    bool supportsClipboard = false;
    bool supportsPyroWave = false;
    bool supportsVrr1000Hz = false;
    bool isPunktfunkGameStream = false;
    bool isWolfMarker = false;
    bool isApolloMarker = false;
    bool isVibepolloMarker = false;
};

struct VendorIdentity {
    HostVendor vendor = HostVendor::Unknown;
    std::string_view displayName = "Moonlight host";
    bool hasWebUi = false;
    int webUiPort = 47990;
    bool supportsOtpPairing = false;
    bool supportsVirtualDisplay = false;
    bool supportsDoubleRefresh = false;
    bool supportsClipboard = false;
    bool viewOnlyPermission = false;
    int maxControllers = 4;
};

namespace detail {

inline char lowerAsciiChar(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool containsAsciiIcase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) { return true; }
    if (haystack.size() < needle.size()) { return false; }
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0U; i <= limit; ++i) {
        bool match = true;
        for (std::size_t j = 0U; j < needle.size(); ++j) {
            if (lowerAsciiChar(haystack[i + j]) != lowerAsciiChar(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) { return true; }
    }
    return false;
}

inline std::string toLowerAscii(std::string_view in) {
    std::string out(in.size(), '\0');
    std::transform(in.begin(), in.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

inline std::string extractXmlTag(std::string_view xml, std::string_view tag) {
    const std::string open = "<" + std::string(tag) + ">";
    const std::string close = "</" + std::string(tag) + ">";
    const std::size_t start = xml.find(open);
    if (start == std::string_view::npos) { return {}; }
    const std::size_t bodyStart = start + open.size();
    const std::size_t end = xml.find(close, bodyStart);
    if (end == std::string_view::npos) { return {}; }
    return std::string(xml.substr(bodyStart, end - bodyStart));
}

inline std::uint32_t parseU32(std::string_view text, std::uint32_t fallback = 0U) noexcept {
    if (text.empty()) { return fallback; }
    std::uint32_t val = fallback;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    return (ec == std::errc{} && end == text.data() + text.size()) ? val : fallback;
}

} // namespace detail

inline ServerInfoMetadata parseServerInfoXml(std::string_view xml) {
    ServerInfoMetadata m{};
    m.hostname = detail::extractXmlTag(xml, "hostname");
    m.uniqueId = detail::extractXmlTag(xml, "uniqueid");
    m.appVersion = detail::extractXmlTag(xml, "appversion");
    m.gfeVersion = detail::extractXmlTag(xml, "GfeVersion");
    m.macAddress = detail::extractXmlTag(xml, "mac");
    m.serverSoftware = detail::extractXmlTag(xml, "ServerSoftware");
    m.codecModeSupport = detail::parseU32(detail::extractXmlTag(xml, "ServerCodecModeSupport"), 0U);
    m.httpsPort =
        static_cast<int>(detail::parseU32(detail::extractXmlTag(xml, "HttpsPort"), 47984U));

    const std::string permStr = detail::extractXmlTag(xml, "Permission");
    if (!permStr.empty()) {
        m.hasPermissionTag = true;
        m.permissionMask = detail::parseU32(permStr, 0U);
    }

    const std::string lower = detail::toLowerAscii(xml);
    m.isVibepolloMarker =
        lower.find("vibepollo") != std::string::npos || lower.find("pyrowave") != std::string::npos;
    m.isApolloMarker = lower.find("apollo") != std::string::npos ||
                       lower.find("sudovda") != std::string::npos ||
                       lower.find("otppair") != std::string::npos || m.hasPermissionTag;
    m.isPunktfunkGameStream = lower.find("punktfunk") != std::string::npos;
    m.isWolfMarker = lower.find("wolf") != std::string::npos;

    m.supportsOtpPairing =
        m.isApolloMarker || m.isVibepolloMarker || lower.find("otppair") != std::string::npos;
    m.supportsVirtualDisplay = m.isApolloMarker || m.isVibepolloMarker ||
                               lower.find("virtualdisplay") != std::string::npos ||
                               lower.find("sudovda") != std::string::npos;
    m.supportsDoubleRefresh = m.isApolloMarker || m.isVibepolloMarker ||
                              lower.find("double_refresh") != std::string::npos;
    m.supportsClipboard =
        m.isApolloMarker || m.isVibepolloMarker || lower.find("clipboard") != std::string::npos;
    m.supportsPyroWave =
        (m.codecModeSupport & 0x78000000U) != 0U || lower.find("pyrowave") != std::string::npos;
    m.supportsVrr1000Hz = m.isVibepolloMarker || lower.find("vrr") != std::string::npos;

    const std::string maxPads = detail::extractXmlTag(xml, "MaxControllers");
    if (!maxPads.empty()) {
        m.maxControllers = std::clamp(static_cast<int>(detail::parseU32(maxPads, 4U)), 1, 16);
    } else if (m.isApolloMarker || m.isVibepolloMarker || m.appVersion.rfind("7.1.431", 0) == 0U) {
        m.maxControllers = 16;
    }
    return m;
}

inline VendorIdentity detectHostVendor(const ServerInfoMetadata& info,
                                       bool fromPunktfunkMdns = false,
                                       bool isSatellite = false) noexcept {
    VendorIdentity out{};
    out.maxControllers = std::clamp(info.maxControllers, 1, 16);
    out.supportsOtpPairing = info.supportsOtpPairing;
    out.supportsVirtualDisplay = info.supportsVirtualDisplay;
    out.supportsDoubleRefresh = info.supportsDoubleRefresh;
    out.supportsClipboard = info.supportsClipboard;
    // Apollo view-only permission check: PERM_VIEW = 0x01 / PERM_LIST = 0x02,
    // controller/KBM bits live above 0x0F.
    out.viewOnlyPermission = info.hasPermissionTag && info.permissionMask != 0U &&
                             ((info.permissionMask & 0xFFF0U) == 0U);

    if (isSatellite) {
        out.vendor = HostVendor::Satellite;
        out.displayName = "Satellite";
        out.hasWebUi = false;
        out.maxControllers = 4;
        return out;
    }
    if (fromPunktfunkMdns || info.isPunktfunkGameStream) {
        out.vendor = HostVendor::Punktfunk;
        out.displayName = "Punktfunk";
        out.hasWebUi = false;
        return out;
    }
    if (info.isVibepolloMarker) {
        out.vendor = HostVendor::Vibepollo;
        out.displayName = "Vibepollo";
        out.hasWebUi = true;
        out.webUiPort = 47990;
        return out;
    }
    if (info.isApolloMarker) {
        out.vendor = HostVendor::Apollo;
        out.displayName = "Apollo";
        out.hasWebUi = true;
        out.webUiPort = 47990;
        return out;
    }
    if (info.isWolfMarker) {
        out.vendor = HostVendor::Wolf;
        out.displayName = "Wolf";
        out.hasWebUi = false;
        return out;
    }
    if (info.appVersion.rfind("7.1.431", 0) == 0U ||
        detail::containsAsciiIcase(info.serverSoftware, "sunshine")) {
        out.vendor = HostVendor::Sunshine;
        out.displayName = "Sunshine";
        out.hasWebUi = true;
        out.webUiPort = 47990;
        return out;
    }
    out.vendor = HostVendor::Unknown;
    out.displayName = "Moonlight host";
    out.hasWebUi = false;
    return out;
}

inline std::string_view vendorDisplayName(HostVendor vendor) noexcept {
    switch (vendor) {
    case HostVendor::Satellite:
        return "Satellite";
    case HostVendor::Apollo:
        return "Apollo";
    case HostVendor::Vibepollo:
        return "Vibepollo";
    case HostVendor::Sunshine:
        return "Sunshine";
    case HostVendor::Wolf:
        return "Wolf";
    case HostVendor::Punktfunk:
        return "Punktfunk";
    case HostVendor::Unknown:
        break;
    }
    return "Moonlight host";
}

inline std::string_view vendorWireToken(HostVendor vendor) noexcept {
    switch (vendor) {
    case HostVendor::Satellite:
        return "satellite";
    case HostVendor::Apollo:
        return "apollo";
    case HostVendor::Vibepollo:
        return "vibepollo";
    case HostVendor::Sunshine:
        return "sunshine";
    case HostVendor::Wolf:
        return "wolf";
    case HostVendor::Punktfunk:
        return "punktfunk";
    case HostVendor::Unknown:
        break;
    }
    return "moonlight";
}

inline HostVendor parseVendorWireToken(std::string_view token) noexcept {
    if (token == "satellite") { return HostVendor::Satellite; }
    if (token == "apollo") { return HostVendor::Apollo; }
    if (token == "vibepollo") { return HostVendor::Vibepollo; }
    if (token == "sunshine") { return HostVendor::Sunshine; }
    if (token == "wolf") { return HostVendor::Wolf; }
    if (token == "punktfunk") { return HostVendor::Punktfunk; }
    return HostVendor::Unknown;
}

} // namespace dish::moonlight
