// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The RTSP handshake against a host on loopback: what is asked and in which
// order, what is taken from the answers, where a handshake that fails stops, and
// that one budget covers a whole request. The messages themselves are
// core/moonlight/MoonlightRtsp's (test_moonlight_rtsp.cpp).

#include "Network/MoonlightRtspClient.h"

#include "ProxyInForce.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/ports/IClock.h"
#include "fakes/FakeClock.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using dish::net::MoonlightRtspClient;
using dish::test::FakeClock;

namespace {

namespace ml = dish::moonlight;

// A GameStream host's RTSP port, on a thread of its own because the client blocks. It takes one
// message per connection, answers it and hangs up, as Sunshine and Wolf do.
class RtspHost {
  public:
    // Says to `client` what the host says to `request`.
    using Answer = std::function<void(const std::string& request, QTcpSocket& client)>;

    explicit RtspHost(Answer answer) {
        std::promise<std::uint16_t> port;
        std::future<std::uint16_t> listening = port.get_future();
        thread_ = std::jthread([this, answer = std::move(answer),
                                port = std::move(port)](const std::stop_token& stop) mutable {
            QTcpServer server;
            server.listen(QHostAddress::LocalHost, 0);
            port.set_value(server.serverPort());
            while (!stop.stop_requested()) {
                server.waitForNewConnection(20); // which may bring more than one
                while (server.hasPendingConnections()) { serve(server, answer); }
            }
        });
        port_ = listening.get();
    }

    std::uint16_t port() const { return port_; }

    // The first line of every message so far, without the protocol's name.
    std::vector<std::string> asked() const {
        std::vector<std::string> lines;
        for (const std::string& request : requests()) {
            lines.push_back(request.substr(0, request.find(" RTSP/1.0")));
        }
        return lines;
    }
    std::vector<std::string> requests() const {
        const std::lock_guard<std::mutex> lock(mtx_);
        return requests_;
    }

  private:
    static constexpr int kPatienceMs = 5000;

    static bool isWhole(const std::string& request) {
        const auto end = request.find("\r\n\r\n");
        return end != std::string::npos &&
               request.size() - end - 4 >= ml::rtspContentLength(request).value_or(0);
    }

    void serve(QTcpServer& server, const Answer& answer) {
        const std::unique_ptr<QTcpSocket> client(server.nextPendingConnection());
        std::string request;
        while (!isWhole(request) && client->waitForReadyRead(kPatienceMs)) {
            request += client->readAll().toStdString();
        }
        {
            const std::lock_guard<std::mutex> lock(mtx_);
            requests_.push_back(request);
        }
        answer(request, *client);
        client->disconnectFromHost();
        if (client->state() != QAbstractSocket::UnconnectedState) {
            client->waitForDisconnected(kPatienceMs);
        }
    }

