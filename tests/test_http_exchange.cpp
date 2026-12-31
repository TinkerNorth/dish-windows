// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What exchangeHttp promises about when its outcome arrives and what the code receiving it may do,
// against a real TLS listener on loopback. Every client leans on all three: an outcome delivered
// from inside the call re-enters a caller that has not finished starting it, one delivered after
// its owner has gone runs against an object that no longer exists, and an exchange that touches
// itself after delivering cannot let the receiver tear its owner down.
//
// The last case is a use-after-free when the exchange does touch itself afterwards, which the
// debug heap turns into a crash here and AddressSanitizer reports wherever it runs.

#include "core/reducer/RestOutcome.h"
#include "source/http/HttpExchange.h"

#include "FakeHttpsListener.h"
#include "ProxyInForce.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QObject>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

using dish::http::exchangeHttp;
using dish::http::HttpDone;
using dish::http::HttpRequest;
using dish::http::HttpResult;
using dish::reducer::TransportFailure;
using dish::test::FakeHttpsListener;
using dish::test::spinUntil;

namespace {

// A GET from loopback `port`, over TLS or plain TCP, with no deadline of its own.
HttpRequest getFrom(int port, bool tls) {
    HttpRequest request;
    request.url = QUrl(QStringLiteral("%1://127.0.0.1:%2/v1/capabilities")
                           .arg(tls ? QStringLiteral("https") : QStringLiteral("http"))
                           .arg(port));
    request.method = QByteArrayLiteral("GET");
    if (tls) {
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
        request.tls = ssl;
    }
    return request;
}

// Every outcome delivered, and the status of the last.
struct Delivered {
    int count = 0;
    int status = -1;
};

HttpDone countingInto(Delivered& delivered) {
    return [&delivered](const HttpResult& result) {
        ++delivered.count;
        delivered.status = result.response.status;
    };
}

// Long enough for a dial the peer refuses to end on its own, retries and all, with no deadline.
constexpr int kDialEndsMs = 30000;

// Lets whatever is still queued land, for the assertions that nothing more happened.
void settle(int ms = 300) {
    spinUntil([] { return false; }, ms);
}

} // namespace

TEST_CASE("exchange: the outcome never arrives inside the call that asked for it",
          "[http][exchange]") {
    REQUIRE(dish::test::useTestTlsBackend());
    // Port 0 is refused on the spot, so this failure is known before exchangeHttp returns: the
    // one outcome that could be handed over from inside it.
    QObject owner;
    Delivered delivered;

    exchangeHttp(&owner, getFrom(0, /*tls=*/false), {}, countingInto(delivered));
    CHECK(delivered.count == 0);

    REQUIRE(spinUntil([&delivered] { return delivered.count > 0; }));
    settle();
    CHECK(delivered.count == 1);
    CHECK(delivered.status == 0);
}

TEST_CASE("exchange: an owner destroyed first takes the outcome with it", "[http][exchange]") {
    REQUIRE(dish::test::useTestTlsBackend());
    FakeHttpsListener listener;
    REQUIRE(listener.listening());
    listener.hold();
    auto owner = std::make_unique<QObject>();
    Delivered delivered;

    exchangeHttp(owner.get(), getFrom(listener.port(), /*tls=*/true), {}, countingInto(delivered));
    REQUIRE(spinUntil([&listener] { return !listener.requests().empty(); }));
    owner.reset();
    listener.release();
    settle(500);

    CHECK(delivered.count == 0);
}

TEST_CASE("exchange: the outcome may destroy the owner it is delivered to", "[http][exchange]") {
    REQUIRE(dish::test::useTestTlsBackend());
    // A client whose last wait this answer ends tears itself down right here, with the exchange
    // still on the stack.
    FakeHttpsListener listener;
    REQUIRE(listener.listening());
    auto owner = std::make_unique<QObject>();
    Delivered delivered;

    exchangeHttp(owner.get(), getFrom(listener.port(), /*tls=*/true), {},
                 [&delivered, &owner](const HttpResult& result) {
                     ++delivered.count;
                     delivered.status = result.response.status;
                     owner.reset();
                 });
    REQUIRE(spinUntil([&delivered] { return delivered.count > 0; }));
    settle();

    CHECK(delivered.count == 1);
    CHECK(delivered.status == 200);
    CHECK(owner == nullptr);
}

TEST_CASE("exchange: a port nothing listens on is refused, however long the dial takes to say so",
          "[http][exchange]") {
    REQUIRE(dish::test::useTestTlsBackend());
    QObject owner;
    std::optional<HttpResult> outcome;

    exchangeHttp(&owner, getFrom(dish::test::closedLoopbackPort(), true), {},
                 [&outcome](const HttpResult& result) { outcome = result; });

    REQUIRE(spinUntil([&outcome] { return outcome.has_value(); }, kDialEndsMs));
    CHECK(outcome->response.status == 0);
    CHECK(outcome->failure == TransportFailure::Refused);
}

