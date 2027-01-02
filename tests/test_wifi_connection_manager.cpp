// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Drives the real WifiConnectionManager against a satellite whose REST API is
// answered in-process (FakeSatelliteRest.h), on virtual time with no scan and
// no socket (FakeWifiEffects.h). Every REST call it makes is seen, and nothing
// leaves the process.

#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/HTTPClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "qml/UserNoticeCopy.h"
#include "core/model/Protocol.h"
#include "core/net/Tofu.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/RestOutcome.h"
#include "core/wire/SessionCrypto.h"

#include "FakeHttpsListener.h"
#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "LogCapture.h"
#include "QSettingsFixture.h"
#include "satellite_client_test_access.h"
#include "wifi_connection_test_access.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSettings>
#include <QString>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using dish::models::DiscoveredServer;
using dish::net::ConnectIntent;
using dish::net::ConnectionEvent;
using dish::net::ConnectionEventKind;
using dish::net::ReversePairingPhase;
using dish::net::SessionState;
using dish::reducer::TransportFailure;
using dish::test::CannedAnswer;
using dish::test::FakeSatelliteRest;
using dish::test::FakeWifiEffects;
using dish::test::InstalledCatalog;
using dish::test::LogCapture;
using dish::test::PlainTextPort;

namespace {

constexpr int kHttpPort = 9443;
constexpr int kUdpPort = 9876;
constexpr std::uint8_t kPairingKeyByte = 0x11;
constexpr std::size_t kPairingKeySize = 32;
// Bounds the event-loop turns a canned REST reply needs; nothing waits on a clock.
constexpr int kReplyTimeoutMs = 5000;
// Past the first silent retry's 1 s backoff (reducer::backoffDelayMs(1)).
constexpr int kPastFirstBackoffMs = 1100;
// Past the second one's 2 s.
constexpr int kPastSecondBackoffMs = 2100;
// The version a satellite one protocol behind this build answers a 409 with.
constexpr int kOneBehind = dish::proto::kProtocolVersion - 1;

const QString kSessionsPath = QStringLiteral("/api/connections");
const QString kPairPath = QStringLiteral("/api/pair");
const QString kStatusPath = QStringLiteral("/api/pair/status");
const QString kGrantedSessionPath = QStringLiteral("/api/connections/conn_1");
const QString kPrivateIp = QStringLiteral("10.0.0.5");
const QString kOtherPrivateIp = QStringLiteral("10.0.0.6");
const QString kIpv6Ip = QStringLiteral("[fd00::5]");
// TEST-NET-3 (RFC 5737): public, and never a real host.
const QString kPublicIp = QStringLiteral("203.0.113.5");
const char* const kManagerContext = "UserNoticeCopy";

const QString kWireFailedMsg =
    QStringLiteral("The satellite accepted, but the controller link would not open. Try again.");
const QString kIpv6Msg = QStringLiteral("Satellite can only be reached over IPv4, and this address "
                                        "(%1) is IPv6. Scan again to find its IPv4 address.");
const QString kNonLocalMsg = QStringLiteral("Refusing to connect to a non-local address (%1).");
const QString kUnreachableMsg =
    QStringLiteral("PC unreachable. Check that it is powered on and on the same network.");
const QString kVersionMsg =
    QStringLiteral("This app and the satellite speak different protocol versions.");
const QString kIdentityChangedMsg =
    QStringLiteral("This satellite's security identity changed. If it was reinstalled, forget it "
                   "here and pair again.");
const QString kNotListeningMsg =
    QStringLiteral("That machine is reachable, but no satellite is listening on it. Start "
                   "Satellite there, then try again.");
const QString kStoppedRespondingMsg =
    QStringLiteral("The satellite stopped responding. It may have gone to sleep or left the "
                   "network.");
const QString kNoSecureLinkMsg =
    QStringLiteral("Could not set up a secure connection to the satellite.");
const QString kBusyMsg = QStringLiteral("PC is busy. Try again in a moment.");
const QString kLoopbackIp = QStringLiteral("127.0.0.1");

const QByteArray kGrant = R"({"connectionId":"conn_1","token":"00000001",)"
                          R"("sessionSalt":"0102030405060708","epoch":1})";
const QByteArray kGrantWithShortToken = R"({"connectionId":"conn_1","token":"0001",)"
                                        R"("sessionSalt":"0102030405060708","epoch":1})";
const QByteArray kGrantWithShortSalt = R"({"connectionId":"conn_1","token":"00000001",)"
                                       R"("sessionSalt":"0102","epoch":1})";
const QByteArray kGrantWithV7Salt =
    R"({"connectionId":"conn_1","token":"00000001",)"
    R"("sessionSalt":"a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf",)"
    R"("epoch":1,"protocolVersion":7})";
const QByteArray kShuttingDown = R"({"code":"SHUTTING_DOWN"})";
// A pair the satellite grants outright, with a key in the shape the store accepts.
const QByteArray kPairGranted = R"({"ok":true,"sharedKey":")" +
                                QByteArray(static_cast<qsizetype>(kPairingKeySize * 2), '2') +
                                R"("})";

QByteArray versionConflict(int supported) {
    return QStringLiteral(R"({"supported":%1,"supportedMin":1})").arg(supported).toUtf8();
}

DiscoveredServer satelliteAt(const QString& ip, const QString& machineId) {
    DiscoveredServer s;
    s.machineId = machineId;
    s.ip = ip;
    s.name = QStringLiteral("Pc");
    s.udpPort = kUdpPort;
    s.pairPort = kHttpPort;
    s.httpPort = kHttpPort;
    return s;
}

// Canned replies land on a later event-loop turn; this runs those turns.
bool pumpUntil(const std::function<bool()>& done) {
    const QDeadlineTimer deadline(kReplyTimeoutMs);
    while (!done()) {
        if (deadline.hasExpired()) { return false; }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}

// What the manager's own verifier answers for a satellite whose certificate is not the one pinned
// for its address: it flags the change and refuses the handshake.
bool refusesAsChanged(const QString&, const QByteArray&, bool& pinMismatch) {
    pinMismatch = true;
    return false;
}

// The same satellite's own certificate, back again.
bool acceptsTheCertificate(const QString&, const QByteArray&, bool&) { return true; }

int offeredVersionOf(const dish::test::RecordedRequest& put) {
    return QJsonDocument::fromJson(put.body)
        .object()
        .value(QStringLiteral("protocolVersion"))
        .toInt();
}

// One paired satellite, a second one for the cases that need a bystander, a
// manager wired to the in-process REST API and virtual time, and every event
// the manager raised.
struct ManagerFixture {
    DiscoveredServer server;
    DiscoveredServer other;
    QString id;
    std::shared_ptr<QSettings> settings;
    std::unique_ptr<dish::net::ConnectionStore> store;
    FakeWifiEffects effects;
    FakeSatelliteRest* rest = nullptr;     // owned by the manager's HTTPClient
    dish::net::HTTPClient* http = nullptr; // owned by the manager
    std::unique_ptr<dish::net::WifiConnectionManager> manager;
    std::vector<ConnectionEvent> events;
    std::vector<QString> pairingFailures;

    explicit ManagerFixture(const QString& ip = kPrivateIp)
        : server(satelliteAt(ip, QStringLiteral("m1"))),
          other(satelliteAt(kOtherPrivateIp, QStringLiteral("m2"))),
          id(dish::net::WifiConnection::idFor(server)), settings(dish::test::makeSharedSettings()) {
        dish::test::ensureApp();
        store = std::make_unique<dish::net::ConnectionStore>(
            std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
        pair(server);
        pair(other);
        rest = new FakeSatelliteRest;
        http = new dish::net::HTTPClient(rest, nullptr);
        manager = std::make_unique<dish::net::WifiConnectionManager>(store.get(), http,
                                                                     effects.effects(), nullptr);
        QObject::connect(manager.get(), &dish::net::WifiConnectionManager::connectionEvent,
                         manager.get(), [this](const ConnectionEvent& e) { events.push_back(e); });
        QObject::connect(
            manager.get(), &dish::net::WifiConnectionManager::pairingFailed, manager.get(),
            [this](const QString&, const QString& reason) { pairingFailures.push_back(reason); });
    }

    void pair(const DiscoveredServer& s) {
        const QString key(static_cast<int>(kPairingKeySize) * 2, QLatin1Char('1'));
        store->setSharedKey(key, dish::net::WifiConnection::idFor(s));
    }

    SessionState state() const { return manager->get(id)->state(); }

    bool settles() {
        return pumpUntil([this] { return state() != SessionState::Linking; });
    }

    long long sessionPutsTo(const QString& ip) const {
        long long puts = 0;
        for (const auto& r : rest->requests()) {
            const bool isSessionPut = r.verb == "PUT" && r.path == kSessionsPath;
            if (isSessionPut && r.host == ip) { ++puts; }
        }
        return puts;
    }

    std::vector<dish::test::RecordedRequest> sessionPuts() const {
        std::vector<dish::test::RecordedRequest> puts;
        for (const auto& r : rest->requests()) {
            if (r.verb == "PUT" && r.path == kSessionsPath) { puts.push_back(r); }
        }
        return puts;
    }

    // The satellite answers from here on with a certificate other than the one pinned for it, as a
    // reinstalled machine at a remembered address does.
    void presentChangedCertificate() {
        rest->handshakeEveryReply();
        http->setPinVerifier(&refusesAsChanged);
    }

    bool remembers(const DiscoveredServer& s) const {
        const QString sid = dish::net::WifiConnection::idFor(s);
        for (const auto& r : store->remembered()) {
            if (r.id == sid) { return true; }
        }
        return false;
    }

    // Forgets the satellite while its request waits on the satellite, and lets the reply land
    // before the deferred delete forget() asked for has run: a reply already queued when the user
    // pressed Forget. The connection is gone by the time this returns.
    void forgetThenReleaseBeforeTheDelete() {
        const QPointer<dish::net::WifiConnection> conn = manager->get(id);
        REQUIRE(conn);
        manager->forget(id);
        releaseAndDeliver();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        REQUIRE(conn.isNull());
    }

    // The same, with the reply landing once the forgotten connection has been deleted.
    void forgetThenReleaseAfterTheDelete() {
        const QPointer<dish::net::WifiConnection> conn = manager->get(id);
        REQUIRE(conn);
        manager->forget(id);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        REQUIRE(conn.isNull());
        releaseAndDeliver();
    }

    void releaseAndDeliver() {
        rest->release();
        REQUIRE(pumpUntil([this] { return rest->allAnswered(); }));
    }

    std::string expectedProof() const {
        std::array<std::uint8_t, kPairingKeySize> key{};
        key.fill(kPairingKeyByte);
        const std::string deviceId = store->getOrCreateDeviceId().toStdString();
        return dish::wire::computeHmacProof(key.data(), deviceId);
    }

    // No key on file, and nobody refused one.
    void loseKey() { store->facade().sharedKeys().remove(id); }

    // Lets the silent retry armed now fall due, and its reply land.
    void retryAfter(int ms) {
        effects.advance(ms);
        REQUIRE(pumpUntil([this] { return rest->allAnswered(); }));
    }

    // A silent connect that the satellite turns away with a 503, which parks the
    // row Stale and arms the first backoff retry.
    void failSilently() {
        rest->answerOnce("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
        manager->connectTo(server, ConnectIntent::AutoReconnect);
        REQUIRE(settles());
        REQUIRE(state() == SessionState::Stale);
    }
};

// The satellite granted a session (it now holds a slot for conn_1) and the
// link never came up here.
void requireGrantReleased(const ManagerFixture& f) {
    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 1);
    REQUIRE(f.rest->count("DELETE", kGrantedSessionPath) == 1);
    const auto& release = f.rest->requests().back();
    REQUIRE(release.path == kGrantedSessionPath);
    REQUIRE(release.deviceId.toStdString() == f.store->getOrCreateDeviceId().toStdString());
    REQUIRE(release.hmacProof.toStdString() == f.expectedProof());
}

void requireOneError(const std::vector<ConnectionEvent>& events, const QString& message) {
    REQUIRE(events.size() == 1);
    REQUIRE(events.front().kind == ConnectionEventKind::Error);
    REQUIRE(dish::qml::formatUserNotice(events.front().error).toStdString() ==
            message.toStdString());
}

void requireOneError(const ManagerFixture& f, const QString& message) {
    requireOneError(f.events, message);
}

void requireNoRetry(ManagerFixture& f) {
    REQUIRE(f.effects.pendingCalls() == 0);
    f.effects.advance(kPastFirstBackoffMs);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 1);
}

DiscoveredServer loopbackSatelliteOn(int httpPort) {
    DiscoveredServer s = satelliteAt(kLoopbackIp, QStringLiteral("m1"));
    s.httpPort = httpPort;
    return s;
}

// The manager on the app's own transport, dialling a paired satellite on a loopback port: only a
// real socket can say why nothing answered.
struct LoopbackManagerFixture {
    DiscoveredServer server;
    std::shared_ptr<QSettings> settings;
    std::unique_ptr<dish::net::ConnectionStore> store;
    FakeWifiEffects effects;
    std::unique_ptr<dish::net::WifiConnectionManager> manager;
    std::vector<ConnectionEvent> events;

    explicit LoopbackManagerFixture(int httpPort)
        : server(loopbackSatelliteOn(httpPort)), settings(dish::test::makeSharedSettings()) {
        dish::test::ensureApp();
        store = std::make_unique<dish::net::ConnectionStore>(
            std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
        const QString key(static_cast<int>(kPairingKeySize) * 2, QLatin1Char('1'));
        store->setSharedKey(key, dish::net::WifiConnection::idFor(server));
        manager = std::make_unique<dish::net::WifiConnectionManager>(
            store.get(), new dish::net::HTTPClient, effects.effects(), nullptr);
        QObject::connect(manager.get(), &dish::net::WifiConnectionManager::connectionEvent,
                         manager.get(), [this](const ConnectionEvent& e) { events.push_back(e); });
    }
};

} // namespace

// ---- A granted session the link cannot use ----

TEST_CASE("wifi manager: a user connect whose socket will not open reports it and releases the "
          "granted session",
          "[manager][grant]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    REQUIRE(f.effects.linkAttempts() == 1);
    requireGrantReleased(f);
    requireOneError(f, kWireFailedMsg);
}

TEST_CASE("wifi manager: a silent connect whose socket will not open releases the granted session "
          "quietly and does not retry",
          "[manager][grant]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});

    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);

    REQUIRE(f.settles());
    requireGrantReleased(f);
    REQUIRE(f.events.empty());
    requireNoRetry(f);
}