    mutable std::mutex mtx_;
    std::vector<std::string> requests_;
    std::uint16_t port_ = 0;
    std::jthread thread_;
};

bool startsWith(const std::string& request, const char* what) { return request.starts_with(what); }

constexpr const char* kAudioSecret = "X-SS-Ping-Payload: 988E4FC7E070A22F\r\n";
constexpr const char* kVideoSecret = "X-SS-Ping-Payload: 11112222333344AA\r\n";

// What a host that likes everything says: the ports of the three streams, the connect token, the
// streams' ping secrets, and what it can encrypt.
std::string goodAnswerTo(const std::string& request, const std::string& audioSecret = kAudioSecret,
                         const std::string& videoSecret = {}) {
    const std::string ok = "RTSP/1.0 200 OK\r\nCSeq: 1\r\n";
    if (startsWith(request, "DESCRIBE")) {
        return ok + "\r\na=x-ss-general.encryptionSupported:5\r\n"
                    "a=x-ss-general.encryptionRequested:4\r\n";
    }
    if (startsWith(request, "SETUP streamid=audio")) {
        return ok + "Transport: server_port=48000\r\n" + audioSecret + "\r\n";
    }
    if (startsWith(request, "SETUP streamid=video")) {
        return ok + "Transport: server_port=47998\r\n" + videoSecret + "\r\n";
    }
    if (startsWith(request, "SETUP streamid=control")) {
        return ok + "Transport: server_port=47999\r\nX-SS-Connect-Data: 4270471497\r\n\r\n";
    }
    return ok + "\r\n";
}

RtspHost::Answer goodHost() {
    return [](const std::string& request, QTcpSocket& client) {
        client.write(QByteArray::fromStdString(goodAnswerTo(request)));
    };
}

// A good host, but for the message that starts with `what`: it gets `reply`.
RtspHost::Answer goodHostBut(const char* what, const char* reply) {
    return [what, reply](const std::string& request, QTcpSocket& client) {
        client.write(startsWith(request, what) ? QByteArray(reply)
                                               : QByteArray::fromStdString(goodAnswerTo(request)));
    };
}

// A clock on which every look costs time, the way every step of a request does.
class CostlyClock final : public dish::ports::IClock {
  public:
    explicit CostlyClock(int msPerLook) : msPerLook_(msPerLook) {}
    std::int64_t nowMs() const noexcept override { return nowMs_ += msPerLook_; }
    std::uint64_t steadyNowUs() const noexcept override { return 0; }

  private:
    int msPerLook_;
    mutable std::int64_t nowMs_ = 0;
};

// Everything a handshake asks of the host on `port`, in order.
std::vector<std::string> wholeHandshakeWith(std::uint16_t port) {
    const std::string host = "rtsp://127.0.0.1:" + std::to_string(port);
    return {"OPTIONS " + host,      "DESCRIBE " + host,       "SETUP streamid=audio",
            "SETUP streamid=video", "SETUP streamid=control", "ANNOUNCE " + host,
            "PLAY " + host};
}

} // namespace

TEST_CASE("rtsp client: a controller's handshake asks seven things and brings back the ports",
          "[moonlight][rtsp]") {
    const RtspHost host(goodHost());
    const FakeClock clock;
    MoonlightRtspClient client("127.0.0.1", host.port(), clock);

    const auto named = client.handshake(1920, 1080, 60);
    REQUIRE(named.has_value());
    CHECK(named->controlPort == 47999);
    CHECK(named->videoPort == 47998);
    CHECK(named->audioPort == 48000);
    CHECK(named->connectData == 4270471497U);
    CHECK(host.asked() == wholeHandshakeWith(host.port()));
    CHECK(client.lastStage() == "PLAY (CSeq 7)");
}

TEST_CASE("rtsp client: one stream's ping secret stands in for the other's", "[moonlight][rtsp]") {
    struct Secrets {
        const char* audio;
        const char* video;
        const char* expectedAudio;
        const char* expectedVideo;
    };
    for (const Secrets& secrets :
         {Secrets{kAudioSecret, "", "988E4FC7E070A22F", "988E4FC7E070A22F"},
          Secrets{"", kVideoSecret, "11112222333344AA", "11112222333344AA"},
          Secrets{kAudioSecret, kVideoSecret, "988E4FC7E070A22F", "11112222333344AA"}}) {
        CAPTURE(secrets.audio, secrets.video);
        const RtspHost host([&secrets](const std::string& request, QTcpSocket& client) {
            client.write(
                QByteArray::fromStdString(goodAnswerTo(request, secrets.audio, secrets.video)));
        });
        const FakeClock clock;
        const auto named =
            MoonlightRtspClient("127.0.0.1", host.port(), clock).handshake(1920, 1080, 60);
        REQUIRE(named.has_value());
        CHECK(named->audioPingPayload == secrets.expectedAudio);
        CHECK(named->videoPingPayload == secrets.expectedVideo);
    }
}

