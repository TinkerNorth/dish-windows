// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MoonlightSession's own media pings: what tells a host where to send, when the
// native receiver could not start and the session does it itself.

#include "Network/MoonlightSession.h"

#include "MoonlightSessionTestAccess.h"
#include "ProxyInForce.h"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractSocket>
#include <QString>
#include <QUdpSocket>

using dish::net::MoonlightSession;
using dish::net::MoonlightSessionTestAccess;
using dish::net::RtspHandshakeResult;

namespace {

dish::models::MoonlightHost hostThatNeverAnswers() {
    dish::models::MoonlightHost host;
    host.ip = QStringLiteral("192.0.2.11");
    return host;
}

RtspHandshakeResult portsNamed(std::uint16_t video, std::uint16_t audio) {
    RtspHandshakeResult named;
    named.videoPort = video;
    named.audioPort = audio;
    named.videoPingPayload = "ABCDEFGHIJKLMNOP";
    named.audioPingPayload = "ABCDEFGHIJKLMNOP";
    return named;
}

} // namespace

TEST_CASE("moonlight session: the media pings leave with a proxy in force", "[moonlight][proxy]") {
    const dish::test::ProxyInForce proxy;
    MoonlightSession session(hostThatNeverAnswers(), {}, nullptr);
    MoonlightSessionTestAccess::ping(session, portsNamed(47998, 48000));

    const auto sockets = session.findChildren<QUdpSocket*>();
    REQUIRE(sockets.size() == 2);
    for (const auto* socket : sockets) {
        CHECK(socket->proxy().type() == QNetworkProxy::NoProxy);
        CHECK(socket->error() == QAbstractSocket::UnknownSocketError); // none
    }
}

TEST_CASE("moonlight session: a stream the host named no port for is not pinged",
          "[moonlight][ping]") {
    dish::test::ensureApp();
    MoonlightSession session(hostThatNeverAnswers(), {}, nullptr);
    MoonlightSessionTestAccess::ping(session, portsNamed(0, 0));
    CHECK(session.findChildren<QUdpSocket*>().isEmpty());
    MoonlightSessionTestAccess::ping(session, portsNamed(47998, 0));
    CHECK(session.findChildren<QUdpSocket*>().size() == 1);
}
