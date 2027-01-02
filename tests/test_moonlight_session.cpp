// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MoonlightSession's own media pings: what tells a host where to send, when the
// native receiver could not start and the session does it itself.

#include "Network/MoonlightSession.h"

#include "MoonlightFakeControlHost.h"
#include "MoonlightSessionTestAccess.h"
#include "ProxyInForce.h"
#include "Network/WinsockInit.h"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractSocket>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>

#include <memory>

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

TEST_CASE("moonlight session: destroying or quitting during a stalling RTSP handshake never "
          "blocks the GUI thread",
          "[moonlight][rtsp][async]") {
    dish::test::ensureApp();
    QTcpServer stalling;
    REQUIRE(stalling.listen(QHostAddress::LocalHost, 0));

    dish::models::MoonlightHost host;
    host.ip = QStringLiteral("127.0.0.1");
    host.paired = true;

    dish::net::MoonlightXmlResponse launchOk;
    launchOk.reachable = true;
    launchOk.statusCode = 200;
    launchOk.values.insert(QStringLiteral("gamesession"), QStringLiteral("1"));
    launchOk.values.insert(QStringLiteral("sessionUrl0"),
                           QStringLiteral("rtsp://127.0.0.1:%1").arg(stalling.serverPort()));

    auto session = std::make_unique<MoonlightSession>(host, dish::moonlight::Identity{}, nullptr);
    MoonlightSessionTestAccess::settle(*session, dish::moonlight::SessionPhase::Launching);
    MoonlightSessionTestAccess::feedLaunchReply(*session, launchOk, /*resuming=*/false);
    REQUIRE(session->phase() == dish::moonlight::SessionPhase::RtspHandshake);

    const QDeadlineTimer connectWait(1000);
    while (!stalling.hasPendingConnections() && !connectWait.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    REQUIRE(stalling.hasPendingConnections());
    const std::unique_ptr<QTcpSocket> peer(stalling.nextPendingConnection());

    // Destroying the session while RTSP is stalled on OPTIONS must return immediately (< 250 ms)
    // instead of freezing the GUI thread for up to 5000 ms x 7 requests.
    QElapsedTimer elapsed;
    elapsed.start();
    session.reset();
    CHECK(elapsed.elapsed() < 250);

    // Late bytes from the stalling server after teardown must not crash or fire anything.
    peer->write("RTSP/1.0 200 OK\r\nCSeq: 1\r\n\r\n");
    peer->flush();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

TEST_CASE("moonlight session: async ENet control dial reaches Streaming and cancels cleanly "
          "without blocking or leaking MoonlightRx (WIN-26)",
          "[moonlight][async][win26]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    const std::array<std::uint8_t, 16> key = {0x10, 0x22, 0x34, 0x46, 0x58, 0x6A, 0x7C, 0x8E,
                                              0x91, 0xA3, 0xB5, 0xC7, 0xD9, 0xEB, 0xFD, 0x0F};

    SECTION("connects asynchronously to a live ENet host via start() + LinkHandler") {
        dish::test::MoonlightFakeControlHost mlHost(key);
        REQUIRE(mlHost.listening());

        dish::models::MoonlightHost host;
        host.ip = QStringLiteral("127.0.0.1");
        host.paired = true;

        MoonlightSession session(host, dish::moonlight::Identity{}, nullptr);
        RtspHandshakeResult named = portsNamed(0, 0);
        named.controlPort = mlHost.port();

        QElapsedTimer startElapsed;
        startElapsed.start();
        MoonlightSessionTestAccess::startControlAsync(session, key, named);
        // Non-blocking start() returns immediately while ENet dials on MoonlightRx.
        CHECK(startElapsed.elapsed() < 250);

        const QDeadlineTimer deadline(3000);
        while (session.phase() != dish::moonlight::SessionPhase::Streaming &&
               !deadline.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        CHECK(session.phase() == dish::moonlight::SessionPhase::Streaming);
        CHECK(MoonlightSessionTestAccess::control(session).isConnected());
    }

    SECTION("destroying session mid-ENet-dial against a silent UDP port returns immediately") {
        // Bind a local UDP socket that never answers ENet handshakes so dial sits pending.
        QUdpSocket silentUdp;
        REQUIRE(silentUdp.bind(QHostAddress::LocalHost, 0));

        dish::models::MoonlightHost host;
        host.ip = QStringLiteral("127.0.0.1");
        host.paired = true;

        auto session =
            std::make_unique<MoonlightSession>(host, dish::moonlight::Identity{}, nullptr);
        RtspHandshakeResult named = portsNamed(0, 0);
        named.controlPort = silentUdp.localPort();

        MoonlightSessionTestAccess::startControlAsync(*session, key, named);
        CHECK(session->phase() == dish::moonlight::SessionPhase::RtspHandshake);

        QElapsedTimer destroyElapsed;
        destroyElapsed.start();
        session.reset();
        // Must cancel and join MoonlightRx immediately (not wait out the 5 s ENet timeout).
        CHECK(destroyElapsed.elapsed() < 500);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
}
