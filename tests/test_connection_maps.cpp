// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the PC cards, a PC's page and the header read, from the rows they are
// made of. Each fact is changed alone, and only the keys that are its own move.

#include "qml/ConnectionMaps.h"
#include "qml/PlayViewMaps.h"

#include "MapDifference.h"
#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightManager.h"
#include "Network/WifiConnection.h"
#include "SatelliteRun.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/SatelliteLinkState.h"
#include "core/reducer/SlotOccupancy.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <string>

namespace {

using dish::net::MoonlightHostRow;
using dish::qml::MoonlightPcDetailInput;
using dish::qml::SatellitePcDetailInput;
using dish::reducer::SatelliteTrust;
using dish::reducer::UiLinkState;
using dish::test::whatMoves;

const QVariantList kOnePad{QVariantMap{{QStringLiteral("slotId"), QStringLiteral("sdl:0")}}};

QString text(const QVariantMap& map, const char* key) {
    return map.value(QLatin1String(key)).toString();
}

QStringList ids(const QVariantList& items) {
    QStringList out;
    for (const QVariant& item : items) { out.append(text(item.toMap(), "id")); }
    return out;
}

} // namespace

TEST_CASE("connection maps: a satellite's page has each fact of its row in its own place",
          "[maps][connections]") {
    using In = SatellitePcDetailInput;
    using dish::reducer::MouseControlStatus;
    using dish::reducer::ProtocolCompat;
    using dish::reducer::StatusChipKey;
    const auto says = [](const auto& change) {
        return whatMoves(&dish::qml::buildSatellitePcDetail, change);
    };
    CHECK(says([](In& in) { in.row.id = "mid:m1"; }) == R"({"id":"mid:m1"})");
    CHECK(says([](In& in) { in.row.label = "Study PC"; }) == R"({"label":"Study PC"})");
    CHECK(says([](In& in) { in.row.ip = "10.0.0.1"; }) == R"({"ip":"10.0.0.1"})");
    CHECK(says([](In& in) { in.row.udpPort = 9900; }) == R"({"udpPort":9900})");
    CHECK(says([](In& in) { in.row.chip = StatusChipKey::Ready; }) == R"({"chip":"ready"})");
    CHECK(says([](In& in) { in.row.maxControllers = 4; }) == R"({"maxControllers":4})");
    CHECK(says([](In& in) { in.row.otherSlots = 2; }) == R"({"otherSlots":2})");
    CHECK(says([](In& in) { in.row.settledProtocol = 6; }) == R"({"settledProtocol":6})");
    CHECK(says([](In& in) { in.row.compat = ProtocolCompat::DishUpdateRequired; }) ==
          R"({"compat":"dishUpdateRequired"})");
    CHECK(says([](In& in) { in.row.mouseControlStatus = MouseControlStatus::Granted; }) ==
          R"({"mouseControlStatus":"granted"})");
    CHECK(says([](In& in) { in.row.pointerRefused = true; }) == R"({"pointerRefused":true})");
    CHECK(says([](In& in) { in.row.serverBusy = true; }) == R"({"serverBusy":true})");
    CHECK(says([](In& in) { in.row.backendAvailable = false; }) == R"({"backendAvailable":false})");
    CHECK(says([](In& in) { in.row.lastCloseReason = 3; }) == R"({"lastCloseReason":3})");
    CHECK(says([](In& in) { in.row.serverVersion = "3.0.0"; }) == R"({"serverVersion":"3.0.0"})");
    CHECK(says([](In& in) { in.row.backendName = "vigem"; }) == R"({"backendName":"vigem"})");
    CHECK(says([](In& in) { in.row.retrying = true; }) == R"({"retrying":true})");
    CHECK(says([](In& in) { in.ownSlots = 1; }) == R"({"ownSlots":1})");
    CHECK(says([](In& in) { in.isRemembered = true; }) == R"({"remembered":true})");
    CHECK(says([](In& in) { in.rememberedHostname = QStringLiteral("den.local"); }) ==
          R"({"hostname":"den.local"})");
    CHECK(says([](In& in) { in.rememberedHttpPort = 9444; }) == R"({"httpPort":9444})");
    CHECK(says([](In& in) { in.boundControllers = kOnePad; }) ==
          R"({"boundControllers":[{"slotId":"sdl:0"}]})");
    CHECK(says([](In& in) { in.hostMic = true; }) == R"({"hostMic":true})");
    CHECK(says([](In& in) { in.hostSpeaker = true; }) == R"({"hostSpeaker":true})");
    CHECK(says([](In& in) { in.hostHapticAudio = true; }) == R"({"hostHapticAudio":true})");
    CHECK(says([](In& in) { in.macAddress = QStringLiteral("AA:BB"); }) ==
          R"({"macAddress":"AA:BB"})");
    CHECK(says([](In& in) { in.canWake = true; }) == R"({"canWake":true})");

    // A time only once there is one.
    CHECK(says([](In& in) { in.row.latencyOneWayMs = 3.4; }) == "{}");
    CHECK(says([](In& in) {
              in.row.latencyOneWayMs = 3.4;
              in.row.latencySamples = 1;
          }) == R"({"latencySamples":1,"latencyText":"~3.4 ms"})");
}

