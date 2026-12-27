// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Windows Winsock2 Wake-on-LAN UDP Magic Packet broadcast sender (D-101).
// Transmits the 102-byte magic packet to both 255.255.255.255 and the target
// PC's /24 directed subnet broadcast on UDP ports 9 and 7.

#pragma once

#include "core/net/WakeOnLan.h"

#include <string_view>

namespace dish::source::net {

class WakeOnLanSender {
  public:
    // Sends the 102-byte WoL magic packet for `macText` (e.g. "AA:BB:CC:DD:EE:FF")
    // targeting both 255.255.255.255 and the directed broadcast of `lastKnownIpv4`.
    // Returns true if at least one datagram was handed to the OS network stack.
    static bool sendMagicPacket(std::string_view macText,
                                std::string_view lastKnownIpv4 = {}) noexcept;
};

} // namespace dish::source::net
