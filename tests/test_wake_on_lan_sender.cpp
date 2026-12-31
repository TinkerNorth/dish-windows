// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Whom a wake-up is sent to and that it leaves. The packet itself is
// core/net/WakeOnLan's. Nothing here broadcasts: the network guard ends a run
// that does.

#include "source/net/WakeOnLanSender.h"

#include "ProxyInForce.h"

#include <catch2/catch_test_macros.hpp>

#include <QHostAddress>
#include <QList>
#include <QNetworkInterface>
#include <QString>
#include <QStringList>

using dish::source::net::WakeOnLanSender;

namespace {

QNetworkAddressEntry ownAddress(const QString& ip, const QString& broadcast) {
    QNetworkAddressEntry entry;
    entry.setIp(QHostAddress(ip));
    entry.setBroadcast(QHostAddress(broadcast));
    return entry;
}

QList<QHostAddress> addresses(const QStringList& texts) {
    QList<QHostAddress> out;
    for (const QString& text : texts) { out.append(QHostAddress(text)); }
    return out;
}

} // namespace

TEST_CASE("wake sender: every network this PC is on hears it, and the one the PC was last seen on",
          "[wol]") {
    const auto wired = ownAddress(QStringLiteral("192.0.2.10"), QStringLiteral("192.0.2.255"));
    const auto wireless =
        ownAddress(QStringLiteral("198.51.100.10"), QStringLiteral("198.51.100.255"));
    CHECK(WakeOnLanSender::targetsFor({wired, wireless}, "203.0.113.7") ==
          addresses({QStringLiteral("255.255.255.255"), QStringLiteral("192.0.2.255"),
                     QStringLiteral("198.51.100.255"), QStringLiteral("203.0.113.255")}));
}

TEST_CASE("wake sender: nobody is named twice, and what has no broadcast is left out", "[wol]") {
    const auto wired = ownAddress(QStringLiteral("192.0.2.10"), QStringLiteral("192.0.2.255"));
    const auto overIpv6 = ownAddress(QStringLiteral("2001:db8::10"), QString());
    CHECK(WakeOnLanSender::targetsFor({wired, wired, overIpv6}, "192.0.2.7") ==
          addresses({QStringLiteral("255.255.255.255"), QStringLiteral("192.0.2.255")}));
    CHECK(WakeOnLanSender::targetsFor({}, "") == addresses({QStringLiteral("255.255.255.255")}));
}

TEST_CASE("wake sender: the packet leaves with a proxy in force", "[wol][proxy]") {
    const dish::test::ProxyInForce proxy;
    const dish::net::WolMagicPacket packet{};
    CHECK(WakeOnLanSender::sendToEach(addresses({QStringLiteral("192.0.2.255")}), packet));
}

TEST_CASE("wake sender: nobody to send to, or no address to wake, is nothing sent", "[wol]") {
    dish::test::ensureApp();
    CHECK_FALSE(WakeOnLanSender::sendToEach({}, dish::net::WolMagicPacket{}));
    CHECK_FALSE(WakeOnLanSender::sendMagicPacket("not a MAC address", "192.0.2.7"));
}