TEST_CASE("connection maps: a satellite's page is live, or paired, for its own reason",
          "[maps][connections][trust]") {
    using In = SatellitePcDetailInput;
    const auto says = [](const auto& change) {
        return whatMoves(&dish::qml::buildSatellitePcDetail, change);
    };
    CHECK(says([](In& in) { in.row.live = UiLinkState::Found; }) == R"({"linkState":"found"})");
    CHECK(says([](In& in) { in.row.live = UiLinkState::Stale; }) == R"({"linkState":"stale"})");
    CHECK(says([](In& in) { in.row.live = UiLinkState::Ready; }) == R"({"linkState":"ready"})");
    CHECK(says([](In& in) { in.row.live = UiLinkState::Connecting; }) ==
          R"({"linkState":"connecting"})");
    CHECK(says([](In& in) { in.row.live = UiLinkState::Connected; }) ==
          R"({"linkState":"connected","liveLink":true})");
    CHECK(says([](In& in) { in.row.live = UiLinkState::Unstable; }) ==
          R"({"linkState":"unstable","liveLink":true})");

    CHECK(says([](In& in) { in.row.trust = SatelliteTrust::Paired; }) ==
          R"({"paired":true,"trust":"paired"})");
    CHECK(says([](In& in) { in.row.trust = SatelliteTrust::Refused; }) == R"({"trust":"refused"})");
    CHECK(says([](In& in) { in.row.discovered = true; }) == R"({"discovered":true})");
    CHECK(says([](In& in) { in.pairing = true; }) == R"({"pairing":true})");
}

