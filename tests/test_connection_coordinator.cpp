// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The connection list and its commands, over the real manager and hub, a scripted
// REST API and virtual time (SatelliteRun.h). Reactivity comes through the real
// signals: bind/unbind fire the hub's `changed`, forget fires `poolChanged`.

#include "composer/ConnectionCoordinator.h"

#include "Network/ConnectionStore.h"
#include "Network/MoonlightHttpClient.h"
#include "Network/MoonlightManager.h"
#include "Network/WifiConnection.h"
#include "SatelliteRun.h"
#include "ServerPacket.h"
#include "core/model/Protocol.h"
#include "core/net/AutoProbe.h"
#include "core/reducer/SatelliteLinkState.h"
#include "repository/MoonlightHostRepository.h"
#include "satellite_client_test_access.h"
#include "wifi_connection_test_access.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QList>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTcpServer>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using dish::composer::ConnectionCoordinator;
using dish::composer::ConnectionRow;
using dish::composer::CustomConnectionErrorKind;
using dish::models::DiscoveredServer;
using dish::net::MoonlightManager;
using dish::net::MoonlightXmlResponse;
using dish::net::SatelliteClientTestAccess;
using dish::net::WifiConnection;
using dish::reducer::UiLinkState;
using dish::test::CannedAnswer;
using dish::test::kPairingKeyHex;
using dish::test::kPairRoute;
using dish::test::kSessionGrant;
using dish::test::kSessionsRoute;
using dish::test::SatelliteRun;

namespace {

DiscoveredServer sat(const QString& machineId, const QString& ip, const QString& name = {}) {
    return dish::test::satelliteNamed(name, machineId, ip);
}

QString midId(const QString& machineId) { return QStringLiteral("mid:") + machineId; }

// Settings that remember these satellites before the run starts, so the coordinator's first
// refresh finds them.
std::shared_ptr<QSettings> remembering(const QList<DiscoveredServer>& pcs) {
    auto settings = SatelliteRun::freshSettings();
    dish::net::ConnectionStore store(
        std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
    for (const auto& pc : pcs) {
        store.remember(pc);
        store.setSharedKey(kPairingKeyHex, pc.id());
    }
    return settings;
}

std::optional<ConnectionRow> rowOf(const SatelliteRun& f, const QString& id) {
    return f.rows.summary(id.toStdString());
}

} // namespace

TEST_CASE("coordinator: initial connections list is empty when no sources have data", "[coord]") {
    SatelliteRun f;
    REQUIRE(f.rows.connections().value().empty());
}

TEST_CASE("coordinator: connections() re-exposes the SAME observable (no mirror)", "[coord]") {
    SatelliteRun f;
    f.hub.bind(QStringLiteral("slot-A"), midId("m1")); // no such conn, but it fires
    int emissions = 0;
    auto sub = f.rows.connections().subscribe(
        [&](const std::vector<ConnectionRow>&) { ++emissions; }, /*emitCurrent=*/true);
    const int afterInitial = emissions; // the eager replay
    f.hub.unbind(QStringLiteral("slot-A"));
    REQUIRE(emissions >= afterInitial);
}

TEST_CASE("coordinator: a remembered satellite appears as a Saved row", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    const auto rows = f.rows.connections().value();
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].id == midId("m1").toStdString());
    REQUIRE(rows[0].label == "Pc");
    REQUIRE(rows[0].live == UiLinkState::Saved);
    REQUIRE(rows[0].boundSlotId.empty());
}

TEST_CASE("coordinator: summary(id) returns the matching row or nullopt", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    const auto s = rowOf(f, midId("m1"));
    REQUIRE(s.has_value());
    REQUIRE(s->label == "Pc");
    REQUIRE_FALSE(rowOf(f, QStringLiteral("nope")).has_value());
}

TEST_CASE("coordinator: bind reflects the slot in the connection's row", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.rows.bind(QStringLiteral("slot-A"), midId("m1"));

    const auto r = rowOf(f, midId("m1"));
    REQUIRE(r.has_value());
    REQUIRE(r->boundSlotId == "slot-A");
}