TEST_CASE("wifi manager: a granted token of the wrong length is reported and the session released",
          "[manager][grant]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrantWithShortToken});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    REQUIRE(f.effects.linkAttempts() == 0);
    requireGrantReleased(f);
    requireOneError(f, kWireFailedMsg);
}

TEST_CASE("wifi manager: a granted salt of the wrong length is reported and the session released",
          "[manager][grant]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrantWithShortSalt});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    REQUIRE(f.effects.linkAttempts() == 0);
    requireGrantReleased(f);
    requireOneError(f, kWireFailedMsg);
}

TEST_CASE("wifi manager: a Protocol 7 grant carrying a 32-byte salt opens the controller link",
          "[manager][grant]") {
    ManagerFixture f;
    f.effects.allowLinks();
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrantWithV7Salt});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    REQUIRE(f.effects.linkAttempts() == 1);
    REQUIRE(f.events.empty());
    REQUIRE(f.state() == SessionState::Live);
}

TEST_CASE("wifi manager: a silent connect with unusable material releases the session quietly",
          "[manager][grant]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrantWithShortToken});

    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);

    REQUIRE(f.settles());
    requireGrantReleased(f);
    REQUIRE(f.events.empty());
    requireNoRetry(f);
}

// ---- A reply that lands after a forget ----

TEST_CASE("wifi manager: a session granted after a forget does not reach the forgotten satellite",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->hold();

    // A key on file, so the connect goes straight to the session PUT.
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    SECTION("landing before the forgotten connection is deleted") {
        f.forgetThenReleaseBeforeTheDelete();
    }
    SECTION("landing after the forgotten connection is deleted") {
        f.forgetThenReleaseAfterTheDelete();
    }

    REQUIRE(f.effects.linkAttempts() == 0);
    REQUIRE(f.manager->get(f.id) == nullptr);
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE_FALSE(f.remembers(f.server));
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: a PIN pair's key that lands after a forget is not kept",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->hold();

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    SECTION("landing before the forgotten connection is deleted") {
        f.forgetThenReleaseBeforeTheDelete();
    }
    SECTION("landing after the forgotten connection is deleted") {
        f.forgetThenReleaseAfterTheDelete();
    }

    REQUIRE_FALSE(f.manager->isPairingInFlight(f.id));
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.manager->get(f.id) == nullptr);
    // Keyed, it would have gone straight on to open a session.
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 0);
    REQUIRE(f.pairingFailures.empty());
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: a connect's pair that lands after a forget does not key the satellite "
          "again",
          "[manager][forget]") {
    ManagerFixture f;
    // No key on file, so the connect starts with a PIN-less pair.
    f.loseKey();
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->hold();

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    SECTION("landing before the forgotten connection is deleted") {
        f.forgetThenReleaseBeforeTheDelete();
    }
    SECTION("landing after the forgotten connection is deleted") {
        f.forgetThenReleaseAfterTheDelete();
    }

    REQUIRE_FALSE(f.manager->isPairingInFlight(f.id));
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.manager->get(f.id) == nullptr);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 0);
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: an approval request's reply that lands after the sheet closed and a "
          "Forget is dropped",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->hold();

    f.manager->requestReversePairing(f.server);
    // Closing the sheet cancels the attempt, and only then can the user reach Forget.
    f.manager->cancelReversePairing();
    f.forgetThenReleaseAfterTheDelete();

    REQUIRE_FALSE(f.manager->isPairingInFlight(f.id));
    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::Idle);
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.manager->get(f.id) == nullptr);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 0);
    REQUIRE_FALSE(f.remembers(f.server));
}

TEST_CASE("wifi manager: forgetting a satellite ends the approval request aimed at it",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->hold();

    f.manager->requestReversePairing(f.server);
    f.forgetThenReleaseAfterTheDelete();

    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::Idle);
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.manager->get(f.id) == nullptr);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 0);
    REQUIRE_FALSE(f.remembers(f.server));
}

TEST_CASE("wifi manager: forgetting a satellite drops the pin its address was given, remembered or "
          "not",
          "[manager][forget][identity]") {
    ManagerFixture f;
    // Pinned by an approval request's first handshake, for a satellite that never paired.
    f.store->facade().pins().pin(f.server.ip, QString(64, QLatin1Char('0')));
    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));
    REQUIRE_FALSE(f.remembers(f.server));

    f.manager->forget(f.id);

    REQUIRE_FALSE(f.store->facade().pins().pinnedFingerprint(f.server.ip).has_value());
}

// ---- A reply from before a Forget, landing on the connection a fresh pair made ----

TEST_CASE(
    "wifi manager: a session PUT sent before a Forget leaves the connection a fresh pair made "
    "alone",
    "[manager][forget]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.rest->hold();
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.manager->forget(f.id);
    f.manager->pairWithPin(f.server, QStringLiteral("1234"));

    f.rest->releaseFirst("PUT", kSessionsPath);
    REQUIRE(pumpUntil([&f] { return f.rest->delivered() == 1; }));

    REQUIRE(f.state() == SessionState::Linking);
    REQUIRE(f.manager->isPairingInFlight(f.id));
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: a PIN pair's key from before a Forget does not key the connection a "
          "fresh pair made",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->hold();
    f.manager->pairWithPin(f.server, QStringLiteral("1111"));
    f.manager->forget(f.id);
    f.manager->pairWithPin(f.server, QStringLiteral("2222"));

    f.rest->releaseFirst("POST", kPairPath);
    REQUIRE(pumpUntil([&f] { return f.rest->delivered() == 1; }));

    // The fresh pair is still out, and the old answer neither ended it nor keyed it.
    REQUIRE(f.manager->isPairingInFlight(f.id));
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 0);
    REQUIRE(f.state() == SessionState::Linking);
}

TEST_CASE("wifi manager: a connect's pair from before a Forget does not key the connection a "
          "fresh pair made",
          "[manager][forget]") {
    ManagerFixture f;
    // No key on file, so the connect starts with a PIN-less pair.
    f.loseKey();
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->hold();
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.manager->forget(f.id);
    f.manager->pairWithPin(f.server, QStringLiteral("2222"));

    f.rest->releaseFirst("POST", kPairPath);
    REQUIRE(pumpUntil([&f] { return f.rest->delivered() == 1; }));

    REQUIRE(f.manager->isPairingInFlight(f.id));
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 0);
    REQUIRE(f.state() == SessionState::Linking);
}

TEST_CASE("wifi manager: an approval request's reply from before a Forget leaves a fresh pair in "
          "flight",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->hold();
    f.manager->requestReversePairing(f.server);
    f.manager->forget(f.id);
    f.manager->pairWithPin(f.server, QStringLiteral("2222"));

    f.rest->releaseFirst("POST", kPairPath);
    REQUIRE(pumpUntil([&f] { return f.rest->delivered() == 1; }));

    REQUIRE(f.manager->isPairingInFlight(f.id));
    REQUIRE_FALSE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.state() == SessionState::Linking);
}

TEST_CASE("wifi manager: a 401 from before a Forget does not erase the key a fresh pair stored",
          "[manager][forget]") {
    ManagerFixture f;
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{401, R"({"code":"NOT_PAIRED"})"});
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->hold();
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.manager->forget(f.id);
    f.manager->pairWithPin(f.server, QStringLiteral("2222"));
    f.rest->releaseFirst("POST", kPairPath);
    REQUIRE(pumpUntil([&f] { return f.store->sharedKey(f.id).has_value(); }));

    f.rest->releaseFirst("PUT", kSessionsPath);
    REQUIRE(pumpUntil([&f] { return f.rest->delivered() == 2; }));

    REQUIRE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.events.empty());
}

// ---- A reply that lands after the user's Disconnect ----

TEST_CASE("wifi manager: a grant that lands after a user's Disconnect is handed back, not "
          "adopted",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->hold();

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.manager->disconnect(f.id);
    f.releaseAndDeliver();

    REQUIRE(f.effects.linkAttempts() == 0);
    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.rest->count("DELETE", kGrantedSessionPath) == 1);
    REQUIRE_FALSE(f.remembers(f.server));
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: a refusal that lands after a user's Disconnect leaves the row as the user "
          "left it",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.rest->hold();

    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);
    f.manager->disconnect(f.id);
    f.releaseAndDeliver();

    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.effects.pendingCalls() == 0);
    REQUIRE(f.events.empty());
}

// ---- A satellite whose certificate changed ----

TEST_CASE("wifi manager: a PIN pair with a satellite whose certificate changed says so, and does "
          "not blame the PIN",
          "[manager][identity]") {
    ManagerFixture f;
    f.presentChangedCertificate();

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    REQUIRE(f.state() == SessionState::Idle);
    CHECK(f.manager->get(f.id)->identityChanged());
    // Every reason the sheet can mark its field with would blame the PIN or the network.
    REQUIRE(f.pairingFailures.empty());
    requireOneError(f, kIdentityChangedMsg);
}

TEST_CASE("wifi manager: a user connect whose pair meets a changed certificate says so",
          "[manager][identity]") {
    ManagerFixture f;
    // No key on file, so the connect starts with a pair.
    f.loseKey();
    f.presentChangedCertificate();

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    REQUIRE(f.state() == SessionState::Idle);
    requireOneError(f, kIdentityChangedMsg);
}

TEST_CASE("wifi manager: a user connect to a satellite whose certificate changed says so and does "
          "not retry",
          "[manager][identity]") {
    ManagerFixture f;
    f.presentChangedCertificate();

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    REQUIRE(f.state() == SessionState::Idle);
    CHECK(f.manager->get(f.id)->identityChanged());
    requireOneError(f, kIdentityChangedMsg);
    requireNoRetry(f);
}

TEST_CASE("wifi manager: a silent reconnect to a satellite whose certificate changed stops without "
          "a word or a retry",
          "[manager][identity]") {
    ManagerFixture f;
    f.presentChangedCertificate();

    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);

    REQUIRE(f.settles());
    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.events.empty());
    requireNoRetry(f);
}

TEST_CASE("wifi manager: a changed certificate ends the backoff, so a later failure starts it over",
          "[manager][identity]") {
    ManagerFixture f;
    f.failSilently();
    // The first silent retry meets the changed certificate.
    f.presentChangedCertificate();
    f.effects.advance(kPastFirstBackoffMs);
    REQUIRE(f.settles());
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 2);
    // The satellite has its own certificate back, and is turning connections away.
    f.http->setPinVerifier(&acceptsTheCertificate);
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);
    REQUIRE(f.settles());

    // Due after the first step of the curve, not the second.
    f.effects.advance(kPastFirstBackoffMs);

    REQUIRE(f.rest->count("PUT", kSessionsPath) == 4);
}

TEST_CASE("wifi manager: an approval request to a satellite whose certificate changed ends on the "
          "changed identity, not a decline",
          "[manager][identity]") {
    ManagerFixture f;
    f.presentChangedCertificate();

    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::IdentityChanged);
    requireOneError(f, kIdentityChangedMsg);
}