TEST_CASE("connection maps: a Moonlight host's page has each fact of its row in its own place",
          "[maps][connections][moonlight]") {
    using In = MoonlightPcDetailInput;
    const auto says = [](const auto& change) {
        return whatMoves(&dish::qml::buildMoonlightPcDetail, change);
    };
    CHECK(says([](In& in) { in.row.id = QStringLiteral("ml:ip:10.0.0.2"); }) ==
          R"({"id":"ml:ip:10.0.0.2"})");
    CHECK(says([](In& in) { in.row.name = QStringLiteral("Den PC"); }) == R"({"label":"Den PC"})");
    CHECK(says([](In& in) { in.row.ip = QStringLiteral("10.0.0.2"); }) ==
          R"({"ip":"10.0.0.2","label":"10.0.0.2"})"); // no name: its address
    CHECK(says([](In& in) { in.row.paired = true; }) == R"({"paired":true})");
    CHECK(says([](In& in) { in.row.discovered = true; }) == R"({"discovered":true})");
    CHECK(says([](In& in) { in.row.appName = QStringLiteral("Desktop"); }) ==
          R"({"moonlightAppName":"Desktop"})");
    CHECK(says([](In& in) { in.row.supportsOtpPairing = true; }) ==
          R"({"supportsOtpPairing":true})");
    CHECK(says([](In& in) { in.row.viewOnlyPermission = true; }) ==
          R"({"viewOnlyPermission":true})");
    CHECK(says([](In& in) { in.row.vendorToken = QStringLiteral("apollo"); }) ==
          R"({"vendorDisplayName":"Apollo","vendorToken":"apollo"})");
    CHECK(says([](In& in) { in.trustToken = QStringLiteral("paired"); }) ==
          R"({"moonlightTrust":"paired"})");
    CHECK(says([](In& in) { in.runningAppName = QStringLiteral("Steam"); }) ==
          R"({"moonlightRunningApp":"Steam"})");
    CHECK(says([](In& in) { in.refusalMessage = QStringLiteral("no"); }) ==
          R"({"moonlightRefusal":"no"})");
    CHECK(says([](In& in) { in.ownSlots = 1; }) == R"({"ownSlots":1})");
    CHECK(says([](In& in) { in.boundControllers = kOnePad; }) ==
          R"({"boundControllers":[{"slotId":"sdl:0"}]})");
    CHECK(says([](In& in) { in.webUiUrl = QStringLiteral("https://10.0.0.2"); }) ==
          R"({"webUiUrl":"https://10.0.0.2"})");
    CHECK(says([](In& in) { in.macAddress = QStringLiteral("AA:BB"); }) ==
          R"({"macAddress":"AA:BB"})");
    CHECK(says([](In& in) { in.canWake = true; }) == R"({"canWake":true})");
    CHECK(says([](In& in) {
              in.remembered.emplace();
              in.remembered->httpPort = 48000;
          }) == R"({"httpPort":48000,"remembered":true})");
    CHECK(says([](In& in) { in.sessionToken = QStringLiteral("busyOther"); }) ==
          R"({"moonlightSessionState":"busyOther","serverBusy":true})");

    // Paired Moonlight PCs must not inherit Satellite's "notPaired" trust token,
    // which would override PcDetailPage.qml's paired fallback via JS `||`.
    In paired;
    paired.row.id = QStringLiteral("ml:ip:10.0.0.2");
    paired.row.paired = true;
    paired.trustToken = QStringLiteral("paired");
    const QVariantMap pairedMap = dish::qml::buildMoonlightPcDetail(paired);
    CHECK(pairedMap.value(QStringLiteral("paired")).toBool());
    CHECK(text(pairedMap, "moonlightTrust") == QStringLiteral("paired"));
    CHECK(text(pairedMap, "trust").isEmpty());
    CHECK(text(pairedMap, "trust") != QStringLiteral("notPaired"));
}

TEST_CASE("connection maps: a Moonlight host is live by its session or by its phase",
          "[maps][connections][moonlight]") {
    using In = MoonlightPcDetailInput;
    const auto says = [](const auto& change) {
        return whatMoves(&dish::qml::buildMoonlightPcDetail, change);
    };
    CHECK(says([](In& in) { in.sessionToken = QStringLiteral("live"); }) ==
          R"({"linkState":"connected","liveLink":true,"moonlightSessionState":"live"})");
    CHECK(says([](In& in) { in.row.phaseToken = QStringLiteral("streaming"); }) ==
          R"({"linkState":"connected","liveLink":true})");
    CHECK(says([](In& in) { in.row.phaseToken = QStringLiteral("faltering"); }) ==
          R"({"linkState":"connected","liveLink":true})");
    CHECK(says([](In& in) { in.row.phaseToken = QStringLiteral("launching"); }) ==
          R"({"linkState":"connecting"})");
    CHECK(says([](In& in) { in.row.phaseToken = QStringLiteral("paired"); }) ==
          R"({"linkState":"paired"})");

    MoonlightHostRow streaming;
    streaming.id = QStringLiteral("ml:ip:10.0.0.2");
    streaming.phaseToken = QStringLiteral("streaming");
    const QVariantMap numbers =
        dish::qml::buildMoonlightPcTelemetry(streaming, QString(), 2, QStringLiteral("7.1"));
    CHECK(numbers.value(QStringLiteral("live")).toBool());
    CHECK(text(numbers, "id") == streaming.id);
    CHECK(text(numbers, "phase") == QStringLiteral("streaming"));
    CHECK(numbers.value(QStringLiteral("boundSlots")) == 2);
    CHECK(text(numbers, "appVersion") == QStringLiteral("7.1"));
}

TEST_CASE("connection maps: a PC that was only found has a page with what a scan knows",
          "[maps][connections]") {
    dish::models::DiscoveredServer pc;
    pc.ip = QStringLiteral("10.0.0.3");
    pc.httpPort = 9444;
    pc.udpPort = 9900;
    pc.hostname = QStringLiteral("den.local");
    const auto page = [&pc] {
        return dish::qml::buildDiscoveredSatellitePcDetail(QStringLiteral("mid:m3"), pc);
    };
    CHECK(text(page(), "label") == pc.ip);
    pc.name = QStringLiteral("Den PC");
    const QVariantMap map = page();
    CHECK(text(map, "id") == QStringLiteral("mid:m3"));
    CHECK(text(map, "label") == QStringLiteral("Den PC"));
    CHECK(text(map, "hostname") == pc.hostname);
    CHECK(map.value(QStringLiteral("httpPort")) == 9444);
    CHECK(map.value(QStringLiteral("udpPort")) == 9900);
    CHECK(text(map, "linkState") == QStringLiteral("found"));
    CHECK(text(map, "trust") == QStringLiteral("notPaired"));
    CHECK_FALSE(map.value(QStringLiteral("paired")).toBool());
    CHECK_FALSE(map.value(QStringLiteral("remembered")).toBool());
    CHECK(map.contains(QStringLiteral("retrying")));
    CHECK_FALSE(map.value(QStringLiteral("retrying")).toBool());
    CHECK(map.contains(QStringLiteral("macAddress")));
    CHECK(map.contains(QStringLiteral("canWake")));
    CHECK_FALSE(map.value(QStringLiteral("canWake")).toBool());

    // Schema parity guard (WIN-32): all three PC detail builders expose the exact same keys.
    const QVariantMap satelliteKeys = dish::qml::buildSatellitePcDetail(SatellitePcDetailInput{});
    const QVariantMap moonlightKeys = dish::qml::buildMoonlightPcDetail(MoonlightPcDetailInput{});
    CHECK(map.keys() == satelliteKeys.keys());
    CHECK(moonlightKeys.keys() == satelliteKeys.keys());
}

TEST_CASE("connection maps: a satellite's numbers name its version, its backend and its packets",
          "[maps][connections]") {
    dish::test::SatelliteRun run;
    run.manager.connectTo(dish::test::satelliteNamed(QStringLiteral("Study PC"),
                                                     QStringLiteral("m1"),
                                                     QStringLiteral("10.0.0.1")),
                          dish::net::ConnectIntent::UserInitiated);
    run.settle();
    dish::net::WifiConnection* const conn = run.manager.get(QStringLiteral("mid:m1"));
    const QVariantMap before = dish::qml::buildSatellitePcTelemetry(*conn);
    CHECK(text(before, "kind") == QStringLiteral("satellite"));
    CHECK(text(before, "serverVersion").isEmpty());
    CHECK(before.value(QStringLiteral("wireSent")).toULongLong() == 0);

    run.rest->answer("POST", dish::test::kPairRoute,
                     dish::test::CannedAnswer{200, R"({"ok":true,"sharedKey":")" +
                                                       dish::test::kPairingKeyHex.toUtf8() +
                                                       "\"}"});
    run.rest->answer("PUT", dish::test::kSessionsRoute,
                     dish::test::CannedAnswer{200, dish::test::kSessionGrant});
    run.rest->answer("GET", QStringLiteral("/api/server/capabilities"),
                     dish::test::CannedAnswer{200, R"({"serverVersion":"3.0.0",)"
                                                   R"("backend":{"id":"vigem"}})"});
    run.effects.allowLinks();
    run.manager.pairWithPin(conn->server(), QStringLiteral("1234"));
    run.settle();
    REQUIRE(conn->lastCapabilities().has_value());
    const QVariantMap live = dish::qml::buildSatellitePcTelemetry(*conn);
    CHECK(text(live, "serverVersion") == QStringLiteral("3.0.0"));
    CHECK(text(live, "backendName") == QStringLiteral("vigem"));
    CHECK(live.contains(QStringLiteral("wireRecv")));
}