TEST_CASE("rtsp client: an answer that says its length is not waited out", "[moonlight][rtsp]") {
    int hungUpFirst = 0;
    {
        const RtspHost host([&hungUpFirst](const std::string& request, QTcpSocket& client) {
            std::string answer = goodAnswerTo(request);
            const auto head = answer.find("\r\n\r\n");
            const auto body = answer.size() - head - 4;
            answer.insert(head, "\r\nContent-length: " + std::to_string(body));
            client.write(QByteArray::fromStdString(answer));
            if (client.waitForDisconnected(5000)) { ++hungUpFirst; }
        });
        const FakeClock clock;
        MoonlightRtspClient client("127.0.0.1", host.port(), clock);
        CHECK(client.handshake(1920, 1080, 60).has_value());
    }
    CHECK(hungUpFirst == 7); // it was the client, every time
}

TEST_CASE("rtsp client: a stream's handshake announces what both sides can encrypt",
          "[moonlight][rtsp]") {
    const RtspHost host(goodHost());
    const FakeClock clock;
    MoonlightRtspClient client("127.0.0.1", host.port(), clock);

    const auto named = client.handshake(ml::AnnounceConfig{});
    REQUIRE(named.has_value());
    CHECK(host.asked() == wholeHandshakeWith(host.port()));
    const auto agreed = ml::negotiateEncryptionFlags({.supported = 5U, .requested = 4U});
    CHECK(named->encryptionFlags == agreed);
    CHECK(host.requests().at(5).find("x-ss-general.encryptionEnabled:" + std::to_string(agreed)) !=
          std::string::npos);
}

TEST_CASE("rtsp client: a handshake ends at the first answer that is not one",
          "[moonlight][rtsp]") {
    struct Refusal {
        const char* what;
        const char* reply;
        std::size_t asked;
        const char* stage;
    };
    const std::vector<Refusal> refusals{
        {"OPTIONS", "", 1, "OPTIONS (CSeq 1)"},
        {"OPTIONS", "HTTP/1.1 200 OK\r\n\r\n", 1, "OPTIONS (CSeq 1)"},
        {"DESCRIBE", "RTSP/1.0 100 CONTINUE\r\nCSeq: 2\r\n\r\n", 2, "DESCRIBE (CSeq 2)"},
        {"DESCRIBE", "RTSP/1.0 404 NOT FOUND\r\nCSeq: 2\r\n\r\n", 2, "DESCRIBE (CSeq 2)"},
        {"SETUP streamid=audio", "", 3, "SETUP (CSeq 3)"},
        {"SETUP streamid=video", "", 4, "SETUP (CSeq 4)"},
        {"SETUP streamid=control", "", 5, "SETUP (CSeq 5)"},
        {"SETUP streamid=control", "RTSP/1.0 200 OK\r\nCSeq: 5\r\n\r\n", 5, "SETUP (CSeq 5)"},
        {"ANNOUNCE", "RTSP/1.0 400 BAD REQUEST\r\nCSeq: 6\r\n\r\n", 6, "ANNOUNCE (CSeq 6)"},
        {"PLAY", "", 7, "PLAY (CSeq 7)"},
    };
    for (const Refusal& refusal : refusals) {
        CAPTURE(refusal.what, refusal.reply);
        const RtspHost host(goodHostBut(refusal.what, refusal.reply));
        const FakeClock clock;

        MoonlightRtspClient controller("127.0.0.1", host.port(), clock);
        CHECK_FALSE(controller.handshake(1920, 1080, 60).has_value());
        CHECK(host.requests().size() == refusal.asked);
        CHECK(controller.lastStage() == refusal.stage);

        MoonlightRtspClient stream("127.0.0.1", host.port(), clock);
        CHECK_FALSE(stream.handshake(ml::AnnounceConfig{}).has_value());
        CHECK(host.requests().size() == 2 * refusal.asked);
        CHECK(stream.lastStage() == refusal.stage);
    }
}

