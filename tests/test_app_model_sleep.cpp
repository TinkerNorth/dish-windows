// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the PC's power does to a started model: its sessions, its discovery and
// its timers. The model's own monitor says each fact, so nothing here waits for
// a real suspend, a dark screen or a lock.

#include "app/AppModel.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/model/Protocol.h"
#include "core/reducer/KeepAwake.h"
#include "core/reducer/SleepCycle.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "IsolatedModel.h"
#include "Models/Models.h"
#include "Network/ConnectionStore.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "source/system/SleepMonitor.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QHostAddress>
#include <QString>
#include <QTcpServer>

#include <cstdint>
#include <memory>

using dish::net::SessionState;
using dish::reducer::KeepAwakeMode;
using dish::reducer::PowerFact;

namespace {

// A started model with its window in view, a page open that needs the finest timer, and a live
// session with one satellite.
class PlayingModel {
  public:
    PlayingModel() {
        dish::test::ensureApp();
        REQUIRE(satellite_.listen(QHostAddress::LocalHost, 0));
        dish::models::DiscoveredServer pc;
        pc.machineId = QStringLiteral("den-pc");
        pc.name = QStringLiteral("Den PC");
        pc.ip = QStringLiteral("127.0.0.1");
        pc.httpPort = satellite_.serverPort();
        id_ = pc.id();

        model_ = dish::test::isolatedModel(wifi_);
        model_->store()->remember(pc);
        model_->store()->setSharedKey(QString(64, QLatin1Char('1')), id_);
        model_->start();
        model_->setInputInspectionActive(true);
        letSatelliteAccept();
    }
    ~PlayingModel() { model_->store()->forget(id_); }
    PlayingModel(const PlayingModel&) = delete;
    PlayingModel& operator=(const PlayingModel&) = delete;
    PlayingModel(PlayingModel&&) = delete;
    PlayingModel& operator=(PlayingModel&&) = delete;

    dish::AppModel& model() { return *model_; }
    const QString& id() const { return id_; }
    dish::net::WifiConnection& session() { return *model_->wifi()->get(id_); }
    SessionState state() { return session().state(); }

    void say(PowerFact fact) { emit model_->sleepMonitor()->powerChanged(fact); }
    void sayLocked(bool locked) { emit model_->sleepMonitor()->sessionLockedChanged(locked); }

    // The satellite listens and never answers, so an attempt stays one until the test ends it.
    void letSatelliteAccept() {
        session().setSettledProtocolVersion(dish::proto::kProtocolVersionScreen, false);
        session().setScreenGrant(true, true, QString());
        const auto link = std::make_shared<dish::net::SatelliteClient>();
        session().markConnected(
            link, QStringLiteral("c1"), 1, false, [] {}, [](std::uint8_t) {}, [] {}, [] {});
        link->stopHeartbeat();
    }

    // Playing on as if nothing had happened.
    void requireUndisturbed() {
        CHECK(state() == SessionState::Live);
        CHECK(model_->isDiscoveryActive());
        CHECK(model_->isHighResTimerHeld());
    }

  private:
    QTcpServer satellite_;
    dish::test::FakeWifiEffects wifi_;
    std::unique_ptr<dish::AppModel> model_;
    QString id_;
};

// The PC that suspends just as Dish is quitting.
class SuspendsOnStop final : public dish::source::SleepMonitor {
  public:
    void start() override {}
    void stop() override { emit powerChanged(PowerFact::Suspending); }
};

} // namespace

TEST_CASE("model power: only a suspend stops anything, whatever keeps the PC awake",
          "[appmodel][sleep]") {
    PlayingModel playing;
    const auto mode = GENERATE(KeepAwakeMode::Off, KeepAwakeMode::WhileControllerActive,
                               KeepAwakeMode::WhileConnected);
    const bool keepDisplayAwake = GENERATE(false, true);
    playing.model().keepAwakeStore()->setMode(mode);
    playing.model().keepAwakeStore()->setKeepDisplayAwake(keepDisplayAwake);
    CAPTURE(static_cast<int>(mode), keepDisplayAwake);
    playing.requireUndisturbed();

    SECTION("a dark screen") {
        playing.say(PowerFact::DisplayOff);
        playing.requireUndisturbed();
        playing.say(PowerFact::DisplayOn);
        playing.requireUndisturbed();
    }
    SECTION("a locked session") {
        playing.sayLocked(true);
        playing.requireUndisturbed();
        playing.sayLocked(false);
        playing.requireUndisturbed();
    }
    SECTION("a suspend, and the resume") {
        playing.say(PowerFact::Suspending);
        // Done by the time Windows has its answer.
        CHECK(playing.state() == SessionState::Idle);
        CHECK_FALSE(playing.model().isDiscoveryActive());
        CHECK_FALSE(playing.model().isHighResTimerHeld());

        playing.say(PowerFact::Resumed);
        CHECK(playing.state() == SessionState::Linking);
        CHECK(playing.model().isDiscoveryActive());
        CHECK(playing.model().isHighResTimerHeld());
    }
}

TEST_CASE("model power: a lock and an unlock let go of the keys held on the other PC",
          "[appmodel][sleep]") {
    PlayingModel playing;
    int released = 0;
    QObject::connect(playing.model().powerBridge(),
                     &dish::composer::PowerLifecycleBridge::releaseDesktopInputRequested,
                     &playing.model(), [&released] { ++released; });
    playing.sayLocked(true);
    CHECK(released == 1);
    playing.sayLocked(false);
    CHECK(released == 2);
}

TEST_CASE("model power: the picture that was on screen comes back once the PC is reached again",
          "[appmodel][sleep]") {
    PlayingModel playing;
    auto* const media = playing.model().mediaSupervisor();
    media->openPlayWindowFor(playing.id());

    playing.say(PowerFact::Suspending);
    CHECK_FALSE(media->playWindowOpen());
    playing.say(PowerFact::Resumed);
    CHECK_FALSE(media->playWindowOpen());
    playing.letSatelliteAccept();
    CHECK(media->playWindowOpen());
    CHECK(media->playWindowPcId() == playing.id());
}

TEST_CASE("model power: a suspend that comes while the model goes away is left alone",
          "[appmodel][sleep][lifecycle]") {
    dish::test::ensureApp();
    dish::test::FakeWifiEffects wifi;
    auto model = dish::test::isolatedModel(wifi, std::make_unique<SuspendsOnStop>());
    model->start();
    model.reset();
    SUCCEED();
}