TEST_CASE("connection maps: the header names the state that asks for the most attention",
          "[maps][connections][header]") {
    const auto pc = [](const char* linkState, bool isLive, bool isPaired = true) {
        return QVariantMap{{QStringLiteral("label"), QLatin1String(linkState)},
                           {QStringLiteral("linkState"), QLatin1String(linkState)},
                           {QStringLiteral("liveLink"), isLive},
                           {QStringLiteral("paired"), isPaired}};
    };
    const auto header = [](const QVariantList& pcs, int streaming = 0, bool hasMoonlight = false) {
        return dish::qml::buildSessionHeaderSummary(pcs, streaming, hasMoonlight,
                                                    QStringLiteral("system"));
    };
    const auto state = [&](const QVariantList& pcs, int streaming = 0) {
        return text(header(pcs, streaming), "stateToken");
    };
    const QVariantMap away = pc("saved", false);
    const QVariantMap connecting = pc("connecting", false);
    const QVariantMap live = pc("connected", true);
    const QVariantMap unsteady = pc("unstable", true);
    QVariantMap withoutBackend = live;
    withoutBackend[QStringLiteral("backendAvailable")] = false;
    QVariantMap busy = away;
    busy[QStringLiteral("serverBusy")] = true;
    busy[QStringLiteral("boundControllers")] = kOnePad;
    QVariantMap dropped = away;
    dropped[QStringLiteral("moonlightSessionState")] = QStringLiteral("dropped");
    dropped[QStringLiteral("boundControllers")] = kOnePad;

    CHECK(state({}) == QStringLiteral("idle"));
    CHECK(state({away}) == QStringLiteral("idle"));
    CHECK(state({away, connecting}) == QStringLiteral("connecting"));
    CHECK(state({connecting, live}) == QStringLiteral("connectedIdle"));
    CHECK(state({live}, 1) == QStringLiteral("streaming"));
    CHECK(state({live, live}, 1) == QStringLiteral("multiLive"));
    CHECK(state({live, unsteady}) == QStringLiteral("warning"));
    CHECK(state({withoutBackend}) == QStringLiteral("warning"));
    CHECK(state({unsteady, busy}) == QStringLiteral("error"));
    CHECK(state({live, dropped}) == QStringLiteral("error"));

    const QVariantMap all = header({pc("found", false, false), away, live, connecting, busy}, 1);
    CHECK(all.value(QStringLiteral("totalCount")) == 5);
    CHECK(all.value(QStringLiteral("pairedCount")) == 4);
    CHECK(all.value(QStringLiteral("liveCount")) == 1);
    CHECK(all.value(QStringLiteral("streamingCount")) == 1);
    CHECK(text(all, "activeLabel") == QStringLiteral("connected"));
    CHECK(text(all, "firstPairedLabel") == QStringLiteral("saved"));
    CHECK(all.value(QStringLiteral("hasError")).toBool());
    CHECK_FALSE(all.value(QStringLiteral("hasWarning")).toBool());
    CHECK(text(all, "keepAwakeReach") == QStringLiteral("system"));
    CHECK(all.value(QStringLiteral("entries")).toList().size() == 3); // live, connecting, lost

    CHECK(all.value(QStringLiteral("hasActiveStream")).toBool());
    CHECK(header({}, 0, true).value(QStringLiteral("hasActiveStream")).toBool());
    CHECK_FALSE(header({}).value(QStringLiteral("hasActiveStream")).toBool());
}

