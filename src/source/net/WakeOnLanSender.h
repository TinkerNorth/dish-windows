// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Qt6 IPv4 Wake-on-LAN UDP Magic Packet broadcast sender (D-101).
// Transmits the 102-byte magic packet to 255.255.255.255, every active IPv4
// interface's subnet broadcast address, and the target PC's directed broadcast
// on UDP ports 9 and 7.

#pragma once

#include "core/net/WakeOnLan.h"

#include <QList>

#include <string_view>

class QHostAddress;
class QNetworkAddressEntry;

namespace dish::source::net {

class WakeOnLanSender {
  public:
    // Sends the 102-byte WoL magic packet for `macText` (e.g. "AA:BB:CC:DD:EE:FF")
    // targeting both 255.255.255.255 and the directed broadcast of `lastKnownIpv4`.
    // Returns true if at least one datagram was handed to the OS network stack.
    static bool sendMagicPacket(std::string_view macText, std::string_view lastKnownIpv4 = {});

    // Its two steps: everybody a sleeping PC may hear, given this PC's own addresses, and the
    // packet to each of them on both ports.
    static QList<QHostAddress> targetsFor(const QList<QNetworkAddressEntry>& ownAddresses,
                                          std::string_view lastKnownIpv4);
    static bool sendToEach(const QList<QHostAddress>& targets,
                           const dish::net::WolMagicPacket& packet);
};

} // namespace dish::source::net
