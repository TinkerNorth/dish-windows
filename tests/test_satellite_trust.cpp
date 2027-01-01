// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// How a PC stands with this device, from what it answered to what every screen
// says: refused, simply away, or never paired. The rule itself is
// core/reducer/SatelliteLinkState's (test_satellite_link_state.cpp).

#include "core/reducer/SatelliteLinkState.h"

#include "Models/Models.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "SatelliteRun.h"
#include "ServerPacket.h"
#include "composer/ConnectionsComposer.h"
#include "core/model/Protocol.h"
#include "qml/CapabilityMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllerCardMaps.h"
#include "qml/PlayViewMaps.h"
#include "satellite_client_test_access.h"
#include "wifi_connection_test_access.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QList>
#include <QObject>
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
using dish::test::kPairingKeyHex;
using dish::test::kPairRoute;
using dish::test::kSessionGrant;
using dish::test::kSessionsRoute;
using dish::test::spinUntilReady;

dish::models::DiscoveredServer studyPc() {
    return dish::test::satelliteNamed(QStringLiteral("Study PC"), QStringLiteral("m1"),
                                      QStringLiteral("192.168.1.20"));
}

// The run, and what its lists show of the one PC in it.
class Run : public dish::test::SatelliteRun {
  public:
    explicit Run(std::shared_ptr<QSettings> kept)
        : SatelliteRun(std::move(kept)), pc(studyPc()), id(pc.id()), lists(ports()) {}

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

    // The periodic reconnect, a scan that found the PC and a retry that fell due.
    void letBackgroundTry() {
        manager.autoReconnectAll();
        manager.connectTo(pc, ConnectIntent::AutoReconnect);
        manager.connectTo(pc, ConnectIntent::RetryAfterDeath);
        settle();
    }