TEST_CASE("connection maps: a PC's menu names every action it offers",
          "[maps][connections][menu]") {
    struct Pc {
        bool paired = true;
        bool live = false;
        bool connecting = false;
        bool pairing = false;
        bool needsPairing = false;
        bool busy = false;
        bool isMoonlight = false;
        bool canOpen = true;
    };
    const auto offers = [](const Pc& pc) {
        return ids(dish::qml::buildPcContextMenuItems(pc.paired, pc.live, pc.connecting, pc.pairing,
                                                      pc.needsPairing, pc.busy, pc.isMoonlight,
                                                      pc.canOpen));
    };
    CHECK(offers({}) == QStringList{"open", "connect", "pairAgain", "forget"});
    CHECK(offers({.live = true}) == QStringList{"open", "disconnect", "pairAgain", "forget"});
    CHECK(offers({.connecting = true}) == QStringList{"open", "cancel", "forget"});
    CHECK(offers({.needsPairing = true}) == QStringList{"open", "pairAgain", "forget"});
    CHECK(offers({.busy = true, .isMoonlight = true}) == QStringList{"open", "retry", "forget"});
    CHECK(offers({.paired = false}) == QStringList{"open", "pair"});
    CHECK(offers({.paired = false, .canOpen = false}) == QStringList{"pair"});

    const auto forget =
        dish::qml::buildPcContextMenuItems(true, false, false, false, false, false, false, true)
            .last()
            .toMap();
    CHECK(forget.value(QStringLiteral("destructive")).toBool());
}

