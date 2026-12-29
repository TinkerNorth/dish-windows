// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure domain types and security allowlist constants for dish:// deep links
// (N-12). Security invariant: deep links may ONLY navigate or pre-fill a
// confirmation/connection dialog; they never auto-connect, auto-pair,
// auto-bind, auto-unbind, or auto-forget. URI parsing/formatting lives in
// source/net/DeepLinkCodec.{h,cpp} (backed by QUrl::StrictMode + QUrlQuery).

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::net {

inline constexpr std::size_t kMaxDeepLinkLength = 512;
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

inline bool isSafeDeepLinkEntityId(std::string_view id) noexcept {
    if (id.empty() || id.size() > kMaxDeepLinkIdLength) { return false; }
    if (id == "." || id == "..") { return false; }
    for (const char ch : id) {
        const auto u = static_cast<unsigned char>(ch);
        if (u < 0x20U || u == 0x7FU || ch == '/' || ch == '\\') { return false; }
    }
    return true;
}

} // namespace dish::net