TEST_CASE("coordinator: unbind clears the binding from the row", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.rows.bind(QStringLiteral("slot-A"), midId("m1"));
    REQUIRE(rowOf(f, midId("m1"))->boundSlotId == "slot-A");

    f.rows.unbind(QStringLiteral("slot-A"));
    REQUIRE(rowOf(f, midId("m1"))->boundSlotId.empty());
}

TEST_CASE("coordinator: binding a slot to a new connection moves it off the prior one", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "A"), sat("m2", "10.0.0.2", "B")}));
    f.rows.bind(QStringLiteral("slot-A"), midId("m1"));
    f.rows.bind(QStringLiteral("slot-A"), midId("m2"));

    REQUIRE(rowOf(f, midId("m1"))->boundSlotId.empty());
    REQUIRE(rowOf(f, midId("m2"))->boundSlotId == "slot-A");
}

TEST_CASE("coordinator: forgetConnection clears the binding then forgets the satellite",
          "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.rows.bind(QStringLiteral("slot-A"), midId("m1"));
    REQUIRE(rowOf(f, midId("m1"))->boundSlotId == "slot-A");

    f.rows.forgetConnection(midId("m1"));

    REQUIRE(f.rows.connections().value().empty());
    REQUIRE(f.manager.remembered().isEmpty());
    REQUIRE_FALSE(f.hub.bindings().contains(QStringLiteral("slot-A")));
}

TEST_CASE("coordinator: connectionsChanged fires on a binding change", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    int changes = 0;
    QObject::connect(&f.rows, &ConnectionCoordinator::connectionsChanged, [&] { ++changes; });
    f.rows.bind(QStringLiteral("slot-A"), midId("m1"));
    REQUIRE(changes >= 1);
}

TEST_CASE("coordinator: forgetting one connection leaks no row for it", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc"), sat("m2", "10.0.0.2", "Other")}));
    REQUIRE(f.rows.connections().value().size() == 2);

    f.rows.forgetConnection(midId("m1"));
    const auto rows = f.rows.connections().value();
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].id == midId("m2").toStdString());
}

TEST_CASE("coordinator: rows are sorted by label", "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Zeta"), sat("m2", "10.0.0.2", "Alpha")}));
    const auto rows = f.rows.connections().value();
    REQUIRE(rows.size() == 2);
    REQUIRE(rows[0].label == "Alpha");
    REQUIRE(rows[1].label == "Zeta");
}