TEST_CASE("wifi manager: an approval request to a satellite on another protocol version ends on "
          "the version, not a decline",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answer("POST", kPairPath, CannedAnswer{409, R"({"ok":false,"error":"protocol"})"});

    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::VersionMismatch);
    requireOneError(f, kVersionMsg);
}

TEST_CASE("wifi manager: an approval request nobody answers says the satellite is unreachable",
          "[manager][reverse]") {
    ManagerFixture f;

    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::TimedOut);
    requireOneError(f, kUnreachableMsg);
}

TEST_CASE("wifi manager: an approval poll that meets a changed certificate ends the attempt",
          "[manager][identity]") {
    ManagerFixture f;
    f.rest->answer("POST", kPairPath, CannedAnswer{200, R"({"ok":false,"pending":true})"});
    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));
    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    f.presentChangedCertificate();

    // The poll runs on the manager's own one-second timer.
    REQUIRE(pumpUntil([&f] { return f.rest->count("GET", kStatusPath) == 1; }));
    REQUIRE(pumpUntil([&f] { return f.rest->allAnswered(); }));

    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::IdentityChanged);
    requireOneError(f, kIdentityChangedMsg);
}

// ---- Why nothing answered ----

TEST_CASE("wifi manager: a user connect to a port that does not speak TLS says no secure "
          "connection could be set up",
          "[manager][transport]") {
    REQUIRE(dish::test::useTestTlsBackend());
    PlainTextPort plain;
    REQUIRE(plain.listening());
    LoopbackManagerFixture f(plain.port());

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(pumpUntil([&f] { return !f.events.empty(); }));
    requireOneError(f.events, kNoSecureLinkMsg);
}

TEST_CASE("wifi manager: a user connect nothing answers names the cause, where it is one to act on",
          "[manager][transport]") {
    const auto [failure, message] = GENERATE(table<TransportFailure, QString>({
        {TransportFailure::Refused, kNotListeningMsg},
        {TransportFailure::TimedOut, kStoppedRespondingMsg},
        {TransportFailure::Tls, kNoSecureLinkMsg},
        {TransportFailure::Unreachable, kUnreachableMsg},
        {TransportFailure::Aborted, kUnreachableMsg},
        {TransportFailure::Other, kUnreachableMsg},
        {TransportFailure::None, kUnreachableMsg},
    }));
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{0, {}, failure});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    requireOneError(f, message);
    CHECK_FALSE(f.manager->get(f.id)->serverBusy());
}

TEST_CASE("wifi manager: a satellite that stays refused logs the cause once, not every retry",
          "[manager][transport]") {
    LogCapture logged;
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{0, {}, TransportFailure::Refused});
    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);
    REQUIRE(f.settles());

    f.retryAfter(kPastFirstBackoffMs);
    f.retryAfter(kPastSecondBackoffMs);

    REQUIRE(f.rest->count("PUT", kSessionsPath) == 3);
    REQUIRE(logged.countContaining(QStringLiteral("connection refused")) == 1);
}

TEST_CASE("wifi manager: a retry that meets a new cause logs it", "[manager][transport]") {
    LogCapture logged;
    ManagerFixture f;
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{0, {}, TransportFailure::Refused});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{0, {}, TransportFailure::TimedOut});
    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);
    REQUIRE(f.settles());

    f.retryAfter(kPastFirstBackoffMs);

    REQUIRE(f.rest->count("PUT", kSessionsPath) == 2);
    REQUIRE(logged.countContaining(QStringLiteral("connection refused")) == 1);
    REQUIRE(logged.countContaining(QStringLiteral("timed out")) == 1);
}

// ---- Silent retries ----

TEST_CASE("wifi manager: a silent failure retries once its backoff has passed",
          "[manager][retry]") {
    ManagerFixture f;
    f.failSilently();
    REQUIRE(f.effects.pendingCalls() == 1);

    f.effects.advance(kPastFirstBackoffMs);

    REQUIRE(f.rest->count("PUT", kSessionsPath) == 2);
}

TEST_CASE("wifi manager: a user disconnect cancels the silent retry still waiting out its backoff",
          "[manager][retry]") {
    ManagerFixture f;
    f.failSilently();

    f.manager->disconnect(f.id);
    f.effects.advance(kPastFirstBackoffMs);

    REQUIRE(f.effects.scansStarted() == 0);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 1);
    REQUIRE(f.state() == SessionState::Idle);
}

// ---- Discovery ----

TEST_CASE("wifi manager: a scan runs once at a time and publishes what it found",
          "[manager][discovery]") {
    ManagerFixture f;
    int published = 0;
    QObject::connect(f.manager.get(), &dish::net::WifiConnectionManager::discoveredChanged,
                     f.manager.get(), [&published] { ++published; });

    f.manager->startDiscovery();
    f.manager->startDiscovery();
    REQUIRE(f.effects.scansStarted() == 1);
    REQUIRE(f.manager->isScanning());
    f.effects.finishScans({f.server});

    REQUIRE_FALSE(f.manager->isScanning());
    REQUIRE(published == 1);
    REQUIRE(f.manager->discoveredServers().size() == 1);

    // Repeating an identical foreground discovery sweep emits zero discoveredChanged churn
    // (D-83.1).
    f.manager->startDiscovery();
    f.effects.finishScans({f.server});
    REQUIRE_FALSE(f.manager->isScanning());
    REQUIRE(published == 1);

    // Cancelling an in-flight discovery discards any late sweep result cleanly.
    f.manager->startDiscovery();
    REQUIRE(f.manager->isScanning());
    f.manager->cancelDiscovery();
    REQUIRE_FALSE(f.manager->isScanning());
    f.effects.finishScans({f.other});
    REQUIRE(published == 1);
    REQUIRE(f.manager->discoveredServers().size() == 1);

    // One missed sweep keeps the host in grace with zero discoveredChanged churn; a second
    // consecutive miss prunes it cleanly, while resolveServerTarget still resolves open dialogs.
    f.manager->startDiscovery();
    f.effects.finishScans({});
    REQUIRE(published == 1);
    REQUIRE(f.manager->discoveredServers().size() == 1);

    f.manager->startDiscovery();
    f.effects.finishScans({f.server});
    REQUIRE(published == 1);

    f.manager->startDiscovery();
    f.effects.finishScans({});
    REQUIRE(published == 1);
    REQUIRE(f.manager->discoveredServers().size() == 1);

    f.manager->startDiscovery();
    f.effects.finishScans({});
    REQUIRE(published == 2);
    REQUIRE(f.manager->discoveredServers().isEmpty());
    REQUIRE(f.manager->resolveServerTarget(f.id).has_value());
}

TEST_CASE("wifi manager: custom hostname resolution validates private IPv4 post-lookup and avoids "
          "ghost rows",
          "[manager][custom][dns]") {
    ManagerFixture f;
    const QString kNewIp = QStringLiteral("10.0.0.99");
    const DiscoveredServer kNewSat = satelliteAt(kNewIp, QString());
    const QString kNewId = dish::net::WifiConnection::idFor(kNewSat);

    // Public IPv4 resolution result is refused after DNS lookup with zero HTTP traffic.
    dish::net::WifiConnectionManager::CustomSatelliteResult publicRes;
    bool publicCalled = false;
    f.manager->connectCustomAddress(
        QStringLiteral("public-sat.local"), QString(),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            publicCalled = true;
            publicRes = r;
        });
    REQUIRE(f.effects.resolvesStarted() == 1);
    REQUIRE(f.effects.lastResolvedHost() == QStringLiteral("public-sat.local"));
    f.effects.finishResolves({kPublicIp});
    REQUIRE(publicCalled);
    CHECK_FALSE(publicRes.ok);
    CHECK(dish::qml::formatUserNotice(publicRes.error) ==
          kNonLocalMsg.arg(QStringLiteral("public-sat.local")));
    REQUIRE(f.rest->requests().empty());
    REQUIRE(f.manager->get(kNewId) == nullptr);

    // IPv6-only hostname resolution is refused with IPv4-only message.
    dish::net::WifiConnectionManager::CustomSatelliteResult ipv6Res;
    f.manager->connectCustomAddress(
        QStringLiteral("ipv6-sat.local"), QString(),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) { ipv6Res = r; });
    f.effects.finishResolves({QStringLiteral("fe80::1")});
    CHECK_FALSE(ipv6Res.ok);
    CHECK_FALSE(ipv6Res.error.empty());
    REQUIRE(f.rest->requests().empty());

    // Unreachable custom target leaves NO unremembered ghost connection behind.
    dish::net::WifiConnectionManager::CustomSatelliteResult unreachableRes;
    bool unreachableDone = false;
    f.manager->connectCustomAddress(
        QStringLiteral("10.0.0.99"), QStringLiteral("Desk"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            unreachableDone = true;
            unreachableRes = r;
        });
    REQUIRE(pumpUntil([&] { return unreachableDone; }));
    CHECK_FALSE(unreachableRes.ok);
    CHECK_FALSE(unreachableRes.error.empty());
    REQUIRE(f.manager->get(kNewId) == nullptr);

    // Reachable hostname resolving to private IPv4 reaches pairing cleanly with needsPairing =
    // true.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{401, R"({"ok":false})"});
    dish::net::WifiConnectionManager::CustomSatelliteResult pairRes;
    bool pairDone = false;
    f.manager->connectCustomAddress(
        QStringLiteral("den-pc.local"), QStringLiteral("Den PC"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            pairDone = true;
            pairRes = r;
        });
    f.effects.finishResolves({QStringLiteral("fe80::1"), kNewIp});
    REQUIRE(pumpUntil([&] { return pairDone; }));
    CHECK(pairRes.ok);
    CHECK(pairRes.needsPairing);
    CHECK(pairRes.serverId == kNewId);
    CHECK(pairRes.serverLabel == QStringLiteral("Den PC"));
    REQUIRE(std::any_of(f.events.begin(), f.events.end(), [&](const ConnectionEvent& e) {
        return e.kind == ConnectionEventKind::PairingRequired && e.server.ip == kNewIp;
    }));
}

TEST_CASE("wifi manager: custom Tailscale CGNAT addresses, MagicDNS, and custom UDP port plumbing",
          "[manager][custom][udp][tailscale]") {
    ManagerFixture f;
    const QString kTailscaleIp = QStringLiteral("100.64.10.20");
    constexpr int kCustomHttpPort = 9444;
    constexpr int kCustomUdpPort = 9900;
    const QString kExpectedId = QStringLiteral("wifi:100.64.10.20:9900");

    // Out-of-range UDP ports fail immediately with zero DNS/HTTP traffic.
    dish::net::WifiConnectionManager::CustomSatelliteResult badPortRes;
    bool badPortDone = false;
    f.manager->connectCustomAddress(
        kTailscaleIp, QStringLiteral("Bad"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            badPortDone = true;
            badPortRes = r;
        },
        0);
    REQUIRE(badPortDone);
    CHECK_FALSE(badPortRes.ok);
    CHECK_FALSE(badPortRes.error.empty());
    CHECK(f.rest->requests().empty());
    CHECK(f.effects.totalResolvesStarted() == 0);

    // Direct 100.64.0.0/10 Tailscale IP + custom HTTPS and UDP ports.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{401, R"({"ok":false})"});
    dish::net::WifiConnectionManager::CustomSatelliteResult tsRes;
    bool tsDone = false;
    f.manager->connectCustomAddress(
        QStringLiteral("100.64.10.20:9444"), QStringLiteral("Tailscale PC"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            tsDone = true;
            tsRes = r;
        },
        kCustomUdpPort);
    REQUIRE(pumpUntil([&] { return tsDone; }));
    CHECK(tsRes.ok);
    CHECK(tsRes.needsPairing);
    CHECK(tsRes.serverId == kExpectedId);
    auto* tsConn = f.manager->get(kExpectedId);
    REQUIRE(tsConn != nullptr);
    CHECK(tsConn->server().ip == kTailscaleIp);
    CHECK(tsConn->server().httpPort == kCustomHttpPort);
    CHECK(tsConn->server().udpPort == kCustomUdpPort);
    CHECK(tsConn->server().hostname.isEmpty());

    // Completing PIN pairing opens the UDP link on the custom UDP port (9900).
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.manager->pairWithPin(tsConn->server(), QStringLiteral("1234"));
    REQUIRE(pumpUntil([&] { return f.effects.linkAttempts() == 1; }));
    CHECK(f.effects.lastLinkIp() == kTailscaleIp.toStdString());
    CHECK(f.effects.lastLinkPort() == kCustomUdpPort);
    REQUIRE(pumpUntil([&] { return f.rest->allAnswered(); }));

    // Changing custom UDP port must NOT silently alias an existing remembered/discovered host.
    f.store->remember(f.server); // 10.0.0.5:9443, udpPort=9876, id=mid:m1
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{401, R"({"ok":false})"});
    dish::net::WifiConnectionManager::CustomSatelliteResult altUdpRes;
    bool altUdpDone = false;
    f.manager->connectCustomAddress(
        QStringLiteral("10.0.0.5:9443"), QStringLiteral("Alt UDP"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            altUdpDone = true;
            altUdpRes = r;
        },
        9901);
    REQUIRE(pumpUntil([&] { return altUdpDone; }));
    CHECK(altUdpRes.ok);
    CHECK(altUdpRes.serverId == QStringLiteral("wifi:10.0.0.5:9901"));
    auto* altConn = f.manager->get(QStringLiteral("wifi:10.0.0.5:9901"));
    REQUIRE(altConn != nullptr);
    CHECK(altConn->server().udpPort == 9901);

    // MagicDNS (*.ts.net) hostname resolves to 100.64.0.0/10 and records hostname for reconnects.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{401, R"({"ok":false})"});
    dish::net::WifiConnectionManager::CustomSatelliteResult magicRes;
    bool magicDone = false;
    f.manager->connectCustomAddress(
        QStringLiteral("gaming-pc.ts.net"), QString(),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            magicDone = true;
            magicRes = r;
        },
        9902);
    REQUIRE(f.effects.resolvesStarted() == 1);
    f.effects.finishResolves({QStringLiteral("fd7a:115c:a1e0::1"), QStringLiteral("100.100.5.9")});
    REQUIRE(pumpUntil([&] { return magicDone; }));
    CHECK(magicRes.ok);
    CHECK(magicRes.needsPairing);
    CHECK(magicRes.serverId == QStringLiteral("wifi:100.100.5.9:9902"));
    auto* magicConn = f.manager->get(magicRes.serverId);
    REQUIRE(magicConn != nullptr);
    CHECK(magicConn->server().hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(magicConn->server().udpPort == 9902);
}

