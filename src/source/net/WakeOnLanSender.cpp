// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/WakeOnLanSender.h"

#include <QHostAddress>
#include <QList>
#include <QNetworkInterface>
#include <QString>
#include <QUdpSocket>

#include <array>
#include <string>

namespace dish::source::net {

bool WakeOnLanSender::sendMagicPacket(std::string_view macText, std::string_view lastKnownIpv4) {
    const auto mac = dish::net::parseMacAddress(macText);
    if (!mac.has_value()) { return false; }
    const auto pkt = dish::net::buildWolMagicPacket(*mac);

    // Explicitly bind an IPv4 socket (never dual-stack AnyIPProtocol) so Qt6's
    // QNativeSocketEngine enables SO_BROADCAST reliably on Windows.
    QUdpSocket sock;
    if (!sock.bind(QHostAddress::AnyIPv4, 0)) { return false; }

    QList<QHostAddress> targets;
    const auto appendUniqueIpv4 = [&targets](const QHostAddress& addr) {
        if (addr.isNull() || addr.protocol() != QAbstractSocket::IPv4Protocol) { return; }
        if (!targets.contains(addr)) { targets.append(addr); }
    };

    appendUniqueIpv4(QHostAddress::Broadcast);
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            !flags.testFlag(QNetworkInterface::IsRunning) ||
            !flags.testFlag(QNetworkInterface::CanBroadcast) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                appendUniqueIpv4(entry.broadcast());
            }
        }
    }
    const std::string directed = dish::net::directedBroadcastForIpv4(lastKnownIpv4);
    appendUniqueIpv4(QHostAddress(QString::fromStdString(directed)));

    const std::array<quint16, 2> ports{dish::net::kWolPrimaryPort, dish::net::kWolFallbackPort};
    const char* data = reinterpret_cast<const char*>(pkt.data());
    const auto size = static_cast<qint64>(pkt.size());
    bool anySent = false;
    for (const QHostAddress& target : targets) {
        for (const quint16 port : ports) {
            if (sock.writeDatagram(data, size, target, port) == size) { anySent = true; }
        }
    }
    return anySent;
}

} // namespace dish::source::net
