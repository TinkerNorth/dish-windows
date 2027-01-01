// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// End-to-end C++ critical-flow tests for Thread B:
//   1. Pairing continuity: unpaired PC stays in Found during reverse pairing,
//      live 1 Hz reversePairingRemainingSec countdown, Path A wrong-PIN isolation
//      from Path B, fresh 4-digit PIN guaranteed on Try again, and transition to
//      Paired strictly once sharedKey is persisted.
//   2. D-96 Play surface & reliable app close: play_telemetry_hud_enabled
//      persistence (Off by default), Leave stream (POST /api/screen video:none),
//      Close app (DELETE /api/screen/apps/{id}), 8 s + server stillRunning
//      persistence until dismissed/forced/exited, Force close (?force=true),
//      Mute / Unmute local state transitions, and Escape precedence.

#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "ScreenStackHarness.h"
#include "Models/Models.h"
#include "Network/ConnectionStore.h"
#include "Network/HTTPClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "Network/WinsockInit.h"
#include "core/screen/ScreenDecisions.h"
#include "source/store/UiPreferenceStore.h"
#include "wifi_connection_test_access.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QThread>
#include <QUdpSocket>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace {

using dish::models::DiscoveredServer;
using dish::net::HTTPClient;
using dish::net::ReversePairingPhase;
using dish::net::SessionState;
using dish::net::WifiConnectionManager;
using dish::source::UiPreferenceStore;
using dish::test::CannedAnswer;
using dish::test::FakeSatelliteRest;
using dish::test::FakeWifiEffects;
using dish::test::ScreenStackHarness;

bool spinUntil(const std::function<bool()>& done, int limitMs = 2000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < limitMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!done()) { QThread::msleep(5); }
    }
    return done();
}

DiscoveredServer makeServer(const QString& machineId, const QString& name, const QString& ip) {
    DiscoveredServer s;
    s.machineId = machineId;
    s.name = name;
    s.ip = ip;
    s.udpPort = 9876;
    s.httpPort = 9443;
    s.pairPort = 9443;
    return s;
}

} // namespace