TEST_CASE("wifi manager: cancelling pairing drops transient custom probe without dropping "
          "remembered or discovered hosts",
          "[manager][custom][pairing]") {
    ManagerFixture f;
    const QString kTransientIp = QStringLiteral("10.0.0.99");
    const QString kTransientId = QStringLiteral("wifi:10.0.0.99:9876");

    // 1. Custom probe -> PairingRequired -> reverse pairing + "New code" -> cancelReversePairing.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{401, R"({"ok":false})"});
    bool done = false;
    f.manager->connectCustomAddress(
        kTransientIp, QStringLiteral("Transient Box"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult&) { done = true; });
    REQUIRE(pumpUntil([&] { return done; }));
    auto* conn = f.manager->get(kTransientId);
    REQUIRE(conn != nullptr);

    f.rest->answer("POST", kPairPath, CannedAnswer{200, R"({"ok":false,"pending":true})"});
    f.manager->requestReversePairing(conn->server());
    REQUIRE(pumpUntil([&] { return !f.manager->isPairingInFlight(kTransientId); }));
    // Issuing a fresh code for the SAME host must preserve transient tracking.
    f.manager->requestReversePairing(conn->server());
    REQUIRE(pumpUntil([&] { return !f.manager->isPairingInFlight(kTransientId); }));
    REQUIRE(f.manager->get(kTransientId) != nullptr);

    f.manager->cancelReversePairing();
    CHECK(f.manager->get(kTransientId) == nullptr);

    // 2. Custom probe -> wrong PIN -> abandonPairing removes the ghost connection.
    f.rest->answer("POST", kPairPath, CannedAnswer{401, R"({"ok":false})"});
    done = false;
    f.manager->connectCustomAddress(
        kTransientIp, QStringLiteral("Transient Box"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult&) { done = true; });
    REQUIRE(pumpUntil([&] { return done; }));
    conn = f.manager->get(kTransientId);
    REQUIRE(conn != nullptr);
    f.manager->pairWithPin(conn->server(), QStringLiteral("0000"));
    REQUIRE(pumpUntil([&] { return !f.manager->isPairingInFlight(kTransientId); }));
    REQUIRE(f.manager->get(kTransientId) != nullptr);

    f.manager->abandonPairing(kTransientId);
    CHECK(f.manager->get(kTransientId) == nullptr);

    // 3. Actually-remembered host is NOT dropped on pairing cancel.
    f.store->remember(f.server);
    f.loseKey();
    done = false;
    f.manager->connectCustomAddress(
        f.server.ip, QString(),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult&) { done = true; });
    REQUIRE(pumpUntil([&] { return done; }));
    REQUIRE(f.manager->get(f.id) != nullptr);
    f.manager->abandonPairing(f.id);
    f.manager->cancelReversePairing();
    CHECK(f.manager->get(f.id) != nullptr);
    CHECK(f.remembers(f.server));

    // 4. Discovered unremembered host leaves connections_ on cancel but remains in discovered_.
    const DiscoveredServer disc =
        satelliteAt(QStringLiteral("10.0.0.88"), QStringLiteral("m-disc"));
    const QString discId = disc.id();
    f.manager->startDiscovery();
    f.effects.finishScans({disc});
    REQUIRE(f.manager->discoveredServers().size() == 1);
    done = false;
    f.manager->connectCustomAddress(
        QStringLiteral("disc-box.local"), QStringLiteral("Disc Box"),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult&) { done = true; });
    REQUIRE(f.effects.resolvesStarted() == 1);
    f.effects.finishResolves({disc.ip});
    REQUIRE(pumpUntil([&] { return done; }));
    REQUIRE(f.manager->get(discId) != nullptr);

    // resolveServerTarget must carry forward the manual hostname and custom name even while the
    // host is also in discovered_.
    const auto resolvedTarget = f.manager->resolveServerTarget(discId);
    REQUIRE(resolvedTarget.has_value());
    CHECK(resolvedTarget->hostname == QStringLiteral("disc-box.local"));
    CHECK(resolvedTarget->name == QStringLiteral("Disc Box"));

    f.manager->abandonPairing(discId);
    CHECK(f.manager->get(discId) == nullptr);
    REQUIRE(f.manager->discoveredServers().size() == 1);
    CHECK(f.manager->discoveredServers().first().id() == discId);
}

TEST_CASE("wifi manager: remembered hostname re-resolves asynchronously on reconnect and retry "
          "without overlapping lookups",
          "[manager][reconnect][dns]") {
    SECTION("stable machineId row re-resolves on autoReconnectAll and onRetryDue") {
        ManagerFixture f;
        DiscoveredServer ts = satelliteAt(QStringLiteral("100.64.0.10"), QStringLiteral("m-ts"));
        ts.hostname = QStringLiteral("desk-pc.ts.net");
        f.pair(ts);
        f.store->remember(ts);
        f.store->facade().pins().pin(QStringLiteral("100.64.0.10"), QStringLiteral("fp-ts"));
        f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

        // Two rapid autoReconnectAll calls must trigger only ONE DNS lookup.
        f.manager->autoReconnectAll();
        f.manager->autoReconnectAll();
        REQUIRE(f.effects.resolvesStarted() == 1);
        CHECK(f.effects.totalResolvesStarted() == 1);
        CHECK(f.effects.lastResolvedHost() == QStringLiteral("desk-pc.ts.net"));

        f.effects.finishResolves(
            {QStringLiteral("fd7a:115c:a1e0::1"), QStringLiteral("100.64.0.22")});
        REQUIRE(pumpUntil([&] {
            auto* c = f.manager->get(ts.id());
            return c != nullptr && c->state() == SessionState::Stale;
        }));
        CHECK(f.sessionPutsTo(QStringLiteral("100.64.0.22")) == 1);
        CHECK(f.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.22")) ==
              QStringLiteral("fp-ts"));
        REQUIRE(f.store->remembered().size() == 1);
        CHECK(f.store->remembered().first().ip == QStringLiteral("100.64.0.22"));

        // Backoff retry also re-resolves asynchronously and picks up a subsequent IP move.
        f.effects.advance(kPastFirstBackoffMs);
        REQUIRE(f.effects.resolvesStarted() == 1);
        CHECK(f.effects.totalResolvesStarted() == 2);
        f.effects.finishResolves({QStringLiteral("100.64.0.33")});
        REQUIRE(pumpUntil([&] { return f.sessionPutsTo(QStringLiteral("100.64.0.33")) == 1; }));
        REQUIRE(pumpUntil([&] { return f.rest->allAnswered(); }));
    }

    SECTION("manual hostname row without machineId migrates key, pin, and id cleanly") {
        ManagerFixture f;
        DiscoveredServer manual = satelliteAt(QStringLiteral("10.0.0.50"), QString());
        manual.hostname = QStringLiteral("den-pc.local");
        const QString oldId = manual.id();
        const QString newId = QStringLiteral("wifi:10.0.0.77:9876");
        f.pair(manual);
        f.store->remember(manual);
        f.store->facade().pins().pin(QStringLiteral("10.0.0.50"), QStringLiteral("fp-den"));
        f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

        f.manager->autoReconnectAll();
        REQUIRE(f.effects.resolvesStarted() == 1);
        f.effects.finishResolves({QStringLiteral("10.0.0.77")});
        REQUIRE(pumpUntil([&] { return f.sessionPutsTo(QStringLiteral("10.0.0.77")) == 1; }));
        REQUIRE(pumpUntil([&] { return f.rest->allAnswered(); }));

        CHECK(f.manager->get(oldId) == nullptr);
        CHECK(f.manager->get(newId) != nullptr);
        CHECK(f.store->sharedKey(newId).has_value());
        CHECK_FALSE(f.store->sharedKey(oldId).has_value());
        CHECK(f.store->facade().pins().pinnedFingerprint(QStringLiteral("10.0.0.77")) ==
              QStringLiteral("fp-den"));
        REQUIRE(f.store->remembered().size() == 1);
        CHECK(f.store->remembered().first().id == newId);
    }

    SECTION("transient DNS failure falls back to last known IP while public or IPv6-only answers "
            "refuse") {
        ManagerFixture f;
        DiscoveredServer ts = satelliteAt(QStringLiteral("100.64.0.10"), QStringLiteral("m-fb"));
        ts.hostname = QStringLiteral("offline.ts.net");
        f.pair(ts);
        f.store->remember(ts);
        f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

        f.manager->autoReconnectAll();
        REQUIRE(f.effects.resolvesStarted() == 1);
        f.effects.finishResolves({});
        REQUIRE(pumpUntil([&] {
            auto* c = f.manager->get(ts.id());
            return c != nullptr && c->state() == SessionState::Stale;
        }));
        CHECK(f.sessionPutsTo(QStringLiteral("100.64.0.10")) == 1);

        // Retry resolving explicitly to a public IP must NOT silently fall back to the stale IP.
        f.effects.advance(kPastFirstBackoffMs);
        REQUIRE(f.effects.resolvesStarted() == 1);
        f.effects.finishResolves({kPublicIp});
        CHECK(f.sessionPutsTo(QStringLiteral("100.64.0.10")) == 1);
        CHECK(f.sessionPutsTo(kPublicIp) == 0);
        CHECK(f.events.empty());

        // User-initiated reconnect with a public or IPv6-only DNS answer refuses with an error
        // and sends zero HTTP requests.
        const auto rows = f.store->remembered();
        REQUIRE(rows.size() == 1);
        f.manager->reconnectRemembered(rows.first(), ConnectIntent::UserInitiated);
        REQUIRE(f.effects.resolvesStarted() == 1);
        f.effects.finishResolves({kPublicIp});
        CHECK(f.sessionPutsTo(QStringLiteral("100.64.0.10")) == 1);
        CHECK(f.sessionPutsTo(kPublicIp) == 0);
        requireOneError(f, kNonLocalMsg.arg(QStringLiteral("offline.ts.net")));

        f.events.clear();
        f.manager->reconnectRemembered(rows.first(), ConnectIntent::UserInitiated);
        REQUIRE(f.effects.resolvesStarted() == 1);
        f.effects.finishResolves({QStringLiteral("fe80::1")});
        CHECK(f.sessionPutsTo(QStringLiteral("100.64.0.10")) == 1);
        requireOneError(f, QStringLiteral("Satellite can only be reached over IPv4, and "
                                          "offline.ts.net only resolved to IPv6."));
    }

    SECTION("forgetting a satellite cancels its in-flight reconnect DNS lookup") {
        ManagerFixture f;
        DiscoveredServer ts = satelliteAt(QStringLiteral("100.64.0.10"), QStringLiteral("m-gone"));
        ts.hostname = QStringLiteral("gone.ts.net");
        f.pair(ts);
        f.store->remember(ts);

        f.manager->autoReconnectAll();
        REQUIRE(f.effects.resolvesStarted() == 1);
        f.manager->forget(ts.id());
        f.effects.finishResolves({QStringLiteral("100.64.0.22")});
        CHECK(f.rest->requests().empty());
        CHECK(f.manager->get(ts.id()) == nullptr);
    }
}