    const dish::models::DiscoveredServer pc;
    const QString id;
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
    auto settings = Run::freshSettings();
    dish::net::ConnectionStore store(
        std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
    store.remember(studyPc());
    if (withKey) { store.setSharedKey(kPairingKeyHex, studyPc().id()); }
    return settings;
}

// The PC ends the live session and says why.
void closeFromThePc(Run& dish, std::uint8_t reason) {
    dish.effects.allowLinks();
    dish.rest->answer("PUT", kSessionsRoute, CannedAnswer{200, kSessionGrant});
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

dish::composer::ConnectionRow rowWith(UiLinkState live,
                                      SatelliteTrust trust = SatelliteTrust::Paired,
                                      bool remembered = true, bool discovered = false) {
    dish::composer::ConnectionRow row;
    row.id = "mid:m1";
    row.label = "Study PC";
    row.ip = "192.168.1.20";
    row.live = live;
    row.trust = trust;
    row.remembered = remembered;
    row.discovered = discovered;
    return row;
}

} // namespace

TEST_CASE("trust: a paired PC that is switched off is offline, and still paired", "[trust]") {
    const auto failure =
        GENERATE(dish::reducer::TransportFailure::TimedOut, dish::reducer::TransportFailure::None);
    Run dish(settingsThatRemember(true));
    dish.rest->answer("PUT", kSessionsRoute,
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
        dish.rest->answer("PUT", kSessionsRoute, CannedAnswer{401, R"({"code":"NOT_PAIRED"})"});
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
        dish.rest->answer(
            "POST", kPairRoute,
            CannedAnswer{200, R"({"ok":true,"sharedKey":")" + kPairingKeyHex.toUtf8() + "\"}"});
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

TEST_CASE("trust: a remembered PC without a key stays in Found until paired or forgotten",
          "[trust]") {
    Run dish(settingsThatRemember(false));
    const auto checkFound = [&](bool discovered, bool pairing) {
        CHECK_FALSE(dish.isSaved());
        CHECK(dish.lists.connectionModel()->count() == 0);
        const QVariantList found = dish.lists.discoveredServers();
        REQUIRE(found.size() == 1);
        const QVariantMap row = found.front().toMap();
        CHECK(row.value(QStringLiteral("id")).toString() == dish.id);
        CHECK(row.value(QStringLiteral("discovered")).toBool() == discovered);
        CHECK(row.value(QStringLiteral("remembered")).toBool());
        CHECK(row.value(QStringLiteral("pairing")).toBool() == pairing);
        CHECK(dish.lists.foundCount() == 1);
        const QVariantMap detail = dish.lists.pcDetail(dish.id);
        CHECK(detail.value(QStringLiteral("trust")).toString() == QStringLiteral("notPaired"));
        CHECK_FALSE(detail.value(QStringLiteral("paired")).toBool());
        CHECK(detail.value(QStringLiteral("remembered")).toBool());
        CHECK(detail.value(QStringLiteral("discovered")).toBool() == discovered);
    };

    // Off: stays in Found (Offline), never jumps to Paired.
    CHECK(dish.manager.trust(dish.id) == SatelliteTrust::NotPaired);
    CHECK(dish.link() == UiLinkState::Saved);
    checkFound(/*discovered=*/false, /*pairing=*/false);

    // Seen by scan: still in Found, now discovered.
    dish.scanSees({dish.pc});
    CHECK(dish.link() == UiLinkState::Found);
    checkFound(/*discovered=*/true, /*pairing=*/false);

    // Waiting for reverse-pair approval on the PC: still in Found.
    dish.rest->answerOnce("POST", kPairRoute, CannedAnswer{200, R"({"ok":false,"pending":true})"});
    dish.manager.requestReversePairing(dish.pc);
    dish.settle();
    checkFound(/*discovered=*/true, /*pairing=*/true);

    // Reverse pairing cancelled: still in Found.
    dish.manager.cancelReversePairing();
    checkFound(/*discovered=*/true, /*pairing=*/false);

    // Forward PIN sent and held in flight: stays in Found ("Pairing..."), never jumps to Paired.
    dish.rest->hold();
    dish.manager.pairWithPin(dish.pc, QStringLiteral("1234"));
    checkFound(/*discovered=*/true, /*pairing=*/true);

    // PIN refused: stays in Found, pairing cleared.
    dish.rest->answer("POST", kPairRoute,
                      CannedAnswer{200, R"({"ok":false,"error":"invalid pin"})"});
    dish.rest->release();
    dish.settle();
    checkFound(/*discovered=*/true, /*pairing=*/false);

    // PC goes away again: stays in Found (Offline), never jumps to Paired.
    dish.scanSees({});
    dish.scanSees({});
    CHECK(dish.link() == UiLinkState::Saved);
    checkFound(/*discovered=*/false, /*pairing=*/false);

    // Pairing succeeds: NOW moves to Paired and leaves Found.
    dish.rest->answer(
        "POST", kPairRoute,
        CannedAnswer{200, R"({"ok":true,"sharedKey":")" + kPairingKeyHex.toUtf8() + "\"}"});
    dish.manager.pairWithPin(dish.pc, QStringLiteral("1234"));
    REQUIRE(spinUntilReady([&dish] { return !dish.manager.isPairingInFlight(dish.id); }));
    dish.settle();
    CHECK(dish.manager.trust(dish.id) == SatelliteTrust::Paired);
    CHECK(dish.isSaved());
    CHECK(dish.lists.connectionModel()->count() == 1);
    CHECK_FALSE(dish.isInFound());
    CHECK(dish.lists.foundCount() == 0);

    // Forget removes it from both sections.
    dish.lists.forgetConnection(dish.id);
    CHECK_FALSE(dish.isSaved());
    CHECK_FALSE(dish.isInFound());
}

TEST_CASE("trust: a pairing that brings no usable key leaves the PC unpaired, not refused",
          "[trust]") {
    Run dish(settingsThatRemember(false));
    dish.rest->answer("POST", kPairRoute, CannedAnswer{200, R"({"ok":true,"sharedKey":"00"})"});
    int errors = 0;
    QObject::connect(&dish.manager, &dish::net::WifiConnectionManager::connectionEvent,
                     &dish.manager, [&errors](const dish::net::ConnectionEvent& event) {
                         if (event.kind == dish::net::ConnectionEventKind::Error) { ++errors; }
                     });
    dish.manager.pairWithPin(dish.pc, QStringLiteral("1234"));
    dish.settle();
    CHECK(dish.manager.trust(dish.id) == SatelliteTrust::NotPaired);
    CHECK(dish.manager.get(dish.id)->state() == SessionState::Idle);
    CHECK(dish.rest->count("PUT", kSessionsRoute) == 0);
    CHECK(errors == 1);
}

TEST_CASE("trust: a silent attempt that failed is no session, and says nothing about the key",
          "[trust]") {
    using dish::net::presenceOf;
    using dish::reducer::SessionPresence;
    CHECK(presenceOf(SessionState::Idle) == SessionPresence::Idle);
    CHECK(presenceOf(SessionState::Stale) == SessionPresence::Idle);
    CHECK(presenceOf(SessionState::Linking) == SessionPresence::Linking);
    CHECK(presenceOf(SessionState::Live) == SessionPresence::Live);
    CHECK(presenceOf(SessionState::Faltering) == SessionPresence::Faltering);
}

TEST_CASE("trust: Dish pairs with nothing by itself", "[trust]") {
    const bool isRefused = GENERATE(false, true);
    Run dish(settingsThatRemember(false));
    if (isRefused) { dish.store.refuseKey(dish.id); }
    dish.letBackgroundTry();
    CHECK(dish.rest->requests().empty());

    dish.manager.connectTo(dish.pc, ConnectIntent::UserInitiated);
    CHECK(dish.rest->count("POST", kPairRoute) == 1);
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

TEST_CASE("trust: every reader distinguishes Paired, Refused and NotPaired across link states",
          "[trust]") {
    struct ReaderExpectation {
        SatelliteTrust trust;
        UiLinkState live;
        const char* binding;
        const char* play;
        bool destinationPaired;
        const char* trustToken;
    };
    const ReaderExpectation table[] = {
        {SatelliteTrust::Paired, UiLinkState::Connected, "waitingPc/", "ready/", true, "paired"},
        {SatelliteTrust::Paired, UiLinkState::Ready, "waitingPc/", "notConnected/", true, "paired"},
        {SatelliteTrust::Paired, UiLinkState::Saved, "waitingPc/", "offline/", true, "paired"},
        {SatelliteTrust::Refused, UiLinkState::Stale, "needsPairing/pair", "needsPairing/pairAgain",
         false, "refused"},
        {SatelliteTrust::Refused, UiLinkState::Saved, "needsPairing/pair", "needsPairing/pairAgain",
         false, "refused"},
        {SatelliteTrust::NotPaired, UiLinkState::Found, "notPaired/pair", "notPaired/pair", false,
         "notPaired"},
        {SatelliteTrust::NotPaired, UiLinkState::Saved, "notPaired/pair", "notPaired/pair", false,
         "notPaired"},
        {SatelliteTrust::NotPaired, UiLinkState::Connecting, "notPaired/pair", "notPaired/pair",
         false, "notPaired"},
    };
    for (const auto& c : table) {
        CAPTURE(static_cast<int>(c.trust), static_cast<int>(c.live));
        const auto row =
            rowWith(c.live, c.trust, /*remembered=*/true,
                    /*discovered=*/c.live == UiLinkState::Found || c.live == UiLinkState::Ready ||
                        c.live == UiLinkState::Connected);

        // 1. Binding card
        dish::qml::BindingCardInput bIn;
        bIn.satRow = &row;
        const QVariantMap bOut = dish::qml::buildBindingCard(bIn);
        CHECK((bOut.value(QStringLiteral("statusKey")).toString() + QLatin1Char('/') +
               bOut.value(QStringLiteral("fixToken")).toString()) == QLatin1String(c.binding));

        // 2. Play card
        dish::qml::SatellitePlayCardInput pIn;
        pIn.row = row;
        const QVariantMap pOut = dish::qml::buildSatellitePlayCard(pIn);
        CHECK((pOut.value(QStringLiteral("status")).toString() + QLatin1Char('/') +
               pOut.value(QStringLiteral("fix")).toString()) == QLatin1String(c.play));

        // 3. Destination candidate (EditBindingPage / CapabilityMaps)
        dish::qml::SatelliteDestinationInput dIn;
        dIn.row = row;
        const QVariantMap dOut = dish::qml::buildSatelliteDestinationCandidate(dIn);
        CHECK(dOut.value(QStringLiteral("paired")).toBool() == c.destinationPaired);
        CHECK(dOut.value(QStringLiteral("trust")).toString() == QLatin1String(c.trustToken));

        // 4. PC detail map
        dish::qml::SatellitePcDetailInput detailIn;
        detailIn.row = row;
        detailIn.isRemembered = true;
        const QVariantMap detailOut = dish::qml::buildSatellitePcDetail(detailIn);
        CHECK(detailOut.value(QStringLiteral("trust")).toString() == QLatin1String(c.trustToken));
        CHECK(detailOut.value(QStringLiteral("paired")).toBool() == c.destinationPaired);
        CHECK(detailOut.value(QStringLiteral("remembered")).toBool());
    }
}
