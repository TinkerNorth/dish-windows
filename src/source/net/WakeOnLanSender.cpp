// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/WakeOnLanSender.h"

#include <array>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace dish::source::net {

bool WakeOnLanSender::sendMagicPacket(std::string_view macText,
                                      std::string_view lastKnownIpv4) noexcept {
    const auto mac = dish::net::parseMacAddress(macText);
    if (!mac.has_value()) { return false; }
    const auto pkt = dish::net::buildWolMagicPacket(*mac);

#ifdef _WIN32
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { return false; }

    BOOL broadcast = TRUE;
    if (::setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast),
                     static_cast<int>(sizeof(broadcast))) != 0) {
        ::closesocket(s);
        return false;
    }

    const std::string directed = dish::net::directedBroadcastForIpv4(lastKnownIpv4);
    const std::array<std::string, 2> targets{std::string("255.255.255.255"), directed};
    const std::array<std::uint16_t, 2> ports{dish::net::kWolPrimaryPort,
                                             dish::net::kWolFallbackPort};

    bool anySent = false;
    for (std::size_t ti = 0U; ti < targets.size(); ++ti) {
        if (ti == 1U && targets[1U] == targets[0U]) { continue; }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        if (::inet_pton(AF_INET, targets[ti].c_str(), &addr.sin_addr) != 1) { continue; }
        for (const std::uint16_t port : ports) {
            addr.sin_port = htons(port);
            const int sent = ::sendto(
                s, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()), 0,
                reinterpret_cast<const sockaddr*>(&addr), static_cast<int>(sizeof(addr)));
            if (sent == static_cast<int>(pkt.size())) { anySent = true; }
        }
    }

    ::closesocket(s);
    return anySent;
#else
    static_cast<void>(pkt);
    static_cast<void>(lastKnownIpv4);
    return false;
#endif
}

} // namespace dish::source::net