TEST_CASE("wifi manager: hostname repoint or spoofed beacon onto a different pinned host refuses "
          "without leaking credentials",
          "[manager][security][identity]") {
    ManagerFixture f;
    DiscoveredServer hostA = satelliteAt(QStringLiteral("100.64.0.10"), QStringLiteral("host-a"));
    hostA.name = QStringLiteral("Host A");
    hostA.hostname = QStringLiteral("desk-pc.ts.net");
    DiscoveredServer hostB = satelliteAt(QStringLiteral("100.64.0.99"), QStringLiteral("host-b"));
    hostB.name = QStringLiteral("Host B");

    f.pair(hostA);
    f.pair(hostB);
    f.store->remember(hostA);
    f.store->remember(hostB);
    f.store->facade().pins().pin(QStringLiteral("100.64.0.10"), QStringLiteral("fp-host-a"));
    f.store->facade().pins().pin(QStringLiteral("100.64.0.99"), QStringLiteral("fp-host-b"));

    dish::models::RememberedWifi rowA;
    for (const auto& r : f.store->remembered()) {
        if (r.id == hostA.id()) { rowA = r; }
    }
    REQUIRE(rowA.id == hostA.id());

    // 1. Background reconnect: poisoned DNS resolves desk-pc.ts.net to Host B's IP.
    f.manager->reconnectRemembered(rowA, ConnectIntent::AutoReconnect);
    REQUIRE(f.effects.resolvesStarted() == 1);
    f.effects.finishResolves({QStringLiteral("100.64.0.99")});
    CHECK(f.rest->requests().empty());
    CHECK(f.events.empty());

    // 2. User-initiated reconnect: refuses and emits identity-changed error without dialing.
    f.manager->reconnectRemembered(rowA, ConnectIntent::UserInitiated);
    REQUIRE(f.effects.resolvesStarted() == 1);
    f.effects.finishResolves({QStringLiteral("100.64.0.99")});
    CHECK(f.rest->requests().empty());
    requireOneError(f, kIdentityChangedMsg);

    // 3. Manual custom-connection by hostname resolving onto Host B's IP: refuses cleanly.
    dish::net::WifiConnectionManager::CustomSatelliteResult customRes;
    bool customDone = false;
    f.manager->connectCustomAddress(
        QStringLiteral("desk-pc.ts.net"), QString(),
        [&](const dish::net::WifiConnectionManager::CustomSatelliteResult& r) {
            customDone = true;
            customRes = r;
        });
    REQUIRE(f.effects.resolvesStarted() == 1);
    f.effects.finishResolves({QStringLiteral("100.64.0.99")});
    REQUIRE(customDone);
    CHECK_FALSE(customRes.ok);
    CHECK(dish::qml::formatUserNotice(customRes.error) == kIdentityChangedMsg);
    CHECK(f.rest->requests().empty());

    // 4. Spoofed discovery beacon claiming host-a at Host B's IP must not auto-dial or connect.
    f.events.clear();
    const DiscoveredServer spoofedHostA =
        satelliteAt(QStringLiteral("100.64.0.99"), QStringLiteral("host-a"));
    f.manager->startDiscovery();
    f.effects.finishScans({spoofedHostA});
    CHECK(f.rest->requests().empty());

    f.manager->connectTo(spoofedHostA, ConnectIntent::UserInitiated);
    CHECK(f.rest->requests().empty());
    requireOneError(f, kIdentityChangedMsg);

    // Both original pins and Host A's stored IP remain untouched.
    CHECK(f.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.10")) ==
          QStringLiteral("fp-host-a"));
    CHECK(f.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.99")) ==
          QStringLiteral("fp-host-b"));
    QString persistedHostAIp;
    for (const auto& r : f.store->remembered()) {
        if (r.id == hostA.id()) { persistedHostAIp = r.ip; }
    }
    CHECK(persistedHostAIp == QStringLiteral("100.64.0.10"));
}

TEST_CASE("wifi manager: forgetting one satellite sharing an IP preserves the sibling's cert pin",
          "[manager][forget][security]") {
    ManagerFixture f;
    DiscoveredServer s1 = satelliteAt(QStringLiteral("10.0.0.5"), QStringLiteral("m-sib1"));
    s1.udpPort = 9876;
    DiscoveredServer s2 = satelliteAt(QStringLiteral("10.0.0.5"), QStringLiteral("m-sib2"));
    s2.udpPort = 9900;
    f.pair(s1);
    f.pair(s2);
    f.store->remember(s1);
    f.store->remember(s2);
    f.store->facade().pins().pin(QStringLiteral("10.0.0.5"), QStringLiteral("fp-shared"));

    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.manager->connectTo(s1, ConnectIntent::AutoReconnect);
    f.manager->connectTo(s2, ConnectIntent::AutoReconnect);
    REQUIRE(pumpUntil([&] { return f.rest->allAnswered(); }));

    f.manager->forget(s1.id());
    CHECK(f.store->facade().pins().pinnedFingerprint(QStringLiteral("10.0.0.5")) ==
          QStringLiteral("fp-shared"));

    f.manager->forget(s2.id());
    CHECK_FALSE(f.store->facade().pins().pinnedFingerprint(QStringLiteral("10.0.0.5")).has_value());
}

// ---- A user disconnect sticks until the user connects again ----

TEST_CASE("wifi manager: the periodic reconnect leaves a satellite the user disconnected alone",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.store->remember(f.server);
    f.failSilently();

    f.manager->disconnect(f.id);
    f.manager->autoReconnectAll();

    REQUIRE(f.sessionPutsTo(kPrivateIp) == 1);
}

TEST_CASE("wifi manager: a finished scan does not reconnect a satellite the user disconnected",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.store->remember(f.server);
    f.failSilently();
    f.manager->disconnect(f.id);

    f.manager->startDiscovery();
    f.effects.finishScans({f.server});

    REQUIRE(f.sessionPutsTo(kPrivateIp) == 1);
}

TEST_CASE("wifi manager: the periodic reconnect still reaches a satellite the user did not "
          "disconnect",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.store->remember(f.server);
    f.store->remember(f.other);
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);
    REQUIRE(f.settles());

    f.manager->disconnect(f.id);
    f.manager->autoReconnectAll();

    REQUIRE(f.sessionPutsTo(kPrivateIp) == 1);
    REQUIRE(f.sessionPutsTo(kOtherPrivateIp) == 1);
}

TEST_CASE("wifi manager: a user connect lifts the hold a user disconnect put on reconnecting",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.store->remember(f.server);
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.manager->disconnect(f.id);
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(f.settles());

    f.manager->autoReconnectAll();

    REQUIRE(f.sessionPutsTo(kPrivateIp) == 2);
}

TEST_CASE("wifi manager: forgetting a satellite lifts the hold a user disconnect put on it",
          "[manager][disconnect]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);
    REQUIRE(f.settles());
    f.manager->disconnect(f.id);
    f.manager->forget(f.id);

    f.pair(f.server);
    f.store->remember(f.server);
    f.manager->autoReconnectAll();

    REQUIRE(f.sessionPutsTo(kPrivateIp) == 2);
}

TEST_CASE("wifi manager: a sleep and resume is not a user disconnect", "[manager][disconnect]") {
    ManagerFixture f;
    f.store->remember(f.server);
    f.failSilently();

    f.manager->prepareForSleep();
    f.manager->resumeFromSleep();

    REQUIRE(f.sessionPutsTo(kPrivateIp) == 2);
}

TEST_CASE("wifi manager: from the suspend to the resume nothing dials by itself",
          "[manager][sleep]") {
    // Windows leaves a program seconds between the notice and the sleep. A session opened then is
    // held by the satellite for a PC that is asleep, and is dead on the way back.
    ManagerFixture f;
    f.store->remember(f.server);
    f.failSilently();
    f.manager->startDiscovery();
    REQUIRE(f.sessionPutsTo(kPrivateIp) == 1);

    f.manager->prepareForSleep();
    f.manager->autoReconnectAll();
    f.effects.advance(kPastSecondBackoffMs);
    f.effects.finishScans({f.server});
    CHECK(f.sessionPutsTo(kPrivateIp) == 1);
    CHECK(f.state() == SessionState::Idle);

    f.manager->resumeFromSleep();
    CHECK(f.sessionPutsTo(kPrivateIp) == 2);
}

TEST_CASE("wifi manager: a user who connects after a suspend that came to nothing is connected",
          "[manager][sleep]") {
    ManagerFixture f;
    f.manager->prepareForSleep();
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    CHECK(f.sessionPutsTo(kPrivateIp) == 1);
}

TEST_CASE("wifi manager: a resume scans the network afresh, not on with the scan it cut off",
          "[manager][sleep][discovery]") {
    // The laptop may wake on another network.
    ManagerFixture f;
    f.manager->startDiscovery();
    f.manager->prepareForSleep();
    CHECK_FALSE(f.manager->isScanning());
    f.manager->resumeFromSleep();
    CHECK(f.effects.scansStarted() == 2);
}

// ---- A 409 with overlapping ranges re-offers the lower version at once ----

TEST_CASE("wifi manager: a user connect re-offers the satellite's version at once after a 409",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil([&f] { return f.rest->count("PUT", kSessionsPath) == 2; }));
    REQUIRE(f.settles());

    const auto puts = f.sessionPuts();
    REQUIRE(offeredVersionOf(puts[0]) == dish::proto::kProtocolVersion);
    REQUIRE(offeredVersionOf(puts[1]) == kOneBehind);
    requireOneError(f, kBusyMsg);
    CHECK(f.manager->get(f.id)->serverBusy());
}

TEST_CASE("wifi manager: a silent connect re-offers the satellite's version without a backoff",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);

    REQUIRE(pumpUntil([&f] { return f.rest->count("PUT", kSessionsPath) == 2; }));
    REQUIRE(offeredVersionOf(f.sessionPuts()[1]) == kOneBehind);
}

TEST_CASE("wifi manager: a 409 that names no lower version ends the attempt instead of looping",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath,
                   CannedAnswer{409, versionConflict(dish::proto::kProtocolVersion)});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 1);
    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.effects.pendingCalls() == 0);
    requireOneError(f, kVersionMsg);
}

TEST_CASE("wifi manager: a user disconnect while the 409 is in flight is not undone by a re-offer",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answerOnce("PUT", kSessionsPath, CannedAnswer{409, versionConflict(kOneBehind)});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.manager->disconnect(f.id);
    REQUIRE(pumpUntil([&f] { return f.rest->allAnswered(); }));

    REQUIRE(f.rest->count("PUT", kSessionsPath) == 1);
    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.events.empty());
}

// ---- A pair meets the same 409 first, and re-offers the same way ----

namespace {

std::vector<dish::test::RecordedRequest> pairPosts(const ManagerFixture& f) {
    std::vector<dish::test::RecordedRequest> posts;
    for (const auto& r : f.rest->requests()) {
        if (r.verb == "POST" && r.path == kPairPath) { posts.push_back(r); }
    }
    return posts;
}

QString fieldOf(const dish::test::RecordedRequest& post, const QString& field) {
    return QJsonDocument::fromJson(post.body).object().value(field).toString();
}

} // namespace

TEST_CASE("wifi manager: a connect with no key re-offers the satellite's version after the pair's "
          "409 and goes on at it",
          "[manager][protocol]") {
    ManagerFixture f;
    f.loseKey();
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil([&f] { return f.rest->count("PUT", kSessionsPath) == 1; }));
    REQUIRE(f.settles());

    const auto posts = pairPosts(f);
    REQUIRE(posts.size() == 2);
    REQUIRE(offeredVersionOf(posts[0]) == dish::proto::kProtocolVersion);
    REQUIRE(offeredVersionOf(posts[1]) == kOneBehind);
    REQUIRE(f.store->sharedKey(f.id).has_value());
    REQUIRE(offeredVersionOf(f.sessionPuts()[0]) == kOneBehind);
    requireOneError(f, kBusyMsg);
    CHECK(f.manager->get(f.id)->serverBusy());
}