TEST_CASE("exchange: an answer over the size its caller takes is refused", "[http][exchange]") {
    REQUIRE(dish::test::useTestTlsBackend());
    struct Row {
        std::size_t limit;
        qsizetype sent;
        TransportFailure expected;
    };
    constexpr qsizetype kFarOver = qsizetype{80} * 1024; // past the room a head is given, too
    for (const Row& row :
         {Row{16, 16, TransportFailure::None}, Row{16, 17, TransportFailure::Other},
          Row{16, kFarOver, TransportFailure::Other},
          Row{0, kFarOver, TransportFailure::None}}) { // no limit
        CAPTURE(row.limit, row.sent);
        FakeHttpsListener listener;
        REQUIRE(listener.listening());
        listener.respond = [&row](const dish::test::SeenRequest&) {
            return dish::test::HttpsAnswer{200, QByteArray(row.sent, 'x')};
        };
        HttpRequest request = getFrom(listener.port(), true);
        request.maxResponseBytes = row.limit;
        QObject owner;
        std::optional<HttpResult> outcome;
        exchangeHttp(&owner, std::move(request), {},
                     [&outcome](const HttpResult& result) { outcome = result; });
        REQUIRE(spinUntil([&outcome] { return outcome.has_value(); }));
        CHECK(outcome->failure == row.expected);
    }
}

TEST_CASE("exchange: an answer whose head never ends is given up on", "[http][exchange]") {
    REQUIRE(dish::test::useTestTlsBackend());
    FakeHttpsListener listener;
    REQUIRE(listener.listening());
    listener.respondRaw = [](const dish::test::SeenRequest&) {
        return "HTTP/1.1 200 OK\r\nX-Filler: " + QByteArray(qsizetype{80} * 1024, 'x');
    };
    HttpRequest request = getFrom(listener.port(), true);
    request.maxResponseBytes = 16;
    QObject owner;
    std::optional<HttpResult> outcome;
    exchangeHttp(&owner, std::move(request), {},
                 [&outcome](const HttpResult& result) { outcome = result; });
    REQUIRE(spinUntil([&outcome] { return outcome.has_value(); }));
    CHECK(outcome->failure == TransportFailure::Other);
    CHECK(outcome->error == QStringLiteral("the answer exceeded the size limit"));
}

TEST_CASE("exchange: one deadline covers the dial, the handshake and every read",
          "[http][exchange][budget]") {
    REQUIRE(dish::test::useTestTlsBackend());
    QTcpServer silent;
    REQUIRE(silent.listen(QHostAddress::LocalHost, 0));
    QTcpServer dribbling;
    REQUIRE(dribbling.listen(QHostAddress::LocalHost, 0));
    QTimer everyMs;
    QObject::connect(&dribbling, &QTcpServer::newConnection, &dribbling, [&dribbling, &everyMs] {
        QTcpSocket* const client = dribbling.nextPendingConnection();
        client->write("HTTP/1.1 200 OK\r\nX-Padding: ");
        QObject::connect(&everyMs, &QTimer::timeout, client, [client] { client->write("x"); });
        everyMs.start(1);
    });

    HttpRequest unansweredDial = getFrom(50000, false);
    unansweredDial.url.setHost(QStringLiteral("192.0.2.1"));
    const std::vector<std::pair<const char*, HttpRequest>> requests{
        {"the dial", unansweredDial},
        {"the TLS handshake", getFrom(silent.serverPort(), true)},
        {"the answer", getFrom(silent.serverPort(), false)},
        {"an answer a byte at a time", getFrom(dribbling.serverPort(), false)},
    };
    for (const auto& [stuckIn, request] : requests) {
        CAPTURE(stuckIn);
        HttpRequest limited = request;
        limited.timeoutMs = 100;
        QObject owner;
        std::optional<HttpResult> outcome;
        exchangeHttp(&owner, std::move(limited), {},
                     [&outcome](const HttpResult& result) { outcome = result; });
        REQUIRE(spinUntil([&outcome] { return outcome.has_value(); }, 5000));
        CHECK(outcome->failure == TransportFailure::TimedOut);
    }
}

TEST_CASE("exchange: a host in the house is dialled without a proxy", "[http][exchange][proxy]") {
    REQUIRE(dish::test::useTestTlsBackend());
    const bool tls = GENERATE(false, true);
    dish::test::ProxyInForce proxy;
    QObject owner;
    Delivered delivered;
    HttpRequest request = getFrom(50000, tls);
    request.url.setHost(QStringLiteral("192.0.2.1"));
    exchangeHttp(&owner, std::move(request), {}, countingInto(delivered));

    const auto* const socket = owner.findChild<QSslSocket*>();
    REQUIRE(socket != nullptr);
    CHECK(socket->proxy().type() == QNetworkProxy::NoProxy);
    CHECK_FALSE(proxy.wasAsked());
}