TEST_CASE("rtsp client: a host that names no secret and no media ports is still a host",
          "[moonlight][rtsp]") {
    const RtspHost host([](const std::string& request, QTcpSocket& client) {
        const bool isControl = startsWith(request, "SETUP streamid=control");
        client.write(isControl ? QByteArray::fromStdString(goodAnswerTo(request))
                               : QByteArray("RTSP/1.0 200 OK\r\nCSeq: 1\r\n\r\n"));
    });
    const FakeClock clock;
    const auto named =
        MoonlightRtspClient("127.0.0.1", host.port(), clock).handshake(1920, 1080, 60);
    REQUIRE(named.has_value());
    CHECK(named->controlPort == 47999);
    CHECK(named->videoPort == 0);
    CHECK(named->audioPort == 0);
    CHECK(named->videoPingPayload.empty());
    CHECK(named->audioPingPayload.empty());
}

TEST_CASE("rtsp client: the dial, the question and the answer share one budget",
          "[moonlight][rtsp][budget]") {
    const RtspHost host(goodHost());
    // The clock is read at the start, for the dial, for the question and for the answer. The
    // third of those is still in time, the fourth is not.
    const CostlyClock tooSlow(MoonlightRtspClient::kRequestMs * 2 / 5);
    MoonlightRtspClient late("127.0.0.1", host.port(), tooSlow);
    CHECK_FALSE(late.handshake(1920, 1080, 60).has_value());
    CHECK(late.lastStage() == "OPTIONS (CSeq 1)");

    const CostlyClock quickEnough(MoonlightRtspClient::kRequestMs / 100);
    MoonlightRtspClient inTime("127.0.0.1", host.port(), quickEnough);
    CHECK(inTime.handshake(1920, 1080, 60).has_value());
}

TEST_CASE("rtsp client: a host that dribbles gets no more time than one that is silent",
          "[moonlight][rtsp][budget]") {
    bool clientHungUp = false;
    {
        const RtspHost host([&clientHungUp](const std::string&, QTcpSocket& client) {
            const QDeadlineTimer patience(5000);
            client.write("RTSP/1.0 200 OK\r\n");
            while (client.write("x") == 1 && client.waitForBytesWritten() &&
                   !patience.hasExpired()) {}
            clientHungUp = !patience.hasExpired();
        });
        const CostlyClock clock(MoonlightRtspClient::kRequestMs / 20);
        MoonlightRtspClient client("127.0.0.1", host.port(), clock);
        CHECK_FALSE(client.handshake(1920, 1080, 60).has_value());
        CHECK(client.lastStage() == "OPTIONS (CSeq 1)");
    }
    CHECK(clientHungUp);
}

TEST_CASE("rtsp client: a host in the house is dialled without a proxy",
          "[moonlight][rtsp][proxy]") {
    dish::test::ProxyInForce proxy;
    const FakeClock clock;
    MoonlightRtspClient client("192.0.2.1", 48010, clock, 100);
    CHECK_FALSE(client.handshake(1920, 1080, 60).has_value());
    CHECK_FALSE(proxy.wasAsked());
}

TEST_CASE("rtsp client: a complete answer arriving right as the budget hits zero is kept",
          "[moonlight][rtsp][budget]") {
    const RtspHost host([](const std::string& request, QTcpSocket& client) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        std::string answer = goodAnswerTo(request);
        const auto head = answer.find("\r\n\r\n");
        const auto body = answer.size() - head - 4;
        answer.insert(head, "\r\nContent-length: " + std::to_string(body));
        client.write(QByteArray::fromStdString(answer));
    });
    // Reads 1..4 consume 4 * 1500 = 6000 ms (start, dial, write, loop entry -> 500 ms left);
    // read 5 would drop remaining to 0, yet the framed reply already arrived in waitForReadyRead.
    const CostlyClock atTheEdge(MoonlightRtspClient::kRequestMs * 3 / 10);
    MoonlightRtspClient client("127.0.0.1", host.port(), atTheEdge);
    CHECK(client.handshake(1920, 1080, 60).has_value());
}