TEST_CASE(
    "wifi manager: a PIN pair re-offers the satellite's version after a 409 with the same PIN",
    "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    REQUIRE(pumpUntil([&f] { return f.rest->count("PUT", kSessionsPath) == 1; }));
    REQUIRE(f.settles());

    const auto posts = pairPosts(f);
    REQUIRE(posts.size() == 2);
    REQUIRE(offeredVersionOf(posts[1]) == kOneBehind);
    REQUIRE(fieldOf(posts[1], QStringLiteral("pin")) == QStringLiteral("1234"));
    REQUIRE(f.pairingFailures.empty());
    REQUIRE(offeredVersionOf(f.sessionPuts()[0]) == kOneBehind);
}

TEST_CASE("wifi manager: an approval request re-offers the satellite's version after a 409 and "
          "keeps the PIN on screen",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answer("POST", kPairPath, CannedAnswer{200, R"({"ok":false,"pending":true})"});

    f.manager->requestReversePairing(f.server);
    const QString shown = f.manager->reversePairingPin();
    REQUIRE(pumpUntil([&f] {
        return f.rest->count("POST", kPairPath) == 2 && !f.manager->isPairingInFlight(f.id);
    }));

    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    REQUIRE(f.manager->reversePairingPin() == shown);
    const auto posts = pairPosts(f);
    REQUIRE(offeredVersionOf(posts[1]) == kOneBehind);
    REQUIRE(fieldOf(posts[1], QStringLiteral("clientPin")) == shown);
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: a pair's 409 that names no lower version ends the attempt instead of "
          "looping",
          "[manager][protocol]") {
    ManagerFixture f;
    f.rest->answer("POST", kPairPath,
                   CannedAnswer{409, versionConflict(dish::proto::kProtocolVersion)});

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    REQUIRE(f.settles());

    REQUIRE(f.rest->count("POST", kPairPath) == 1);
    REQUIRE(f.state() == SessionState::Idle);
    REQUIRE(f.pairingFailures == std::vector<QString>{QStringLiteral("versionMismatch")});
    requireOneError(f, kVersionMsg);
}

TEST_CASE("wifi manager: concurrent Path A + Path B v5->v4 409 replies both retry without "
          "false versionMismatch",
          "[manager][protocol]") {
    ManagerFixture f;
    // Both Path B (approval request) and Path A (PIN submit) go out concurrently at v5.
    // Both get 409 (supported = kOneBehind). The first lowers conn->offeredProtocolVersion();
    // the second must compare against its own captured v5 offer and retry at kOneBehind too.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{409, versionConflict(kOneBehind)});
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, R"({"ok":false,"pending":true})"});
    f.rest->answer("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});

    f.rest->hold();
    f.manager->requestReversePairing(f.server);
    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    REQUIRE(f.rest->count("POST", kPairPath) == 2);
    f.rest->release();

    REQUIRE(pumpUntil([&f] { return f.rest->count("PUT", kSessionsPath) == 1; }));
    f.manager->cancelReversePairing();
    REQUIRE(f.settles());

    const auto posts = pairPosts(f);
    REQUIRE(posts.size() == 4);
    CHECK(offeredVersionOf(posts[0]) == dish::proto::kProtocolVersion);
    CHECK(offeredVersionOf(posts[1]) == dish::proto::kProtocolVersion);
    CHECK(offeredVersionOf(posts[2]) == kOneBehind);
    CHECK(offeredVersionOf(posts[3]) == kOneBehind);
    CHECK(f.pairingFailures.empty());
    CHECK(offeredVersionOf(f.sessionPuts()[0]) == kOneBehind);
}

// ---- The satellite is IPv4 only ----

TEST_CASE("wifi manager: a user connect to an IPv6 satellite is refused before any request",
          "[manager][ipv6]") {
    ManagerFixture f(kIpv6Ip);

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.rest->requests().empty());
    REQUIRE(f.manager->get(f.id) == nullptr);
    requireOneError(f, kIpv6Msg.arg(kIpv6Ip));
}

TEST_CASE("wifi manager: a silent connect to a remembered IPv6 satellite is refused quietly",
          "[manager][ipv6]") {
    ManagerFixture f(kIpv6Ip);

    f.manager->connectTo(f.server, ConnectIntent::AutoReconnect);

    REQUIRE(f.rest->requests().empty());
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: pairing with an IPv6 satellite is refused before any request",
          "[manager][ipv6]") {
    ManagerFixture f(kIpv6Ip);

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));

    REQUIRE_FALSE(f.manager->isPairingInFlight(f.id));
    REQUIRE(f.pairingFailures == std::vector<QString>{QStringLiteral("unreachable")});
    requireOneError(f, kIpv6Msg.arg(kIpv6Ip));
}

TEST_CASE("wifi manager: an approval request to an IPv6 satellite is refused before any request",
          "[manager][ipv6]") {
    ManagerFixture f(kIpv6Ip);

    f.manager->requestReversePairing(f.server);

    REQUIRE_FALSE(f.manager->isPairingInFlight(f.id));
    REQUIRE(f.manager->reversePairingPhase() == ReversePairingPhase::Idle);
    requireOneError(f, kIpv6Msg.arg(kIpv6Ip));
}

// ---- The satellite is on this network ----

TEST_CASE("wifi manager: a user connect to a public address is refused before any request",
          "[manager][non-local]") {
    ManagerFixture f(kPublicIp);

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.rest->requests().empty());
    REQUIRE(f.manager->get(f.id) == nullptr);
    requireOneError(f, kNonLocalMsg.arg(kPublicIp));
}

TEST_CASE("wifi manager: a silent connect to a public address is refused quietly",
          "[manager][non-local]") {
    const ConnectIntent intent =
        GENERATE(ConnectIntent::AutoReconnect, ConnectIntent::RetryAfterDeath);
    ManagerFixture f(kPublicIp);

    f.manager->connectTo(f.server, intent);

    REQUIRE(f.rest->requests().empty());
    REQUIRE(f.events.empty());
}

TEST_CASE("wifi manager: pairing with a public address is refused before any request",
          "[manager][non-local]") {
    ManagerFixture f(kPublicIp);

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));

    REQUIRE_FALSE(f.manager->isPairingInFlight(f.id));
    REQUIRE(f.pairingFailures == std::vector<QString>{QStringLiteral("unreachable")});
    requireOneError(f, kNonLocalMsg.arg(kPublicIp));
}

// ---- What the user reads is in their language ----

TEST_CASE("wifi manager: the grant failure a user is told of reads in their language",
          "[manager][grant][i18n]") {
    if (!dish::test::catalogsBuilt()) { SKIP("built without Qt LinguistTools"); }
    const InstalledCatalog german(QStringLiteral("de_DE"));
    REQUIRE(german.loaded);
    const QString inGerman = german.lookup(kManagerContext, kWireFailedMsg);
    REQUIRE_FALSE(inGerman.isEmpty());
    ManagerFixture f;
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    requireOneError(f, inGerman);
}

TEST_CASE("wifi manager: the changed-certificate message reads in the user's language",
          "[manager][identity][i18n]") {
    if (!dish::test::catalogsBuilt()) { SKIP("built without Qt LinguistTools"); }
    const InstalledCatalog german(QStringLiteral("de_DE"));
    REQUIRE(german.loaded);
    const QString inGerman = german.lookup(kManagerContext, kIdentityChangedMsg);
    REQUIRE_FALSE(inGerman.isEmpty());
    ManagerFixture f;
    f.presentChangedCertificate();

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    REQUIRE(f.settles());
    requireOneError(f, inGerman);
}

TEST_CASE("wifi manager: the IPv6 refusal reads in the user's language", "[manager][ipv6][i18n]") {
    if (!dish::test::catalogsBuilt()) { SKIP("built without Qt LinguistTools"); }
    const InstalledCatalog german(QStringLiteral("de_DE"));
    REQUIRE(german.loaded);
    const QString inGerman = german.lookup(kManagerContext, kIpv6Msg);
    REQUIRE_FALSE(inGerman.isEmpty());
    ManagerFixture f(kIpv6Ip);

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);

    requireOneError(f, inGerman.arg(kIpv6Ip));
}

// ---- A pin with no pairing behind it ----

namespace {

const QString kLoopback = QStringLiteral("127.0.0.1");

QString fingerprintOf(const QByteArray& certDer) {
    return QString::fromStdString(
        dish::net::sha256FingerprintHex(reinterpret_cast<const std::uint8_t*>(certDer.constData()),
                                        static_cast<std::size_t>(certDer.size())));
}

// The satellite's answers: a pair gets a key, and anything else is turned away.
dish::test::HttpsAnswer grantingThePair(const dish::test::SeenRequest& r) {
    if (r.path == kPairPath) { return dish::test::HttpsAnswer{200, kPairGranted}; }
    return dish::test::HttpsAnswer{503, kShuttingDown};
}

// The manager over a real HTTPClient, dialling a satellite that answers HTTPS on loopback, so the
// manager's own pin verifier meets a real certificate.
struct TlsManagerFixture {
    dish::test::FakeHttpsListener listener;
    DiscoveredServer server = satelliteAt(kLoopback, QStringLiteral("m-tls"));
    QString id = dish::net::WifiConnection::idFor(server);
    std::shared_ptr<QSettings> settings = dish::test::makeSharedSettings();
    std::unique_ptr<dish::net::ConnectionStore> store;
    FakeWifiEffects effects;
    std::unique_ptr<dish::net::WifiConnectionManager> manager;
    std::vector<ConnectionEvent> events;