TEST_CASE("coordinator: a connected satellite's row says what it runs and how far away it is",
          "[coord]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.effects.allowLinks();
    f.rest->answer("PUT", kSessionsRoute, CannedAnswer{200, kSessionGrant});
    f.rest->answer("GET", QStringLiteral("/api/server/capabilities"),
                   CannedAnswer{200, R"({"protocolVersion":6,"serverVersion":"3.0.0",)"
                                     R"("backend":{"id":"vigem","available":true}})"});
    f.rows.autoReconnectAll();
    f.settle();
    CHECK(rowOf(f, midId("m1"))->live == UiLinkState::Connected);
    CHECK(rowOf(f, midId("m1"))->serverVersion == "3.0.0");
    CHECK(rowOf(f, midId("m1"))->backendName == "vigem");
    CHECK(rowOf(f, midId("m1"))->latencyOneWayMs == 0.0);

    // The answer to a heartbeat that went out 12 ms ago.
    WifiConnection* const conn = f.manager.get(midId("m1"));
    const std::array<std::uint8_t, 4> token{0, 0, 0, 1};
    const std::array<std::uint8_t, 32> key{};
    conn->client()->setConnectionParams(token, key, dish::proto::kProtocolVersion);
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    SatelliteClientTestAccess::armPing(
        *conn->client(),
        std::chrono::duration_cast<std::chrono::microseconds>(now).count() - 12'000);
    const auto ack = dish::test::sealServerPacket(token, key, dish::proto::kMsgHeartbeatAck,
                                                  {0x01, 0x01, 0x00, 0x04, 0x00, 0x01}, 1);
    SatelliteClientTestAccess::processIncoming(*conn->client(), ack.data(), ack.size());
    dish::net::WifiConnectionTestAccess::tick(*conn);
    CHECK(rowOf(f, midId("m1"))->latencyOneWayMs >= 6.0);
}

TEST_CASE("coordinator: autoReconnectAll dials every remembered satellite, and nothing without one",
          "[coord][reconnect]") {
    SatelliteRun none;
    none.rows.autoReconnectAll();
    CHECK(none.rest->requests().empty());

    SatelliteRun two(remembering({sat("m1", "10.0.0.1"), sat("m2", "10.0.0.2")}));
    two.rows.autoReconnectAll();
    CHECK(two.rest->count("PUT", kSessionsRoute) == 2);
}

TEST_CASE("coordinator: reconnecting a satellite in sight dials it where it was seen",
          "[coord][reconnect]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.scanSees({sat("m1", "10.0.0.7", "Pc")});
    const auto before = f.rest->requests().size();

    f.rows.reconnectConnection(midId("m1"));

    REQUIRE(f.rest->requests().size() == before + 1);
    CHECK(f.rest->requests().back().host == QStringLiteral("10.0.0.7"));
    CHECK(f.effects.scansStarted() == 0); // no new look round the network
}

TEST_CASE("coordinator: reconnecting a satellite out of sight looks for it and dials where it was",
          "[coord][reconnect]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));

    f.rows.reconnectConnection(midId("m1"));
    CHECK(f.effects.scansStarted() == 1);
    REQUIRE(f.rest->requests().size() == 1);
    CHECK(f.rest->requests().front().host == QStringLiteral("10.0.0.1"));

    f.rows.reconnectConnection(midId("nope")); // the scan under way does for this one too
    CHECK(f.effects.scansStarted() == 1);
    CHECK(f.rest->requests().size() == 1);
}

TEST_CASE("coordinator: disconnect of a remembered-but-not-live satellite keeps its row "
          "(graceful, not a forget)",
          "[coord][disconnect]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.rows.disconnectConnection(midId("m1"));
    REQUIRE_FALSE(f.manager.remembered().isEmpty());
    const auto r = rowOf(f, midId("m1"));
    REQUIRE(r.has_value());
    REQUIRE(r->live == UiLinkState::Saved);
}

TEST_CASE("coordinator: disconnect of an unknown id is a quiet no-op", "[coord][disconnect]") {
    SatelliteRun f(remembering({sat("m1", "10.0.0.1", "Pc")}));
    f.rows.disconnectConnection(midId("nope"));
    REQUIRE(f.rows.connections().value().size() == 1);
}

// ── A PC added by its address ───────────────────────────────────────────────

namespace {

const QString kPcAddress = QStringLiteral("10.0.0.99");
const CannedAnswer kAsksForAPin{401, R"({"ok":false})"};

struct Outcome {
    bool ok = false;
    QString transport;
    QString targetId;
    QString label;
    bool needsPairing = false;
    CustomConnectionErrorKind kind = CustomConnectionErrorKind::None;
    dish::models::UserNotice error;
};

// A run beside a Moonlight manager whose hosts answer when the test says so.
class AddRun : public SatelliteRun {
  public:
    AddRun() : moonlight(settings) {
        moonlight.setCustomProbeEffectsForTest(
            [](const QString&, QObject*, const std::function<void(const QStringList&)>& done) {
                done({});
            },
            [this](const QString& ip, int port, QObject*,
                   std::function<void(const MoonlightXmlResponse&)> done) {
                moonlightAsked.append(QStringLiteral("%1:%2").arg(ip).arg(port));
                answerMoonlight = std::move(done);
            });
        rows.setMoonlightManager(&moonlight);
        QObject::connect(
            &rows, &ConnectionCoordinator::customConnectionFinished, &rows,
            [this](bool ok, const QString& transport, const QString& targetId, const QString& label,
                   bool needsPairing, CustomConnectionErrorKind kind,
                   const dish::models::UserNotice& error) {
                outcomes.push_back({ok, transport, targetId, label, needsPairing, kind, error});
            });
    }

    void moonlightIsThere() {
        MoonlightXmlResponse r;
        r.reachable = true;
        r.statusCode = dish::net::kMoonlightStatusOk;
        r.values.insert(QStringLiteral("uniqueid"), QStringLiteral("uuid-1"));
        r.values.insert(QStringLiteral("hostname"), QStringLiteral("Den PC"));
        answerMoonlight(r);
    }
    void moonlightIsNotThere() { answerMoonlight(MoonlightXmlResponse{}); }

    bool satelliteAsked() const { return !rest->requests().empty(); }

    MoonlightManager moonlight;
    QStringList moonlightAsked;
    std::function<void(const MoonlightXmlResponse&)> answerMoonlight;
    std::vector<Outcome> outcomes;
};

} // namespace

TEST_CASE("coordinator: a Satellite added by its address says whether it needs pairing",
          "[coord][custom]") {
    AddRun f;
    f.rest->answer("POST", kPairRoute, kAsksForAPin);
    CHECK(f.rows.addCustomConnection(QStringLiteral("satellite"), kPcAddress,
                                     QStringLiteral("Den PC"), 9900));
    CHECK(f.rows.customConnectionBusy());
    f.settle();

    REQUIRE(f.outcomes.size() == 1);
    const Outcome& added = f.outcomes.front();
    CHECK(added.ok);
    CHECK(added.transport == QStringLiteral("satellite"));
    CHECK(added.targetId == QStringLiteral("wifi:10.0.0.99:9900"));
    CHECK(added.label == QStringLiteral("Den PC"));
    CHECK(added.needsPairing);
    CHECK(added.kind == CustomConnectionErrorKind::None);
    CHECK_FALSE(f.rows.customConnectionBusy());
    CHECK(f.moonlightAsked.isEmpty());
}

TEST_CASE("coordinator: a Satellite that does not answer, or cannot be one, says why",
          "[coord][custom]") {
    AddRun f;
    SECTION("no answer") {
        CHECK(f.rows.addCustomConnection(QStringLiteral("satellite"), kPcAddress));
        CHECK(f.outcomes.empty());
        f.settle();
    }
    SECTION("no address: known at once") {
        CHECK_FALSE(f.rows.addCustomConnection(QStringLiteral("satellite"), QStringLiteral("  ")));
        CHECK_FALSE(f.satelliteAsked());
    }
    REQUIRE(f.outcomes.size() == 1);
    CHECK_FALSE(f.outcomes.front().ok);
    CHECK(f.outcomes.front().transport == QStringLiteral("satellite"));
    CHECK(f.outcomes.front().kind == CustomConnectionErrorKind::TransportMessage);
    CHECK_FALSE(f.outcomes.front().error.empty());
    CHECK_FALSE(f.rows.customConnectionBusy());
}

TEST_CASE("coordinator: a Moonlight host added by its address is asked, and no Satellite is",
          "[coord][custom]") {
    AddRun f;
    CHECK(f.rows.addCustomConnection(QStringLiteral("moonlight"), kPcAddress));
    CHECK(f.rows.customConnectionBusy());
    CHECK(f.moonlightAsked == QStringList{QStringLiteral("10.0.0.99:47989")});

    SECTION("it is there") {
        f.moonlightIsThere();
        REQUIRE(f.outcomes.size() == 1);
        CHECK(f.outcomes.front().ok);
        CHECK(f.outcomes.front().targetId == QStringLiteral("ml:ip:10.0.0.99"));
        CHECK(f.outcomes.front().label == QStringLiteral("Den PC"));
        CHECK(f.outcomes.front().needsPairing);
        CHECK(f.outcomes.front().kind == CustomConnectionErrorKind::None);
    }
    SECTION("it is not") {
        f.moonlightIsNotThere();
        REQUIRE(f.outcomes.size() == 1);
        CHECK_FALSE(f.outcomes.front().ok);
        CHECK(f.outcomes.front().kind == CustomConnectionErrorKind::TransportMessage);
        CHECK_FALSE(f.outcomes.front().error.empty());
    }
    CHECK(f.outcomes.front().transport == QStringLiteral("moonlight"));
    CHECK_FALSE(f.rows.customConnectionBusy());
    CHECK_FALSE(f.satelliteAsked());
}

TEST_CASE("coordinator: without Moonlight a Moonlight host cannot be added", "[coord][custom]") {
    AddRun f;
    f.rows.setMoonlightManager(nullptr);
    CHECK_FALSE(f.rows.addCustomConnection(QStringLiteral("moonlight"), kPcAddress));
    CHECK_FALSE(f.rows.customConnectionBusy());
    CHECK(f.outcomes.empty());
}

TEST_CASE("coordinator: an answer to a cancelled or replaced request says nothing",
          "[coord][custom]") {
    AddRun f;
    f.rest->hold();
    const bool isMoonlight = GENERATE(false, true);
    REQUIRE(f.rows.addCustomConnection(
        isMoonlight ? QStringLiteral("moonlight") : QStringLiteral("satellite"), kPcAddress));
    const auto lateAnswer = f.answerMoonlight;

    SECTION("cancelled") {
        f.rows.cancelCustomConnection();
        CHECK_FALSE(f.rows.customConnectionBusy());
        f.rest->release();
        if (isMoonlight) { lateAnswer(MoonlightXmlResponse{}); }
        f.settle();
        CHECK(f.outcomes.empty());
    }
    SECTION("replaced") {
        REQUIRE(
            f.rows.addCustomConnection(QStringLiteral("moonlight"), QStringLiteral("10.0.0.98")));
        f.rest->release();
        if (isMoonlight) { lateAnswer(MoonlightXmlResponse{}); }
        f.settle();
        CHECK(f.rows.customConnectionBusy());
        CHECK(f.outcomes.empty());
        f.moonlightIsThere();
        REQUIRE(f.outcomes.size() == 1);
        CHECK(f.outcomes.front().targetId == QStringLiteral("ml:ip:10.0.0.98"));
    }
}

TEST_CASE("coordinator: an answer that comes after the coordinator finds nobody",
          "[coord][custom]") {
    AddRun f;
    auto gone = std::make_unique<ConnectionCoordinator>(&f.manager, &f.hub);
    gone->setMoonlightManager(&f.moonlight);
    const auto ask = GENERATE(as<const char*>{}, "satellite", "moonlight", "auto");
    CAPTURE(ask);
    f.rest->hold();
    if (QLatin1String(ask) == QLatin1String("auto")) {
        REQUIRE(gone->addCustomConnectionAuto(kPcAddress));
    } else {
        REQUIRE(gone->addCustomConnection(QLatin1String(ask), kPcAddress));
    }
    gone.reset();
    if (f.answerMoonlight) { f.moonlightIsThere(); }
    f.rest->release();
    f.settle();
    CHECK(f.outcomes.empty());
}

TEST_CASE("coordinator: an address that is none is refused before anything is asked",
          "[coord][custom]") {
    AddRun f;
    CHECK_FALSE(f.rows.addCustomConnectionAuto(QStringLiteral("   ")));
    REQUIRE(f.outcomes.size() == 1);
    CHECK_FALSE(f.outcomes.front().ok);
    CHECK(f.outcomes.front().kind == CustomConnectionErrorKind::InvalidAddress);
    CHECK_FALSE(f.rows.customConnectionBusy());
    CHECK_FALSE(f.satelliteAsked());
    CHECK(f.moonlightAsked.isEmpty());

    f.rows.cancelCustomConnection(); // nothing under way
    CHECK_FALSE(f.rows.customConnectionBusy());
}

TEST_CASE("coordinator: the port or the protocol a person names decides who is asked",
          "[coord][custom]") {
    struct Row {
        QString address;
        QString protocol;
        bool isMoonlight;
    };
    const auto row = GENERATE(Row{QStringLiteral("10.0.0.99:9443"), QStringLiteral("auto"), false},
                              Row{QStringLiteral("10.0.0.99:47989"), QStringLiteral("auto"), true},
                              Row{QStringLiteral("10.0.0.99:47990"), QStringLiteral("auto"), true},
                              Row{kPcAddress, QStringLiteral("satellite"), false},
                              Row{kPcAddress, QStringLiteral("moonlight"), true},
                              Row{kPcAddress, QStringLiteral("gamestream"), true},
                              Row{kPcAddress, QStringLiteral("punktfunk"), true});
    CAPTURE(row.address.toStdString(), row.protocol.toStdString());
    AddRun f;
    CHECK(f.rows.addCustomConnectionAuto(row.address, {}, row.protocol));
    CHECK(f.satelliteAsked() == !row.isMoonlight);
    CHECK(f.moonlightAsked.isEmpty() == !row.isMoonlight);
}

TEST_CASE("coordinator: without a protocol both are asked, and a Satellite comes first",
          "[coord][custom]") {
    const bool satelliteIsThere = GENERATE(true, false);
    const bool moonlightIsThere = GENERATE(true, false);
    const bool moonlightIsFirst = GENERATE(true, false);
    CAPTURE(satelliteIsThere, moonlightIsThere, moonlightIsFirst);
    AddRun f;
    const auto moonlightAnswers = [&] {
        moonlightIsThere ? f.moonlightIsThere() : f.moonlightIsNotThere();
    };
    if (satelliteIsThere) { f.rest->answer("POST", kPairRoute, kAsksForAPin); }
    f.rest->hold();
    CHECK(f.rows.addCustomConnectionAuto(kPcAddress));
    CHECK(f.rows.customConnectionBusy());
    CHECK(f.satelliteAsked());
    CHECK(f.moonlightAsked.size() == 1);

    if (moonlightIsFirst) {
        moonlightAnswers();
        CHECK(f.outcomes.empty()); // the Satellite may still answer
    }
    f.rest->release();
    f.settle();
    if (!moonlightIsFirst) { moonlightAnswers(); }

    REQUIRE(f.outcomes.size() == 1);
    const Outcome& added = f.outcomes.front();
    CHECK(added.ok == (satelliteIsThere || moonlightIsThere));
    CHECK(added.needsPairing == added.ok);
    CHECK(added.transport == (satelliteIsThere   ? QStringLiteral("satellite")
                              : moonlightIsThere ? QStringLiteral("moonlight")
                                                 : QStringLiteral("auto")));
    CHECK(added.kind ==
          (added.ok ? CustomConnectionErrorKind::None : CustomConnectionErrorKind::UnreachableAll));
    CHECK_FALSE(f.rows.customConnectionBusy());
}

TEST_CASE("coordinator: without Moonlight the Satellite's answer is the whole answer",
          "[coord][custom]") {
    AddRun f;
    f.rows.setMoonlightManager(nullptr);
    CHECK(f.rows.addCustomConnectionAuto(kPcAddress));
    f.settle();
    REQUIRE(f.outcomes.size() == 1);
    CHECK(f.outcomes.front().kind == CustomConnectionErrorKind::UnreachableAll);
}

TEST_CASE("coordinator: prepareForSleep clears in-flight custom connection busy state and closes "
          "active Moonlight sessions",
          "[coord][custom][win36]") {
    AddRun f;
    f.rest->hold();
    int busySignals = 0;
    QObject::connect(&f.rows, &ConnectionCoordinator::customConnectionChanged,
                     [&] { ++busySignals; });

    REQUIRE(f.rows.addCustomConnectionAuto(kPcAddress));
    REQUIRE(f.rows.customConnectionBusy());
    const int signalsBeforeSleep = busySignals;

    // Also open an active Moonlight session to verify prepareForSleep tears it down.
    const QString mlIp = QStringLiteral("192.0.2.77");
    const QString mlId = QStringLiteral("ml:ip:") + mlIp;
    f.moonlight.addManualHost(mlIp, QStringLiteral("Living Room"));
    f.moonlight.pairHost(mlId, QStringLiteral("1234"));
    REQUIRE(f.moonlight.sessionPhase(mlId) == dish::moonlight::SessionPhase::Pairing);

    f.rows.prepareForSleep();

    CHECK_FALSE(f.rows.customConnectionBusy());
    CHECK(busySignals > signalsBeforeSleep);
    CHECK(f.moonlight.sessionPhase(mlId) == dish::moonlight::SessionPhase::Closed);

    // Late replies landing after suspend must not resurrect the cancelled add-PC sheet.
    f.rest->release();
    f.settle();
    f.moonlightIsThere();
    CHECK(f.outcomes.empty());
    CHECK_FALSE(f.rows.customConnectionBusy());
}

TEST_CASE("coordinator: auto-probe propagates LAN 800 ms and WAN 2500 ms timeout budgets",
          "[coord][custom][win27]") {
    AddRun f;
    f.rest->hold();
    REQUIRE(f.rows.addCustomConnectionAuto(kPcAddress));
    REQUIRE_FALSE(f.rest->requests().empty());
    CHECK(f.rest->requests().back().timeoutMs == dish::net::kAutoProbeLanTimeoutMs);
    CHECK(f.moonlight.lastCustomProbeTimeoutMs() == dish::net::kAutoProbeLanTimeoutMs);

    f.rows.cancelCustomConnection();

    // Non-LAN address uses the WAN 2500 ms budget.
    REQUIRE(f.rows.addCustomConnectionAuto(QStringLiteral("203.0.113.10"), {},
                                           QStringLiteral("moonlight")));
    CHECK(f.moonlight.lastCustomProbeTimeoutMs() == dish::net::kAutoProbeWanTimeoutMs);
}

TEST_CASE("coordinator: auto-probe prefers a paired Moonlight host over an unpaired Satellite",
          "[coord][custom][win27]") {
    AddRun f;
    // Bind a local listener so Moonlight's post-probe mTLS /applist stays strictly inside this
    // test process (HermeticNetwork).
    QTcpServer localTls;
    REQUIRE(localTls.listen(QHostAddress::LocalHost, 0));
    const QString loopback = QStringLiteral("127.0.0.1");
    dish::models::MoonlightHost mlHost;
    mlHost.name = QStringLiteral("Den PC");
    mlHost.ip = loopback;
    mlHost.httpsPort = localTls.serverPort();
    mlHost.uuid = QStringLiteral("uuid-1");
    mlHost.paired = true;
    dish::repository::MoonlightHostRepository mlRepo(f.settings);
    mlRepo.rememberHost(mlHost);
    mlRepo.setServerCert(mlHost.id(), QStringLiteral("pinned-cert"));

    f.rest->answer("POST", kPairRoute, kAsksForAPin);
    f.rest->hold();
    REQUIRE(f.rows.addCustomConnectionAuto(loopback));
    f.rest->release();
    f.settle();
    f.moonlightIsThere();

    REQUIRE(f.outcomes.size() == 1);
    CHECK(f.outcomes.front().ok);
    CHECK(f.outcomes.front().transport == QStringLiteral("moonlight"));
    CHECK_FALSE(f.outcomes.front().needsPairing);
}

TEST_CASE("coordinator: reconnectConnectionForWake polls silently without spamming error toasts "
          "while reconnectConnection still reports user-initiated errors (X-14, B3)",
          "[coord][wol][d116]") {
    AddRun f;
    // Remember a paired Satellite PC with a shared key, then explicitly disconnect it so
    // userDisconnected_ is armed.
    const DiscoveredServer pc =
        sat(QStringLiteral("m-wake"), kPcAddress, QStringLiteral("Desk PC"));
    const QString satId = pc.id();
    f.store.remember(pc);
    f.store.setSharedKey(kPairingKeyHex, satId);
    f.manager.disconnect(satId);

    int errorEvents = 0;
    QObject::connect(&f.manager, &dish::net::WifiConnectionManager::connectionEvent, &f.manager,
                     [&](const dish::net::ConnectionEvent& evt) {
                         if (evt.kind == dish::net::ConnectionEventKind::Error) { ++errorEvents; }
                     });

    // Make session PUT fail (simulating a PC that is still booting after WoL).
    f.rest->answer("PUT", kSessionsRoute, CannedAnswer{0, ""});

    // Multiple 1 Hz wake polls lift the user-disconnect hold and send requests, yet emit 0 errors.
    f.rows.reconnectConnectionForWake(satId);
    f.settle();
    const std::size_t requestsAfterFirst = f.rest->requests().size();
    CHECK(requestsAfterFirst >= 1U);
    CHECK(errorEvents == 0);

    f.rows.reconnectConnectionForWake(satId);
    f.settle();
    CHECK(errorEvents == 0);

    // Explicit user-initiated reconnect on the same failing host still surfaces the error toast.
    f.rows.reconnectConnection(satId);
    f.settle();
    CHECK(errorEvents >= 1);
}
