// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// How a PC stands with this device, from what it answered to what every screen
// says: refused, simply away, or never paired. The rule itself is
// core/reducer/SatelliteLinkState's (test_satellite_link_state.cpp).

#include "core/reducer/SatelliteLinkState.h"

#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/HTTPClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "QSettingsFixture.h"
#include "RecordingHttpServer.h"
#include "ServerPacket.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/ConnectionsComposer.h"
#include "core/model/Protocol.h"
#include "qml/CapabilityMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllerCardMaps.h"
#include "satellite_client_test_access.h"
#include "wifi_connection_test_access.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QList>
#include <QSettings>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <array>
#include <cstdint>
#include <memory>
#include <utility>

namespace {

using dish::net::ConnectIntent;
using dish::net::SessionState;
using dish::net::WifiConnection;
using dish::reducer::SatelliteTrust;
using dish::reducer::UiLinkState;
using dish::test::CannedAnswer;
using dish::test::FakeSatelliteRest;
using dish::test::spinUntilReady;

const QString kSessions = QStringLiteral("/api/connections");
const QString kPair = QStringLiteral("/api/pair");
const QByteArray kGrant = R"({"connectionId":"conn_1","token":"00000001",)"
                          R"("sessionSalt":"0102030405060708","epoch":1})";
const QString kKey(64, QLatin1Char('1'));

dish::models::DiscoveredServer studyPc() {
    dish::models::DiscoveredServer pc;
    pc.machineId = QStringLiteral("m1");
    pc.name = QStringLiteral("Study PC");
    pc.ip = QStringLiteral("192.168.1.20");
    return pc;
}

// One run of Dish as far as its PCs go, on settings the run before may have left.
class Run {
  public:
    explicit Run(std::shared_ptr<QSettings> kept)
        : pc(studyPc()), id(pc.id()), settings(std::move(kept)),
          store(std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat)),
          rest(new FakeSatelliteRest),
          manager(&store, new dish::net::HTTPClient(rest, nullptr), effects.effects(), nullptr),
          hub(&manager, &store), rows(&manager, &hub), lists(ports()) {}

    // What both readings of the link say, the rows' and the bindings'.
    UiLinkState link() const {
        const auto bindings = hub.summary(id);
        const auto screen = rows.connections().value();
        REQUIRE(bindings.has_value());
        REQUIRE(screen.size() == 1);
        CHECK(bindings->live == screen.front().live);
        return screen.front().live;
    }
    bool isSaved() const { return !lists.savedConnectionCards(false).isEmpty(); }
    bool isInFound() const { return !lists.discoveredServers().isEmpty(); }

    void scanSees(const QList<dish::models::DiscoveredServer>& found) {
        manager.startDiscovery();
        effects.finishScans(found);
        settle();
    }
    // The periodic reconnect, a scan that found the PC and a retry that fell due.
    void letBackgroundTry() {
        manager.autoReconnectAll();
        manager.connectTo(pc, ConnectIntent::AutoReconnect);
        manager.connectTo(pc, ConnectIntent::RetryAfterDeath);
        settle();
    }
    void settle() {
        REQUIRE(spinUntilReady([this] { return rest->allAnswered(); }));
    }

    const dish::models::DiscoveredServer pc;
    const QString id;
    const std::shared_ptr<QSettings> settings; // the last owner removes the file
    dish::net::ConnectionStore store;
    dish::test::FakeWifiEffects effects;
    FakeSatelliteRest* rest; // the manager's HTTP client owns it
    dish::net::WifiConnectionManager manager;
    dish::net::ConnectionHub hub;
    dish::composer::ConnectionCoordinator rows;
    dish::qml::ConnectionsViewModel lists;

  private:
    dish::qml::ConnectionsPorts ports() {
        dish::qml::ConnectionsPorts p;
        p.connections = &rows;
        p.wifi = &manager;
        return p;
    }
};