    TlsManagerFixture() {
        listener.respond = &grantingThePair;
        server.pairPort = listener.port();
        server.httpPort = listener.port();
        store = std::make_unique<dish::net::ConnectionStore>(
            std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
        manager = std::make_unique<dish::net::WifiConnectionManager>(
            store.get(), new dish::net::HTTPClient(nullptr), effects.effects(), nullptr);
        QObject::connect(manager.get(), &dish::net::WifiConnectionManager::connectionEvent,
                         manager.get(), [this](const ConnectionEvent& e) { events.push_back(e); });
    }

    // What an older install of this satellite presented, pinned for its address.
    void pinAnOlderCertificate() {
        store->facade().pins().pin(kLoopback, QString(64, QLatin1Char('0')));
    }

    QString pinnedFingerprint() const {
        return store->facade().pins().pinnedFingerprint(kLoopback).value_or(QString());
    }

    bool toldTheIdentityChanged() const {
        return std::any_of(events.begin(), events.end(), [](const ConnectionEvent& e) {
            return dish::qml::formatUserNotice(e.error) == kIdentityChangedMsg;
        });
    }
};

} // namespace

TEST_CASE("wifi manager: a satellite pinned before it ever paired, then reinstalled, pairs again",
          "[manager][identity][tls]") {
    REQUIRE(dish::test::useTestTlsBackend());
    TlsManagerFixture f;
    REQUIRE(f.listener.listening());
    f.pinAnOlderCertificate();

    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    REQUIRE(dish::test::spinUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    REQUIRE(f.store->sharedKey(f.id).has_value());
    REQUIRE(f.pinnedFingerprint() == fingerprintOf(f.listener.certDer()));
    REQUIRE_FALSE(f.toldTheIdentityChanged());
}

TEST_CASE("wifi manager: a satellite with a key on file whose certificate changed is still refused",
          "[manager][identity][tls]") {
    REQUIRE(dish::test::useTestTlsBackend());
    TlsManagerFixture f;
    REQUIRE(f.listener.listening());
    f.store->setSharedKey(QString(static_cast<int>(kPairingKeySize) * 2, QLatin1Char('1')), f.id);
    f.pinAnOlderCertificate();

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(dish::test::spinUntil(
        [&f] { return f.manager->get(f.id)->state() != SessionState::Linking; }));

    REQUIRE(f.listener.requests().empty());
    REQUIRE(f.pinnedFingerprint() == QString(64, QLatin1Char('0')));
    REQUIRE(f.toldTheIdentityChanged());
}

TEST_CASE("wifi manager: a remembered paired satellite's pin still guards its IP before any "
          "connection is instantiated",
          "[manager][identity][tls][security]") {
    REQUIRE(dish::test::useTestTlsBackend());
    TlsManagerFixture f;
    REQUIRE(f.listener.listening());
    f.store->remember(f.server);
    f.store->setSharedKey(QString(static_cast<int>(kPairingKeySize) * 2, QLatin1Char('1')), f.id);
    f.pinAnOlderCertificate();
    REQUIRE(f.manager->get(f.id) == nullptr);

    DiscoveredServer other = satelliteAt(kLoopback, QStringLiteral("m-other"));
    other.pairPort = f.listener.port();
    other.httpPort = f.listener.port();
    other.udpPort = kUdpPort + 1;
    f.manager->pairWithPin(other, QStringLiteral("1234"));
    REQUIRE(
        dish::test::spinUntil([&f, &other] { return !f.manager->isPairingInFlight(other.id()); }));

    REQUIRE(f.listener.requests().empty());
    REQUIRE(f.pinnedFingerprint() == QString(64, QLatin1Char('0')));
    REQUIRE(f.toldTheIdentityChanged());
}

TEST_CASE("wifi manager: stale capabilities reply from a prior session cannot poison a new live "
          "session",
          "[manager][capabilities][session]") {
    ManagerFixture f;
    f.effects.allowLinks();
    const QString kCapsPath = QStringLiteral("/api/server/capabilities");
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->answer("DELETE", kGrantedSessionPath, CannedAnswer{200, "{}"});
    f.rest->answerOnce("GET", kCapsPath,
                       CannedAnswer{200, R"({"backend":{"id":"vigem","supported":true,)"
                                         R"("available":false,"errorCode":"DRIVER_MISSING"}})"});
    f.rest->answerOnce("GET", kCapsPath,
                       CannedAnswer{200, R"({"backend":{"id":"vigem","supported":true,)"
                                         R"("available":true}})"});

    f.rest->hold();
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.rest->releaseFirst("PUT", kSessionsPath);
    REQUIRE(pumpUntil([&f] { return f.state() == SessionState::Live; }));
    REQUIRE(f.rest->count("GET", kCapsPath) == 1);

    // Tear down session 1 while its capabilities probe is still in flight, then open session 2.
    f.manager->disconnect(f.id);
    f.rest->releaseFirst("DELETE", kGrantedSessionPath);
    REQUIRE(f.state() == SessionState::Idle);

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.rest->releaseFirst("PUT", kSessionsPath);
    REQUIRE(pumpUntil([&f] { return f.state() == SessionState::Live; }));
    REQUIRE(f.rest->count("GET", kCapsPath) == 2);

    // Deliver session 1's stale broken capabilities reply: session 2 must ignore it.
    const long long beforeStale = f.rest->delivered();
    f.rest->releaseFirst("GET", kCapsPath);
    REQUIRE(pumpUntil([&f, beforeStale] { return f.rest->delivered() > beforeStale; }));
    CHECK(f.manager->get(f.id)->backendAvailable());
    CHECK_FALSE(f.manager->get(f.id)->capsBackendAvailable().has_value());

    // Deliver session 2's healthy capabilities reply.
    f.releaseAndDeliver();
    CHECK(f.manager->get(f.id)->backendAvailable());
    CHECK(f.manager->get(f.id)->capsBackendAvailable() == true);

    f.manager->disconnect(f.id);
    f.releaseAndDeliver();
}

TEST_CASE("wifi manager: late putController backendUnavailable after disconnect cannot poison idle "
          "or next session",
          "[manager][session][sync]") {
    ManagerFixture f;
    f.effects.allowLinks();
    const QString kCapsPath = QStringLiteral("/api/server/capabilities");
    const QString kCtrl0Path = QStringLiteral("/api/connections/conn_1/controllers/0");
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->answer("DELETE", kGrantedSessionPath, CannedAnswer{200, "{}"});
    f.rest->answer("GET", kCapsPath,
                   CannedAnswer{200, R"({"backend":{"id":"vigem","supported":true,)"
                                     R"("available":true}})"});
    f.rest->answer("PUT", kCtrl0Path,
                   CannedAnswer{200, R"({"epoch":2,"controller":{"ctrlIdx":0,)"
                                     R"("result":"backendUnavailable","appliedType":0}})"});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil([&f] { return f.state() == SessionState::Live && f.rest->allAnswered(); }));
    auto* conn = f.manager->get(f.id);
    REQUIRE(conn != nullptr);
    CHECK(conn->backendAvailable());

    // Trigger syncSlot while holding the PUT /controllers/0 reply, then disconnect before it lands.
    f.rest->hold();
    conn->attachSlot(QStringLiteral("sdl:0"), dish::proto::kControllerTypeXbox, false, false, true);
    REQUIRE(f.rest->count("PUT", kCtrl0Path) == 1);

    f.manager->disconnect(f.id);
    REQUIRE(f.state() == SessionState::Idle);
    f.releaseAndDeliver();
    CHECK(conn->state() == SessionState::Idle);
    CHECK(conn->backendAvailable());
    CHECK_FALSE(conn->capsBackendAvailable().has_value());

    // Reconnect and verify a second late putController from session 2 cannot poison session 3.
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil([&f] { return f.state() == SessionState::Live && f.rest->allAnswered(); }));
    f.rest->hold();
    conn->attachSlot(QStringLiteral("sdl:0"), dish::proto::kControllerTypePlayStation, false, false,
                     true);
    REQUIRE(f.rest->count("PUT", kCtrl0Path) == 2);

    f.manager->disconnect(f.id);
    f.rest->releaseFirst("DELETE", kGrantedSessionPath);
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    f.rest->releaseFirst("PUT", kSessionsPath);
    REQUIRE(pumpUntil([&f] { return f.state() == SessionState::Live; }));

    // Deliver the stale PUT /controllers/0 backendUnavailable from the previous session.
    const long long beforeLate = f.rest->delivered();
    f.rest->releaseFirst("PUT", kCtrl0Path);
    REQUIRE(pumpUntil([&f, beforeLate] { return f.rest->delivered() > beforeLate; }));
    CHECK(conn->backendAvailable());

    f.manager->disconnect(f.id);
    f.releaseAndDeliver();
}

namespace {

const QString kDriverProbe = QStringLiteral("/api/server/capabilities");
const QString kPadPath = QStringLiteral("/api/connections/conn_1/controllers/0");
const QByteArray kPlugged = R"({"ctrlIdx":0,"result":"ok","appliedType":0})";
const QByteArray kNoBackend = R"({"ctrlIdx":0,"result":"backendUnavailable","appliedType":0})";
const CannedAnswer kDriverReady{200, R"({"backend":{"id":"vigem","available":true}})"};
const CannedAnswer kDriverMissing{200, R"({"backend":{"id":"vigem","available":false}})"};
constexpr int kRenewedEpoch = 3;

CannedAnswer renewalWith(const QByteArray& result) {
    const QByteArray grant = R"({"connectionId":"conn_1","token":"00000002",)"
                             R"("sessionSalt":"1112131415161718","epoch":)" +
                             QByteArray::number(kRenewedEpoch) + R"(,"controllers":[)" + result +
                             "]}";
    return {200, grant};
}

void deliverOne(ManagerFixture& f, const QByteArray& verb, const QString& path) {
    const auto before = f.rest->delivered();
    f.rest->releaseFirst(verb, path);
    REQUIRE(pumpUntil([&f, before] { return f.rest->delivered() > before; }));
}

// Leave the probe on hold so a test can deliver it on either side of the renewal.
void openForRenewal(ManagerFixture& f) {
    f.effects.allowLinks();
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->answer("GET", kDriverProbe, kDriverReady);
    f.rest->hold();
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    deliverOne(f, "PUT", kSessionsPath);
    REQUIRE(f.state() == SessionState::Live);
    REQUIRE(f.rest->count("GET", kDriverProbe) == 1);
}

void attachForRenewal(ManagerFixture& f, const QByteArray& result) {
    const QByteArray response = R"({"epoch":2,"controller":)" + result + "}";
    f.rest->answerOnce("PUT", kPadPath, CannedAnswer{200, response});
    auto* const conn = f.manager->get(f.id);
    conn->attachSlot(QStringLiteral("sdl:0"), dish::proto::kControllerTypeXbox, false, false, true);
    REQUIRE(f.rest->count("PUT", kPadPath) == 1);
}

void requestRenewal(ManagerFixture& f, const CannedAnswer& answer) {
    auto* const conn = f.manager->get(f.id);
    const auto client = conn->client();
    REQUIRE(client);
    f.rest->answerOnce("PUT", kSessionsPath, answer);
    dish::net::SatelliteClientTestAccess::seedSendCounter(*client,
                                                          dish::reducer::kCounterRepushThreshold);
    dish::net::WifiConnectionTestAccess::tick(*conn);
    REQUIRE(f.rest->count("PUT", kSessionsPath) == 2);
}

} // namespace

TEST_CASE("wifi manager: renewal applies both driver failures and successful recovery",
          "[manager][rekey][backend]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    const auto* const conn = f.manager->get(f.id);
    const auto client = conn->client();

    SECTION("the renewed session loses the driver despite a healthy probe") {
        attachForRenewal(f, kPlugged);
        deliverOne(f, "PUT", kPadPath);
        REQUIRE(conn->registeredBitmap() == 1);
        requestRenewal(f, renewalWith(kNoBackend));
        f.releaseAndDeliver();
        CHECK_FALSE(conn->backendAvailable());
        CHECK(conn->registeredBitmap() == 0);
    }

    SECTION("a successful renewal clears the previous driver failure") {
        attachForRenewal(f, kNoBackend);
        deliverOne(f, "PUT", kPadPath);
        REQUIRE_FALSE(conn->backendAvailable());
        requestRenewal(f, renewalWith(kPlugged));
        f.releaseAndDeliver();
        CHECK(conn->backendAvailable());
        CHECK(conn->registeredBitmap() == 1);
    }

    CHECK(conn->client() == client);
    CHECK(conn->lastAppliedEpoch() == kRenewedEpoch);
    CHECK(f.rest->count("GET", kDriverProbe) == 2);
}

TEST_CASE("wifi manager: a controller reply from before renewal cannot replace the renewed result",
          "[manager][rekey][backend]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    const auto* const conn = f.manager->get(f.id);

    SECTION("an older failure arrives after a successful renewal") {
        attachForRenewal(f, kNoBackend);
        requestRenewal(f, renewalWith(kPlugged));
        deliverOne(f, "PUT", kSessionsPath);
        f.releaseAndDeliver();
        CHECK(conn->backendAvailable());
        CHECK(conn->registeredBitmap() == 1);
    }

    SECTION("an older success arrives after renewal reports a driver failure") {
        attachForRenewal(f, kPlugged);
        requestRenewal(f, renewalWith(kNoBackend));
        deliverOne(f, "PUT", kSessionsPath);
        f.releaseAndDeliver();
        CHECK_FALSE(conn->backendAvailable());
        CHECK(conn->registeredBitmap() == 0);
    }

    CHECK(conn->lastAppliedEpoch() == kRenewedEpoch);
}

TEST_CASE("wifi manager: only the renewed session's capabilities probe sets driver availability",
          "[manager][rekey][backend]") {
    ManagerFixture f;
    f.rest->answerOnce("GET", kDriverProbe, kDriverMissing);
    openForRenewal(f);
    const auto* const conn = f.manager->get(f.id);
    const auto client = conn->client();
    requestRenewal(f, renewalWith({}));
    deliverOne(f, "PUT", kSessionsPath);
    REQUIRE(conn->client() == client);
    REQUIRE(conn->lastAppliedEpoch() == kRenewedEpoch);
    REQUIRE(f.rest->count("GET", kDriverProbe) == 2);
    deliverOne(f, "GET", kDriverProbe);
    CHECK_FALSE(conn->capsBackendAvailable().has_value());
    CHECK(conn->backendAvailable());
    f.releaseAndDeliver();
    CHECK(conn->capsBackendAvailable() == true);
}

TEST_CASE("wifi manager: replacing a pad at the same index cannot inherit a driver refusal",
          "[manager][rekey][backend]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    auto* const conn = f.manager->get(f.id);
    const bool duringRenewal = GENERATE(false, true);
    attachForRenewal(f, kNoBackend);
    if (duringRenewal) { requestRenewal(f, renewalWith(kNoBackend)); }

    conn->detachSlot(QStringLiteral("sdl:0"));
    const QByteArray response = R"({"epoch":4,"controller":)" + kPlugged + "}";
    f.rest->answer("PUT", kPadPath, CannedAnswer{200, response});
    conn->attachSlot(QStringLiteral("sdl:1"), dish::proto::kControllerTypeXbox, false, false, true);
    REQUIRE(conn->slotIdForIndex(0) == QStringLiteral("sdl:1"));
    deliverOne(f, "PUT", duringRenewal ? kSessionsPath : kPadPath);
    CHECK(conn->backendAvailable());
    CHECK(conn->registeredBitmap() == 0);

    // The pre-renewal PUT cannot confirm this pad under the new grant.
    const int expectedPuts = duringRenewal ? 3 : 2;
    CHECK(f.rest->count("PUT", kPadPath) == expectedPuts);
    f.releaseAndDeliver();
    CHECK(conn->backendAvailable());
    CHECK(conn->registeredBitmap() == 1);
    CHECK(conn->lastAppliedEpoch() == 4);
}

