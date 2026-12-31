// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/WakeOnLanSender.h"

#include "source/net/LanSocket.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QString>
#include <QUdpSocket>

#include <array>
#include <memory>
#include <string>

namespace dish::source::net {

namespace {

QList<QNetworkAddressEntry> addressesOfThisPc() {
    QList<QNetworkAddressEntry> own;
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        const bool isInUse =
            flags.testFlag(QNetworkInterface::IsUp) && flags.testFlag(QNetworkInterface::IsRunning);
        const bool reachesOthers = flags.testFlag(QNetworkInterface::CanBroadcast) &&
                                   !flags.testFlag(QNetworkInterface::IsLoopBack);
        if (isInUse && reachesOthers) { own.append(iface.addressEntries()); }
    }
    return own;
}

} // namespace

bool WakeOnLanSender::sendMagicPacket(std::string_view macText, std::string_view lastKnownIpv4) {
    const auto mac = dish::net::parseMacAddress(macText);
    if (!mac.has_value()) { return false; }
    return sendToEach(targetsFor(addressesOfThisPc(), lastKnownIpv4),
                      dish::net::buildWolMagicPacket(*mac));
}

QList<QHostAddress> WakeOnLanSender::targetsFor(const QList<QNetworkAddressEntry>& ownAddresses,
                                                std::string_view lastKnownIpv4) {
    QList<QHostAddress> targets;
    const auto appendUniqueIpv4 = [&targets](const QHostAddress& addr) {
        if (addr.isNull() || addr.protocol() != QAbstractSocket::IPv4Protocol) { return; }
        if (!targets.contains(addr)) { targets.append(addr); }
    };
    appendUniqueIpv4(QHostAddress::Broadcast);
    for (const QNetworkAddressEntry& own : ownAddresses) { appendUniqueIpv4(own.broadcast()); }
    const std::string directed = dish::net::directedBroadcastForIpv4(lastKnownIpv4);
    appendUniqueIpv4(QHostAddress(QString::fromStdString(directed)));
    return targets;
}

bool WakeOnLanSender::sendToEach(const QList<QHostAddress>& targets,
                                 const dish::net::WolMagicPacket& packet) {
    // Explicitly bind an IPv4 socket (never dual-stack AnyIPProtocol) so Qt6's
    // QNativeSocketEngine enables SO_BROADCAST reliably on Windows.
    const std::unique_ptr<QUdpSocket> socket(lanSocket<QUdpSocket>());
    if (!socket->bind(QHostAddress::AnyIPv4, 0)) { return false; }

    const std::array<quint16, 2> ports{dish::net::kWolPrimaryPort, dish::net::kWolFallbackPort};
    const char* data = reinterpret_cast<const char*>(packet.data());
    const auto size = static_cast<qint64>(packet.size());
    bool anySent = false;
    for (const QHostAddress& target : targets) {
        for (const quint16 port : ports) {
            if (socket->writeDatagram(data, size, target, port) == size) { anySent = true; }
        }
    }
    return anySent;
}

} // namespace dish::source::net