TEST_CASE("rtsp client: a response larger than 64 KiB is refused", "[moonlight][rtsp][budget]") {
    const RtspHost host([](const std::string&, QTcpSocket& client) {
        QByteArray flood("RTSP/1.0 200 OK\r\nCSeq: 1\r\nX-Pad: ");
        flood.append(
            QByteArray(static_cast<qsizetype>(MoonlightRtspClient::kMaxResponseBytes) + 128, 'A'));
        client.write(flood);
        client.waitForBytesWritten(5000);
    });
    const FakeClock clock;
    MoonlightRtspClient client("127.0.0.1", host.port(), clock);
    CHECK_FALSE(client.handshake(1920, 1080, 60).has_value());
    CHECK(client.lastStage() == "OPTIONS (CSeq 1)");
}

TEST_CASE("async rtsp exchange: completes 7-step handshake without blocking and cancels a "
          "stalling host in 0 ms",
          "[moonlight][rtsp][async]") {
    dish::test::ensureApp();

    SECTION("completes full-media handshake on the event loop") {
        const RtspHost host(goodHost());
        QObject owner;
        bool done = false;
        std::optional<dish::net::RtspHandshakeResult> got;
        ml::AnnounceConfig cfg{};
        cfg.width = 1920;
        cfg.height = 1080;
        cfg.fps = 60;
        dish::net::MoonlightRtspExchange::start(
            &owner, "127.0.0.1", host.port(), cfg,
            [&](std::optional<dish::net::RtspHandshakeResult> res, std::string) {
                got = std::move(res);
                done = true;
            });

        const QDeadlineTimer deadline(5000);
        while (!done && !deadline.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        REQUIRE(done);
        REQUIRE(got.has_value());
        CHECK(got->controlPort == 47999);
        CHECK(got->videoPort == 47998);
        CHECK(got->audioPort == 48000);
        CHECK(got->connectData == 4270471497U);
        CHECK(host.asked() == wholeHandshakeWith(host.port()));
    }

    SECTION("cancelling against a silent stalling TCP server returns immediately without calling "
            "done") {
        QTcpServer stalling;
        REQUIRE(stalling.listen(QHostAddress::LocalHost, 0));
        QObject owner;
        bool doneCalled = false;
        auto* ex = dish::net::MoonlightRtspExchange::start(
            &owner, "127.0.0.1", stalling.serverPort(), 1280, 720, 30,
            [&](std::optional<dish::net::RtspHandshakeResult>, std::string) { doneCalled = true; },
            5000);

        const QDeadlineTimer connectWait(1000);
        while (!stalling.hasPendingConnections() && !connectWait.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        REQUIRE(stalling.hasPendingConnections());
        const std::unique_ptr<QTcpSocket> peer(stalling.nextPendingConnection());

        QElapsedTimer elapsed;
        elapsed.start();
        ex->cancel();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        CHECK(elapsed.elapsed() < 250);
        CHECK_FALSE(doneCalled);

        // Even if the stalling server writes bytes after cancel, done must never fire.
        peer->write("RTSP/1.0 200 OK\r\nCSeq: 1\r\n\r\n");
        peer->flush();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        CHECK_FALSE(doneCalled);
    }

    SECTION(
        "start() defers the first step so done never fires synchronously before start returns") {
        QObject owner;
        bool doneCalled = false;
        // Port 0 / empty host triggers immediate error once beginCurrentStep runs; because
        // start() defers beginCurrentStep via QueuedConnection, done must not run before
        // start() returns and an immediate cancel() must suppress it completely.
        auto* ex = dish::net::MoonlightRtspExchange::start(
            &owner, "", 0, 1280, 720, 30,
            [&](std::optional<dish::net::RtspHandshakeResult>, std::string) { doneCalled = true; },
            500);
        CHECK_FALSE(doneCalled);
        ex->cancel();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        CHECK_FALSE(doneCalled);
    }
}