TEST_CASE("wifi manager: renewal authorization failures apply only to the requesting session",
          "[manager][rekey][auth]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    requestRenewal(f, CannedAnswer{401, R"({"code":"NOT_PAIRED"})"});

    SECTION("a current refusal stops the link and drops the pairing") {
        f.releaseAndDeliver();
        CHECK(f.state() == SessionState::Stale);
        CHECK_FALSE(f.store->sharedKey(f.id).has_value());
    }

    SECTION("a refusal after disconnect cannot revoke the next connection") {
        f.manager->disconnect(f.id);
        f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
        REQUIRE(f.state() == SessionState::Linking);
        deliverOne(f, "PUT", kSessionsPath);
        CHECK(f.state() == SessionState::Linking);
        CHECK(f.store->sharedKey(f.id).has_value());
        f.releaseAndDeliver();
        CHECK(f.state() == SessionState::Live);
    }
}

TEST_CASE("wifi manager: a late rekey grant after session close is handed back, unless forgotten",
          "[manager][rekey][win36]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    const QByteArray lateGrant = R"({"connectionId":"conn_rekey_late","token":"00000002",)"
                                 R"("sessionSalt":"1112131415161718","epoch":3,"controllers":[]})";
    requestRenewal(f, CannedAnswer{200, lateGrant});

    SECTION("session closed before rekey reply lands releases the late grant") {
        f.manager->prepareForSleep();
        REQUIRE(f.state() == SessionState::Idle);
        f.releaseAndDeliver();
        CHECK(f.state() == SessionState::Idle);
        CHECK(f.rest->count("DELETE", QStringLiteral("/api/connections/conn_rekey_late")) == 1);
    }

    SECTION("forgotten satellite before rekey reply lands is not contacted") {
        f.manager->forget(f.id);
        f.releaseAndDeliver();
        CHECK(f.rest->count("DELETE", QStringLiteral("/api/connections/conn_rekey_late")) == 0);
    }
}

TEST_CASE("wifi manager: retrying a refused controller resends its unchanged descriptor",
          "[manager][binding]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    attachForRenewal(f, kNoBackend);
    deliverOne(f, "PUT", kPadPath);
    auto* const conn = f.manager->get(f.id);
    REQUIRE_FALSE(conn->sendTarget());
    REQUIRE_FALSE(conn->backendAvailable());

    const QByteArray response = R"({"epoch":3,"controller":)" + kPlugged + "}";
    f.rest->answer("PUT", kPadPath, CannedAnswer{200, response});
    const QString slot = QStringLiteral("sdl:0");
    conn->attachSlot(slot, dish::proto::kControllerTypeXbox, false, false, true);
    REQUIRE(f.rest->count("PUT", kPadPath) == 2);
    CHECK(conn->slotReports().at(0).applyResult.isEmpty());
    CHECK_FALSE(conn->sendTarget());
    f.releaseAndDeliver();
    CHECK(conn->sendTarget().has_value());
    CHECK(conn->backendAvailable());
    conn->attachSlot(slot, dish::proto::kControllerTypeXbox, false, false, true);
    CHECK(f.rest->count("PUT", kPadPath) == 2);
}

TEST_CASE("wifi manager: a type edit does not inherit confirmation from the old controller",
          "[manager][binding]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    attachForRenewal(f, kPlugged);
    deliverOne(f, "PUT", kPadPath);
    auto* const conn = f.manager->get(f.id);
    REQUIRE(conn->sendTarget().has_value());
    const QByteArray refusal = R"({"epoch":3,"controller":{"ctrlIdx":0,)"
                               R"("result":"replugFailed","appliedType":0}})";
    f.rest->answer("PUT", kPadPath, CannedAnswer{200, refusal});
    const QString slot = QStringLiteral("sdl:0");
    conn->attachSlot(slot, dish::proto::kControllerTypeDualSense, false, false, true);
    REQUIRE(f.rest->count("PUT", kPadPath) == 2);
    CHECK(conn->slotReports().at(0).applyResult.isEmpty());
    f.releaseAndDeliver();

    const auto report = conn->slotReports().at(0);
    CHECK(report.applyResult == QStringLiteral("replugFailed"));
    CHECK(report.requestedType == dish::proto::kControllerTypeDualSense);
    CHECK(report.appliedType == dish::proto::kControllerTypeXbox);
    CHECK(conn->sendTarget().has_value());
    conn->attachSlot(slot, dish::proto::kControllerTypeDualSense, false, false, true);
    CHECK(f.rest->count("PUT", kPadPath) == 3);
}

TEST_CASE("binding a controller to another PC releases its old virtual pad", "[manager][binding]") {
    ManagerFixture f;
    openForRenewal(f);
    deliverOne(f, "GET", kDriverProbe);
    dish::net::ConnectionHub hub(f.manager.get(), f.store.get());
    const QString slot = QStringLiteral("sdl:0");
    const QByteArray response = R"({"epoch":2,"controller":)" + kPlugged + "}";
    f.rest->answer("PUT", kPadPath, CannedAnswer{200, response});
    hub.bind(slot, f.id);
    deliverOne(f, "PUT", kPadPath);
    const auto* const first = f.manager->get(f.id);
    REQUIRE(first->sendTarget().has_value());
    f.manager->connectTo(f.other, ConnectIntent::UserInitiated);
    deliverOne(f, "PUT", kSessionsPath);
    hub.bind(slot, f.other.id());
    CHECK_FALSE(first->descriptorFor(slot).has_value());
    CHECK_FALSE(first->sendTarget().has_value());
    CHECK(f.rest->count("DELETE", kPadPath) == 1);
    f.releaseAndDeliver();
    CHECK(f.manager->get(f.other.id())->sendTarget().has_value());
}

TEST_CASE("wifi manager: Path B 403 pairingWindowClosed stops polling immediately and keeps Path "
          "A and Retry usable",
          "[manager][reverse][403]") {
    ManagerFixture f;
    f.rest->answerOnce("POST", kPairPath,
                       CannedAnswer{403, R"({"ok":false,"error":"pairingWindowClosed"})"});
    f.rest->answer("GET", QStringLiteral("/api/pair/status"),
                   CannedAnswer{200, R"({"status":"pending"})"});

    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    CHECK(f.manager->reversePairingPhase() == ReversePairingPhase::WindowClosed);
    CHECK(f.manager->reversePairingRemainingSec() == 0);
    // Must not pop a noisy global error toast on normal Path A dialog open.
    CHECK(f.events.empty());

    // Wait beyond one 1000 ms reverse-poll interval: zero /api/pair/status polls may fire.
    const QDeadlineTimer quiet(1150);
    while (!quiet.hasExpired()) { QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    CHECK(f.rest->count("GET", QStringLiteral("/api/pair/status")) == 0);

    // Retry (Path B) mints a fresh code and succeeds once the window is open.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, R"({"ok":false,"pending":true})"});
    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));
    CHECK(f.manager->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);

    // Path A PIN submit remains completely usable alongside/after WindowClosed.
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, kPairGranted});
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{503, kShuttingDown});
    f.manager->pairWithPin(f.server, QStringLiteral("1234"));
    REQUIRE(pumpUntil([&f] { return f.rest->count("PUT", kSessionsPath) == 1; }));
    CHECK(f.store->sharedKey(f.id).has_value());
    f.manager->cancelReversePairing();
}

TEST_CASE("wifi manager: Path B 429 rateLimited stops polling immediately and surfaces retry "
          "delay",
          "[manager][reverse][429]") {
    ManagerFixture f;
    f.rest->answerOnce(
        "POST", kPairPath,
        CannedAnswer{429, R"({"ok":false,"error":"rateLimited","retryAfterSec":30})"});
    f.rest->answer("GET", QStringLiteral("/api/pair/status"),
                   CannedAnswer{200, R"({"status":"pending"})"});

    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil([&f] { return !f.manager->isPairingInFlight(f.id); }));

    CHECK(f.manager->reversePairingPhase() == ReversePairingPhase::RateLimited);
    CHECK(f.manager->reversePairingRetryAfterSec() == 30);
    CHECK(f.manager->reversePairingRemainingSec() == 0);
    REQUIRE(f.events.size() == 1);
    CHECK(f.events.front().kind == ConnectionEventKind::Error);

    // Wait beyond one 1000 ms poll interval: zero /api/pair/status polls may fire.
    const QDeadlineTimer quiet(1150);
    while (!quiet.hasExpired()) { QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    CHECK(f.rest->count("GET", QStringLiteral("/api/pair/status")) == 0);
}

TEST_CASE("wifi manager: Path B GET /api/pair/status 403 or 429 stops polling immediately",
          "[manager][reverse][403][429]") {
    ManagerFixture f;
    f.rest->answerOnce("POST", kPairPath, CannedAnswer{200, R"({"ok":false,"pending":true})"});
    f.rest->answer("GET", QStringLiteral("/api/pair/status"),
                   CannedAnswer{403, R"({"ok":false,"error":"pairingWindowClosed"})"});

    f.manager->requestReversePairing(f.server);
    REQUIRE(pumpUntil(
        [&f] { return f.manager->reversePairingPhase() == ReversePairingPhase::WindowClosed; }));
    const long long pollsAtStop = f.rest->count("GET", QStringLiteral("/api/pair/status"));
    CHECK(pollsAtStop == 1);

    // No further polls fire after the terminal 403 status reply.
    const QDeadlineTimer quiet(1150);
    while (!quiet.hasExpired()) { QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    CHECK(f.rest->count("GET", QStringLiteral("/api/pair/status")) == pollsAtStop);
}

TEST_CASE("wifi manager: capabilities MAC address is persisted to the remembered row and survives "
          "reload",
          "[manager][wol]") {
    ManagerFixture f;
    f.effects.allowLinks();
    f.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    f.rest->answer("DELETE", kGrantedSessionPath, CannedAnswer{200, "{}"});
    f.rest->answer(
        "GET", QStringLiteral("/api/server/capabilities"),
        CannedAnswer{200, R"({"protocolVersion":6,"serverVersion":"2.9.0","maxControllers":16,)"
                          R"("macAddress":"aa-bb-cc-dd-ee-ff"})"});

    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil(
        [&f] { return f.manager->macAddressFor(f.id) == QStringLiteral("AA:BB:CC:DD:EE:FF"); }));

    // Stored on the remembered row in canonical uppercase colon form, surviving a store reload.
    const auto rows = f.store->remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].macAddress == QStringLiteral("AA:BB:CC:DD:EE:FF"));

    // Invalid / broadcast MAC values are rejected without clobbering the stored valid MAC.
    f.manager->rememberMacAddress(f.id, QStringLiteral("FF:FF:FF:FF:FF:FF"));
    f.manager->rememberMacAddress(f.id, QStringLiteral("not-a-mac"));
    CHECK(f.manager->macAddressFor(f.id) == QStringLiteral("AA:BB:CC:DD:EE:FF"));

    // Fallback to macAddresses array when scalar macAddress is absent or invalid.
    f.rest->answer(
        "GET", QStringLiteral("/api/server/capabilities"),
        CannedAnswer{200, R"({"protocolVersion":6,"serverVersion":"2.9.0","maxControllers":16,)"
                          R"("macAddress":"00:00:00:00:00:00",)"
                          R"("macAddresses":["00:00:00:00:00:00","11:22:33:44:55:66"]})"});
    f.manager->disconnect(f.id);
    f.manager->connectTo(f.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil(
        [&f] { return f.manager->macAddressFor(f.id) == QStringLiteral("11:22:33:44:55:66"); }));
    REQUIRE(f.store->remembered().size() == 1);
    CHECK(f.store->remembered()[0].macAddress == QStringLiteral("11:22:33:44:55:66"));
    f.manager->disconnect(f.id);

    // N1: macAddressFor() validates capabilities fallback through parseMacAddress() so an
    // invalid MAC in capabilities never leaks out as a WoL target.
    ManagerFixture badMac;
    badMac.effects.allowLinks();
    badMac.rest->answer("PUT", kSessionsPath, CannedAnswer{200, kGrant});
    badMac.rest->answer("DELETE", kGrantedSessionPath, CannedAnswer{200, "{}"});
    badMac.rest->answer(
        "GET", QStringLiteral("/api/server/capabilities"),
        CannedAnswer{200,
                     R"({"protocolVersion":6,"serverVersion":"2.9.0","maxControllers":16,)"
                     R"("macAddress":"not-a-valid-mac","macAddresses":["00:00:00:00:00:00"]})"});
    badMac.manager->connectTo(badMac.server, ConnectIntent::UserInitiated);
    REQUIRE(pumpUntil([&badMac] { return badMac.state() == SessionState::Live; }));
    REQUIRE(pumpUntil([&badMac] {
        const auto* c = badMac.manager->get(badMac.id);
        return c != nullptr && c->lastCapabilities().has_value();
    }));
    CHECK(badMac.manager->macAddressFor(badMac.id).isEmpty());
    badMac.manager->disconnect(badMac.id);
}