TEST_CASE("connection maps: the lists of hosts and of found PCs carry what their cards show",
          "[maps][connections]") {
    MoonlightHostRow host;
    host.id = QStringLiteral("ml:ip:10.0.0.2");
    host.name = QStringLiteral("Den PC");
    host.ip = QStringLiteral("10.0.0.2");
    host.phaseToken = QStringLiteral("paired");
    host.appName = QStringLiteral("Desktop");
    host.paired = true;
    const QVariantList hosts = dish::qml::buildMoonlightHostRows({host});
    REQUIRE(hosts.size() == 1);
    const QVariantMap row = hosts.front().toMap();
    CHECK(text(row, "id") == host.id);
    CHECK(text(row, "name") == host.name);
    CHECK(text(row, "ip") == host.ip);
    CHECK(text(row, "phase") == host.phaseToken);
    CHECK(text(row, "appName") == host.appName);
    CHECK(row.value(QStringLiteral("paired")).toBool());
    CHECK_FALSE(row.value(QStringLiteral("discovered")).toBool());

    const auto pc = dish::test::satelliteNamed(QStringLiteral("Study PC"), QStringLiteral("m1"),
                                               QStringLiteral("10.0.0.1"));
    CHECK(ids(dish::qml::buildDiscoveredServerRows({pc}, {})) == QStringList{pc.id()});
    CHECK(dish::qml::buildDiscoveredServerRows({pc}, {pc.id()}).isEmpty()); // among the saved

    // Scan-seen PCs come before offline remembered PCs without a key; paired ones are excluded.
    dish::composer::ConnectionRow offlineKeyless;
    offlineKeyless.id = "mid:m2";
    offlineKeyless.label = "Backup PC";
    offlineKeyless.ip = "10.0.0.2";
    offlineKeyless.trust = dish::reducer::SatelliteTrust::NotPaired;
    offlineKeyless.remembered = true;
    offlineKeyless.live = dish::reducer::UiLinkState::Saved;
    const QVariantList merged = dish::qml::buildDiscoveredServerRows(
        {pc}, {}, {offlineKeyless}, {QStringLiteral("mid:m2")}, {QStringLiteral("mid:m2")});
    CHECK(ids(merged) == QStringList{pc.id(), QStringLiteral("mid:m2")});
    CHECK(merged.front().toMap().value(QStringLiteral("discovered")).toBool());
    CHECK_FALSE(merged.last().toMap().value(QStringLiteral("discovered")).toBool());
    CHECK(merged.last().toMap().value(QStringLiteral("remembered")).toBool());
    CHECK(merged.last().toMap().value(QStringLiteral("pairing")).toBool());
}