// Settings that remember the PC, with its key or without.
std::shared_ptr<QSettings> settingsThatRemember(bool withKey) {
    dish::test::ensureApp();
    auto settings = dish::test::makeSharedSettings();
    dish::net::ConnectionStore store(
        std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
    store.remember(studyPc());
    if (withKey) { store.setSharedKey(kKey, studyPc().id()); }
    return settings;
}

// The PC ends the live session and says why.
void closeFromThePc(Run& dish, std::uint8_t reason) {
    dish.effects.allowLinks();
    dish.rest->answer("PUT", kSessions, CannedAnswer{200, kGrant});
    dish.manager.connectTo(dish.pc, ConnectIntent::UserInitiated);
    dish.settle();
    WifiConnection* const conn = dish.manager.get(dish.id);
    REQUIRE(conn->state() == SessionState::Live);
    const std::array<std::uint8_t, 4> token{0, 0, 0, 1};
    const std::array<std::uint8_t, 32> key{};
    conn->client()->setConnectionParams(token, key, dish::proto::kProtocolVersion);
    const auto notice =
        dish::test::sealServerPacket(token, key, dish::proto::kMsgSessionClose, {reason}, 1);
    dish::net::SatelliteClientTestAccess::processIncoming(*conn->client(), notice.data(),
                                                          notice.size());
    dish::net::WifiConnectionTestAccess::tick(*conn);
}

dish::composer::ConnectionRow rowWith(UiLinkState live) {
    dish::composer::ConnectionRow row;
    row.id = "mid:m1";
    row.live = live;
    return row;
}

} // namespace

TEST_CASE("trust: a paired PC that is switched off is offline, and still paired", "[trust]") {
    const auto failure =
        GENERATE(dish::reducer::TransportFailure::TimedOut, dish::reducer::TransportFailure::None);
    Run dish(settingsThatRemember(true));
    dish.rest->answer("PUT", kSessions,
                      failure == dish::reducer::TransportFailure::None
                          ? CannedAnswer{503, R"({"code":"SHUTTING_DOWN"})"}
                          : CannedAnswer{0, {}, failure});
    dish.manager.autoReconnectAll();
    dish.settle();

    CHECK(dish.manager.get(dish.id)->state() == SessionState::Stale); // the retry has it now
    CHECK(dish.link() == UiLinkState::Saved);
    CHECK(dish.manager.trust(dish.id) == SatelliteTrust::Paired);
    CHECK(dish.isSaved());

    dish.scanSees({dish.pc});
    CHECK(dish.link() == UiLinkState::Ready);
    CHECK_FALSE(dish.isInFound());
}

TEST_CASE("trust: a PC that refuses the key needs pairing, now and after a restart", "[trust]") {
    const auto settings = settingsThatRemember(true);
    {
        Run dish(settings);
        dish.rest->answer("PUT", kSessions, CannedAnswer{401, R"({"code":"NOT_PAIRED"})"});
        dish.manager.autoReconnectAll();
        dish.settle();
        CHECK(dish.link() == UiLinkState::Stale);
        CHECK_FALSE(dish.store.sharedKey(dish.id).has_value());
    }
    Run next(settings);
    CHECK(next.manager.trust(next.id) == SatelliteTrust::Refused);
    CHECK(next.link() == UiLinkState::Stale);
    CHECK(next.isSaved());
    next.scanSees({next.pc});
    CHECK(next.link() == UiLinkState::Stale);
    CHECK_FALSE(next.isInFound());
}

TEST_CASE("trust: a new pairing ends a refusal, and so does a Forget", "[trust]") {
    Run dish(settingsThatRemember(true));
    dish.store.refuseKey(dish.id);
    REQUIRE(dish.manager.trust(dish.id) == SatelliteTrust::Refused);

    SECTION("a new pairing") {
        dish.rest->answer("POST", kPair,
                          CannedAnswer{200, R"({"ok":true,"sharedKey":")" + kKey.toUtf8() + "\"}"});
        dish.manager.pairWithPin(dish.pc, QStringLiteral("1234"));
        REQUIRE(spinUntilReady([&dish] { return !dish.manager.isPairingInFlight(dish.id); }));
        dish.settle();
        CHECK(dish.manager.trust(dish.id) == SatelliteTrust::Paired);
    }
    SECTION("a Forget") {
        dish.manager.forget(dish.id);
        CHECK(dish.manager.trust(dish.id) == SatelliteTrust::NotPaired);
    }
}

TEST_CASE("trust: a remembered PC without a key was never refused", "[trust]") {
    Run dish(settingsThatRemember(false));
    CHECK(dish.manager.trust(dish.id) == SatelliteTrust::NotPaired);
    CHECK(dish.link() == UiLinkState::Saved);
    CHECK(dish.isSaved());

    // There, it is one of the PCs that are found, once, with the others.
    dish.scanSees({dish.pc});
    CHECK(dish.link() == UiLinkState::Found);
    CHECK(dish.isInFound());
    CHECK_FALSE(dish.isSaved());
    CHECK(dish.lists.connectionModel()->count() == 0);

    dish.scanSees({});
    dish.scanSees({});
    CHECK(dish.link() == UiLinkState::Saved);
    CHECK_FALSE(dish.isInFound());
    CHECK(dish.isSaved());
}