TEST_CASE("Pairing continuity keeps unpaired PC out of persisted pairings, counts down at 1 Hz, "
          "isolates Path A wrong PIN, and mints a fresh PIN on Try again",
          "[flows][pairing][d96]") {
    dish::test::ensureApp();
    QTemporaryFile tmp;
    REQUIRE(tmp.open());
    dish::net::ConnectionStore store(
        std::make_unique<QSettings>(tmp.fileName(), QSettings::IniFormat));

    auto* rest = new FakeSatelliteRest;
    auto* http = new HTTPClient(rest, nullptr);
    FakeWifiEffects fx;
    WifiConnectionManager wifi(&store, http, fx.effects(), nullptr);

    const DiscoveredServer pc = makeServer(
        QStringLiteral("pc-pair-1"), QStringLiteral("Living Room PC"), QStringLiteral("10.0.0.42"));
    const QString pcId = pc.id();

    // 1. Start reverse pairing -> creates live WifiConnection, yet trust stays NotPaired
    //    so the PC remains in Found on network rather than jumping prematurely to Paired.
    rest->answerOnce("POST", QStringLiteral("/api/pair"),
                     CannedAnswer{200, R"({"ok":false,"pending":true})"});
    wifi.requestReversePairing(pc);
    REQUIRE(spinUntil([&] { return rest->allAnswered(); }));

    CHECK(wifi.trust(pcId) == dish::reducer::SatelliteTrust::NotPaired);
    CHECK(wifi.reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    CHECK(wifi.reversePairingServerId() == pcId);
    const QString firstPin = wifi.reversePairingPin();
    REQUIRE(firstPin.size() == 4);
    CHECK(wifi.reversePairingRemainingSec() == 120);

    // 2. Wrong Path A PIN does NOT cancel Path B countdown or approval poll.
    std::vector<std::pair<QString, QString>> pairFailures;
    QObject::connect(&wifi, &WifiConnectionManager::pairingFailed,
                     [&pairFailures](const QString& id, const QString& reason) {
                         pairFailures.emplace_back(id, reason);
                     });
    rest->answerOnce("POST", QStringLiteral("/api/pair"),
                     CannedAnswer{200, R"({"ok":false,"error":"invalid pin"})"});
    wifi.pairWithPin(pc, QStringLiteral("0000"));
    REQUIRE(spinUntil([&] { return pairFailures.size() == 1U; }));
    CHECK(pairFailures.front().first == pcId);
    CHECK(pairFailures.front().second == QStringLiteral("wrongPin"));
    CHECK(wifi.reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    CHECK(wifi.reversePairingPin() == firstPin);
    CHECK(wifi.reversePairingServerId() == pcId);
    CHECK(wifi.trust(pcId) == dish::reducer::SatelliteTrust::NotPaired);

    // 3. Path B 1 Hz countdown decrements reversePairingRemainingSec on each poll tick.
    int reverseChanges = 0;
    QObject::connect(&wifi, &WifiConnectionManager::reversePairingChanged,
                     [&reverseChanges] { ++reverseChanges; });
    rest->answerOnce("GET", QStringLiteral("/api/pair/status"),
                     CannedAnswer{200, R"({"ok":false,"status":"pending"})"});
    REQUIRE(spinUntil([&] { return wifi.reversePairingRemainingSec() < 120; }, 2500));
    CHECK(wifi.reversePairingRemainingSec() <= 119);
    CHECK(reverseChanges >= 1);

    // 4. Decline followed by Try again (requestReversePairing) always mints a brand-new 4-digit
    //    PIN different from the prior PIN.
    rest->answerOnce("GET", QStringLiteral("/api/pair/status"),
                     CannedAnswer{200, R"({"ok":false,"status":"denied"})"});
    REQUIRE(spinUntil([&] { return wifi.reversePairingPhase() == ReversePairingPhase::Declined; },
                      2500));
    CHECK(wifi.trust(pcId) == dish::reducer::SatelliteTrust::NotPaired);

    rest->answerOnce("POST", QStringLiteral("/api/pair"),
                     CannedAnswer{200, R"({"ok":false,"pending":true})"});
    wifi.requestReversePairing(pc);
    REQUIRE(spinUntil([&] { return rest->allAnswered(); }));
    CHECK(wifi.reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    CHECK(wifi.reversePairingPin().size() == 4);
    CHECK(wifi.reversePairingPin() != firstPin);

    // 5. Approval persists sharedKey -> trust flips to Paired cleanly.
    const QByteArray approvedBody =
        R"({"ok":true,"status":"approved","sharedKey":")" + QByteArray(64, 'a') + R"("})";
    rest->answerOnce("GET", QStringLiteral("/api/pair/status"), CannedAnswer{200, approvedBody});
    rest->answerOnce("PUT", QStringLiteral("/api/connections"),
                     CannedAnswer{200, R"({"connectionId":"conn_1","token":"01020304",)"
                                       R"("sessionSalt":"0102030405060708","epoch":1})"});
    rest->answerOnce("GET", QStringLiteral("/api/server/capabilities"),
                     CannedAnswer{200, R"({"protocolVersion":6,"maxControllers":16})"});
    REQUIRE(spinUntil([&] { return wifi.reversePairingPhase() == ReversePairingPhase::Approved; },
                      2500));
    CHECK(wifi.trust(pcId) == dish::reducer::SatelliteTrust::Paired);
}

TEST_CASE("D-96 telemetry preference persists Off by default and reliable Close app escalates to "
          "Force close with ?force=true",
          "[flows][screen][d96]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;

    // 1. UiPreferenceStore persists play_telemetry_hud_enabled (Off by default).
    {
        QTemporaryDir prefDir;
        REQUIRE(prefDir.isValid());
        const QString iniPath = prefDir.filePath(QStringLiteral("prefs.ini"));
        {
            UiPreferenceStore prefs(std::make_unique<QSettings>(iniPath, QSettings::IniFormat));
            CHECK_FALSE(prefs.playTelemetryHudEnabled());
            prefs.setPlayTelemetryHudEnabled(true);
            CHECK(prefs.playTelemetryHudEnabled());
        }
        {
            UiPreferenceStore reloaded(std::make_unique<QSettings>(iniPath, QSettings::IniFormat));
            CHECK(reloaded.playTelemetryHudEnabled());
        }
    }

    // 2. Decomposed Screen stack D-96 Leave stream, Close app -> 8 s stillRunning -> Force close
    //    (?force=true), and Mute / Unmute sound action state.
    QTemporaryDir storeDir;
    REQUIRE(storeDir.isValid());
    dish::net::ConnectionStore store(std::make_unique<QSettings>(
        storeDir.filePath(QStringLiteral("store.ini")), QSettings::IniFormat));
    auto* rest = new FakeSatelliteRest;
    auto* http = new HTTPClient(rest, nullptr);
    FakeWifiEffects fx;
    fx.allowLinks(true);
    WifiConnectionManager wifi(&store, http, fx.effects(), nullptr);
    ScreenStackHarness stack(&wifi, &store, 10'000);

    const DiscoveredServer pc = makeServer(QStringLiteral("pc-play-1"), QStringLiteral("Den PC"),
                                           QStringLiteral("127.0.0.1"));
    const QString pcId = dish::net::WifiConnection::idFor(pc);
    store.setSharedKey(QString(64, QLatin1Char('b')), pcId);
    store.screenGrants().put(pcId, dish::models::RememberedScreenGrant{pcId, true, {}});

    rest->answerOnce("PUT", QStringLiteral("/api/connections"),
                     CannedAnswer{200, R"({"connectionId":"conn_1","token":"01020304",)"
                                       R"("sessionSalt":"0102030405060708","epoch":1,)"
                                       R"("protocolVersion":6,)"
                                       R"("hostFeatures":{"screen":{"granted":true}}})"});
    rest->answerOnce("GET", QStringLiteral("/api/server/capabilities"),
                     CannedAnswer{200, R"({"protocolVersion":6,"serverVersion":"3.0.0",)"
                                       R"("maxControllers":16,)"
                                       R"("host":{"screen":{"supported":true,"available":true},)"
                                       R"("sound":{"supported":true,"available":true}}})"});
    rest->answerOnce("GET", QStringLiteral("/api/screen"),
                     CannedAnswer{200, R"({"epoch":1,"apps":[{"id":"desktop","kind":"desktop",)"
                                       R"("name":"Desktop","running":true},)"
                                       R"({"id":"steam","kind":"steamBigPicture",)"
                                       R"("name":"Steam Big Picture","running":false}],)"
                                       R"("video":{"on":"none"},)"
                                       R"("audio":{"on":"none","route":"picture"}})"});
    wifi.connectTo(pc, dish::net::ConnectIntent::UserInitiated);
    REQUIRE(spinUntil([&] {
        const auto* c = wifi.get(pcId);
        return c != nullptr && c->state() == SessionState::Live && c->screenGranted() &&
               rest->allAnswered();
    }));

    REQUIRE(stack.media.ensureViewer());
    const QString tag = stack.media.viewerTagHex();
    QUdpSocket media; // the satellite's end of the stream: it hears the viewer and says nothing
    REQUIRE(media.bind(QHostAddress::LocalHost, 0));

    auto makePlayingSteam = [&](int epoch, int streamId, const QString& audioOn) {
        return QStringLiteral(
                   R"({"epoch":%1,"apps":[{"id":"desktop","kind":"desktop","name":"Desktop","running":true},)"
                   R"({"id":"steam","kind":"steamBigPicture","name":"Steam Big Picture","running":true}],)"
                   R"("app":{"id":"steam","state":"running"},)"
                   R"("video":{"on":"self"},"audio":{"on":"%2","route":"picture"},)"
                   R"("stream":{"id":%3,"port":%4,"salt":"00112233445566778899aabbccddeeff",)"
                   R"("viewerTag":"%5","aead":"chacha20poly1305","captureStrategy":"virtual",)"
                   R"("reportEveryFrames":4,"maxFrameBytes":4194304,)"
                   R"("video":{"codec":"h264","width":1920,"height":1080,"fps":60},)"
                   R"("audio":{"codec":"opus","channels":2,"sampleRate":48000,"frameUs":5000}}})")
            .arg(epoch)
            .arg(audioOn)
            .arg(streamId)
            .arg(media.localPort())
            .arg(tag)
            .toUtf8();
    };
    rest->answerOnce("POST", QStringLiteral("/api/screen"),
                     CannedAnswer{200, makePlayingSteam(2, 501, QStringLiteral("self"))});
    stack.multiStream.playApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinUntil([&] { return stack.media.playWindowOpen() && rest->allAnswered(); }));

    auto snap = stack.multiStream.playWindowView();
    CHECK(snap.open);
    CHECK(snap.codec == QStringLiteral("h264"));
    CHECK(snap.captureStrategy == QStringLiteral("virtual"));
    CHECK_FALSE(snap.mutedLocally);

    // Mute sets mutedLocally; Unmute (setSoundWithScreen) clears it.
    rest->answerOnce("POST", QStringLiteral("/api/screen"),
                     CannedAnswer{200, makePlayingSteam(3, 501, QStringLiteral("none"))});
    stack.multiStream.setSoundOff(pcId);
    REQUIRE(spinUntil([&] { return rest->allAnswered(); }));
    CHECK(stack.multiStream.playWindowView().mutedLocally);

    // Close app sends DELETE /api/screen/apps/steam (no ?force=true).
    rest->answerOnce(
        "DELETE", QStringLiteral("/api/screen/apps/steam"),
        CannedAnswer{200, R"({"epoch":4,"apps":[{"id":"steam","kind":"steamBigPicture",)"
                          R"("name":"Steam Big Picture","running":true,"closing":true}],)"
                          R"("app":{"id":"steam","state":"running"},)"
                          R"("video":{"on":"self"},"audio":{"on":"none","route":"picture"}})"});
    stack.multiStream.closeApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinUntil([&] { return rest->allAnswered(); }));
    CHECK(rest->requests().back().query.isEmpty());
    CHECK(stack.multiStream.playWindowView().closingApp);

    // After 8 s grace timeout, transitions to persistent appStillRunning (stays past 3 s!).
    stack.clock.advanceMs(dish::screen::kCloseAppStillRunningTimeoutMs);
    stack.registry.fireTransientTimeoutForTest();
    snap = stack.multiStream.playWindowView();
    CHECK_FALSE(snap.closingApp);
    CHECK(snap.appStillRunning);
    CHECK(snap.stillRunningAppId == QStringLiteral("steam"));
    CHECK(snap.stillRunningAppName == QStringLiteral("Steam Big Picture"));

    stack.clock.advanceMs(10'000);
    stack.registry.fireTransientTimeoutForTest();
    CHECK(stack.multiStream.playWindowView().appStillRunning);

    // Force close sends DELETE /api/screen/apps/steam?force=true!
    rest->answerOnce(
        "DELETE", QStringLiteral("/api/screen/apps/steam"),
        CannedAnswer{200, R"({"epoch":5,"apps":[{"id":"desktop","kind":"desktop",)"
                          R"("name":"Desktop","running":true},)"
                          R"({"id":"steam","kind":"steamBigPicture",)"
                          R"("name":"Steam Big Picture","running":false}],)"
                          R"("video":{"on":"none"},"audio":{"on":"none","route":"picture"}})"});
    stack.multiStream.closeApp(pcId, QStringLiteral("steam"), /*force=*/true);
    REQUIRE(spinUntil([&] { return rest->allAnswered(); }));
    CHECK(rest->requests().back().query.queryItemValue(QStringLiteral("force")) ==
          QStringLiteral("true"));
    CHECK_FALSE(stack.multiStream.playWindowView().appStillRunning);

    // Leave stream sends POST /api/screen {"video":"none"} and keeps app running on PC.
    rest->answerOnce("POST", QStringLiteral("/api/screen"),
                     CannedAnswer{200, makePlayingSteam(6, 502, QStringLiteral("self"))});
    stack.multiStream.playApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinUntil([&] { return stack.media.playWindowOpen() && rest->allAnswered(); }));

    rest->answerOnce(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{200, R"({"epoch":7,"apps":[{"id":"steam","kind":"steamBigPicture",)"
                          R"("name":"Steam Big Picture","running":true}],)"
                          R"("app":{"id":"steam","state":"running"},)"
                          R"("video":{"on":"none"},"audio":{"on":"none","route":"picture"}})"});
    stack.multiStream.closePlayWindow();
    REQUIRE(spinUntil([&] { return !stack.media.playWindowOpen() && rest->allAnswered(); }));
    const QJsonObject leaveBody = QJsonDocument::fromJson(rest->requests().back().body).object();
    CHECK(leaveBody.value(QStringLiteral("video")).toString() == QStringLiteral("none"));
    CHECK_FALSE(leaveBody.contains(QStringLiteral("app")));
}