TEST_CASE("play card maps: D-116 Waking -> StillWaiting -> TimedOut -> online transitions",
          "[maps][play][wol][d116]") {
    dish::qml::SatellitePlayCardInput sat;
    sat.row.id = "mid:m1";
    sat.row.label = "Den PC";
    sat.row.trust = dish::reducer::SatelliteTrust::Paired;
    sat.row.live = dish::reducer::UiLinkState::Saved;
    sat.canWake = true;

    sat.wakePhase = QStringLiteral("waking");
    const QVariantMap waking = dish::qml::buildSatellitePlayCard(sat);
    CHECK(text(waking, "status") == QStringLiteral("waking"));
    CHECK(text(waking, "mark") == QStringLiteral("spinner"));
    CHECK(text(waking, "fix") == QStringLiteral("cancelWake"));
    CHECK_FALSE(waking.value(QStringLiteral("tilesEnabled")).toBool());

    sat.wakePhase = QStringLiteral("stillWaiting");
    const QVariantMap still = dish::qml::buildSatellitePlayCard(sat);
    CHECK(text(still, "status") == QStringLiteral("stillWaiting"));
    CHECK(text(still, "mark") == QStringLiteral("spinner"));
    CHECK(text(still, "fix") == QStringLiteral("cancelWake"));
    CHECK_FALSE(still.value(QStringLiteral("tilesEnabled")).toBool());

    sat.wakePhase = QStringLiteral("timedOut");
    const QVariantMap timedOut = dish::qml::buildSatellitePlayCard(sat);
    CHECK(text(timedOut, "status") == QStringLiteral("offline"));
    CHECK(text(timedOut, "fix") == QStringLiteral("tryAgainWake"));

    // Moonlight Play card carries the identical D-116 Waking -> StillWaiting -> TimedOut surface.
    dish::qml::MoonlightPlayCardInput moon;
    moon.row.id = QStringLiteral("ml:ip:192.0.2.10");
    moon.row.name = QStringLiteral("Living Room PC");
    moon.row.paired = true;
    moon.row.discovered = false;
    moon.canWake = true;
    moon.wakePhase = QStringLiteral("stillWaiting");
    const QVariantMap moonStill = dish::qml::buildMoonlightPlayCard(moon);
    CHECK(text(moonStill, "status") == QStringLiteral("stillWaiting"));
    CHECK(text(moonStill, "mark") == QStringLiteral("spinner"));
    CHECK(text(moonStill, "fix") == QStringLiteral("cancelWake"));
    CHECK_FALSE(moonStill.value(QStringLiteral("tilesEnabled")).toBool());

    // Once the host answers (discovered = true), idle wake returns Ready cleanly.
    moon.row.discovered = true;
    moon.wakePhase = QStringLiteral("idle");
    const QVariantMap moonOnline = dish::qml::buildMoonlightPlayCard(moon);
    CHECK(text(moonOnline, "status") == QStringLiteral("ready"));
    CHECK(text(moonOnline, "fix").isEmpty());
}