TEST_CASE("trust: Dish pairs with nothing by itself", "[trust]") {
    const bool isRefused = GENERATE(false, true);
    Run dish(settingsThatRemember(false));
    if (isRefused) { dish.store.refuseKey(dish.id); }
    dish.letBackgroundTry();
    CHECK(dish.rest->requests().empty());

    dish.manager.connectTo(dish.pc, ConnectIntent::UserInitiated);
    CHECK(dish.rest->count("POST", kPair) == 1);
}

TEST_CASE("trust: how a PC ends a session decides what comes next", "[trust]") {
    Run dish(settingsThatRemember(true));
    SECTION("unpaired: the key is gone, and only a pairing helps") {
        closeFromThePc(dish, dish::proto::kCloseReasonUnpaired);
        CHECK(dish.link() == UiLinkState::Stale);
        CHECK(dish.effects.pendingCalls() == 0);
    }
    SECTION("disconnected on the PC: the pairing stands, and Dish stays away") {
        closeFromThePc(dish, dish::proto::kCloseReasonKicked);
        CHECK(dish.link() == UiLinkState::Saved);
        CHECK(dish.manager.trust(dish.id) == SatelliteTrust::Paired);
        CHECK(dish.effects.pendingCalls() == 0);
    }
    SECTION("replaced by a newer session: the same") {
        closeFromThePc(dish, dish::proto::kCloseReasonReplaced);
        CHECK(dish.manager.trust(dish.id) == SatelliteTrust::Paired);
        CHECK(dish.effects.pendingCalls() == 0);
    }
    SECTION("shutting down: Dish tries again") {
        closeFromThePc(dish, dish::proto::kCloseReasonShutdown);
        CHECK(dish.link() == UiLinkState::Saved);
        CHECK(dish.manager.trust(dish.id) == SatelliteTrust::Paired);
        CHECK(dish.effects.pendingCalls() == 1);
    }
}

TEST_CASE("trust: the header asks for attention for a bound PC that is lost, and for no other",
          "[trust]") {
    const auto tokenFor = [](bool isBound, bool isRetrying, const char* linkState) {
        QVariantMap pc;
        pc[QStringLiteral("linkState")] = QString::fromLatin1(linkState);
        pc[QStringLiteral("retrying")] = isRetrying;
        if (isBound) {
            pc[QStringLiteral("boundControllers")] = QVariantList{QStringLiteral("sdl:0")};
        }
        return dish::qml::buildSessionHeaderSummary({pc}, 0, false, {})
            .value(QStringLiteral("stateToken"))
            .toString();
    };
    CHECK(tokenFor(true, true, "saved") == QStringLiteral("error"));
    CHECK(tokenFor(true, false, "stale") == QStringLiteral("error"));
    CHECK(tokenFor(true, false, "saved") == QStringLiteral("idle")); // the person disconnected it
    CHECK(tokenFor(false, true, "saved") == QStringLiteral("idle"));
}

TEST_CASE("trust: a binding asks for a pairing only where one can be made", "[trust]") {
    const auto statusFor = [](UiLinkState live) {
        const auto row = rowWith(live);
        dish::qml::BindingCardInput card;
        card.satRow = &row;
        const QVariantMap out = dish::qml::buildBindingCard(card);
        return out.value(QStringLiteral("statusKey")).toString() + QLatin1Char('/') +
               out.value(QStringLiteral("fixToken")).toString();
    };
    CHECK(statusFor(UiLinkState::Stale) == QStringLiteral("needsPairing/pair"));
    CHECK(statusFor(UiLinkState::Found) == QStringLiteral("needsPairing/pair"));
    CHECK(statusFor(UiLinkState::Saved) == QStringLiteral("waitingPc/"));
    CHECK(statusFor(UiLinkState::Ready) == QStringLiteral("waitingPc/"));

    const auto isPairedAsDestination = [](UiLinkState live) {
        dish::qml::SatelliteDestinationInput in;
        in.row = rowWith(live);
        return dish::qml::buildSatelliteDestinationCandidate(in)
            .value(QStringLiteral("paired"))
            .toBool();
    };
    CHECK_FALSE(isPairedAsDestination(UiLinkState::Stale));
    CHECK_FALSE(isPairedAsDestination(UiLinkState::Found));
    CHECK(isPairedAsDestination(UiLinkState::Ready));
    CHECK(isPairedAsDestination(UiLinkState::Saved)); // away: offline is what to say first
}
