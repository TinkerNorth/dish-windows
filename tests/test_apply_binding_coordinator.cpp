// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/ApplyBindingCoordinator.h"
#include "fakes/FakeClock.h"

#include <catch2/catch_test_macros.hpp>

#include <QHash>

#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using dish::composer::ApplyBindingCoordinator;
using dish::composer::ApplyBindingPort;
using dish::composer::ApplyBindingRequest;
using dish::models::ControllerSlot;
using dish::models::MoonlightBinding;
using dish::reducer::ApplyPhase;
using dish::reducer::PathChoice;
using dish::reducer::UsbPhase;
using dish::test::FakeClock;
using dish::test::FakeTimerScheduler;

namespace {

struct FakeApplyEnv {
    FakeClock clock{1000, 1'000'000ULL};
    FakeTimerScheduler scheduler{&clock};

    std::map<QString, ControllerSlot> slotMap;
    QHash<QString, QString> satBindings;
    std::map<QString, MoonlightBinding> moonBindings;
    std::map<std::pair<std::string, std::string>, int> types;
    std::map<std::string, std::string> touchpadModes;
    std::map<QString, bool> motion;
    std::map<QString, bool> rumble;
    std::map<QString, bool> mic;
    std::map<QString, bool> speaker;
    std::map<QString, QString> slotPaths;
    QString moonlightHostId = QStringLiteral("moon-1");
    QString moonlightRefusal;
    std::vector<QString> reattachedMoon;
    bool taskbarInFlight = false;
    std::vector<std::tuple<bool, QString, bool>> finished;

    ControllerSlot makeSlot(const QString& id, bool pathSupported = true,
                            PathChoice desired = PathChoice::Standard,
                            UsbPhase phase = UsbPhase::Routed) {
        ControllerSlot s;
        s.id = id;
        s.bindable = true;
        s.pathSupported = pathSupported;
        s.bluetooth = false;
        s.desiredPath = desired;
        s.pathPhase = phase;
        s.usbDirect = (phase == UsbPhase::Direct);
        return s;
    }

    ApplyBindingPort makePort() {
        ApplyBindingPort p;
        p.resolveSlotForBind = [this](const QString& id) {
            return slotMap.count(id) != 0U ? id : QString();
        };
        p.resolveLiveSlot = [this](const QString& id) {
            return slotMap.count(id) != 0U ? id : QString();
        };
        p.slotById = [this](const QString& id) -> std::optional<ControllerSlot> {
            const auto it = slotMap.find(id);
            if (it == slotMap.end()) { return std::nullopt; }
            return it->second;
        };
        p.isMoonlightHost = [this](const QString& id) { return id == moonlightHostId; };
        p.priorMoonlightBinding = [this](const QString& id) -> std::optional<MoonlightBinding> {
            const auto it = moonBindings.find(id);
            if (it == moonBindings.end()) { return std::nullopt; }
            return it->second;
        };
        p.satelliteBindings = [this] { return satBindings; };
        p.savedControllerType = [this](const std::string& cid,
                                       const std::string& sid) -> std::optional<int> {
            const auto it = types.find({cid, sid});
            if (it == types.end()) { return std::nullopt; }
            return it->second;
        };
        p.savedTouchpadMode = [this](const std::string& cid) -> std::optional<std::string> {
            const auto it = touchpadModes.find(cid);
            if (it == touchpadModes.end()) { return std::nullopt; }
            return it->second;
        };
        p.motionEnabled = [this](const QString& id) {
            const auto it = motion.find(id);
            return it == motion.end() ? true : it->second;
        };
        p.rumbleEnabled = [this](const QString& id) {
            const auto it = rumble.find(id);
            return it == rumble.end() ? true : it->second;
        };
        p.micEnabled = [this](const QString& id) {
            const auto it = mic.find(id);
            return it == mic.end() ? false : it->second;
        };
        p.speakerEnabled = [this](const QString& id) {
            const auto it = speaker.find(id);
            return it == speaker.end() ? true : it->second;
        };
        p.setSlotPath = [this](const QString& id, const QString& choice) {
            slotPaths[id] = choice;
            if (auto it = slotMap.find(id); it != slotMap.end()) {
                it->second.desiredPath =
                    choice == QLatin1String("direct") ? PathChoice::Direct : PathChoice::Standard;
            }
        };
        p.setControllerType = [this](const std::string& cid, const std::string& sid, int t) {
            types[{cid, sid}] = t;
        };
        p.clearControllerType = [this](const std::string& cid, const std::string& sid) {
            types.erase({cid, sid});
        };
        p.setTouchpadMode = [this](const std::string& cid, const std::string& m) {
            touchpadModes[cid] = m;
        };
        p.clearTouchpadMode = [this](const std::string& cid) { touchpadModes.erase(cid); };
        p.setMotionEnabled = [this](const QString& id, bool on) { motion[id] = on; };
        p.setRumbleEnabled = [this](const QString& id, bool on) { rumble[id] = on; };
        p.setMicEnabled = [this](const QString& id, bool on) { mic[id] = on; };
        p.setSpeakerEnabled = [this](const QString& id, bool on) { speaker[id] = on; };
        p.forgetAndUnbindMoonlight = [this](const QString& id) { moonBindings.erase(id); };
        p.rememberMoonlightAndReattach = [this](const MoonlightBinding& b) {
            moonBindings[b.slotId] = b;
            reattachedMoon.push_back(b.slotId);
        };
        p.applyMoonlightBinding = [this](const QString& sid, const QString& hid, int t) {
            moonBindings[sid] = MoonlightBinding{sid, hid, t, {}};
            return moonlightRefusal;
        };
        p.bindSatellite = [this](const QString& sid, const QString& cid) {
            satBindings[sid] = cid;
            if (auto it = slotMap.find(sid); it != slotMap.end()) {
                it->second.boundConnectionId = cid;
                dish::models::ConnectionSummary cs;
                cs.id = cid;
                cs.live = dish::models::LinkState::Connected;
                it->second.boundStatus = cs;
                it->second.controllerResult.reset();
                it->second.registering = true;
            }
        };
        p.unbindSatellite = [this](const QString& sid) {
            satBindings.remove(sid);
            if (auto it = slotMap.find(sid); it != slotMap.end()) {
                it->second.boundConnectionId.reset();
                it->second.boundStatus.reset();
                it->second.controllerResult.reset();
                it->second.registering = false;
            }
        };
        p.setTaskbarApplyInFlight = [this](bool inFlight) { taskbarInFlight = inFlight; };
        return p;
    }

    std::unique_ptr<ApplyBindingCoordinator> makeCoord() {
        auto c = std::make_unique<ApplyBindingCoordinator>(makePort(), &scheduler);
        QObject::connect(c.get(), &ApplyBindingCoordinator::applyFinished, c.get(),
                         [this](bool ok, const QString& reason, bool fellBack) {
                             finished.emplace_back(ok, reason, fellBack);
                         });
        return c;
    }
};

} // namespace

TEST_CASE("ApplyBindingCoordinator handles slotGone, path switch + bind confirm, and Direct "
          "timeout fallback",
          "[composer][apply]") {
    dish::test::ensureApp();
    FakeApplyEnv env;
    auto coord = env.makeCoord();

    // 1. Missing slot fails immediately with slotGone.
    ApplyBindingRequest req;
    req.slotId = QStringLiteral("missing");
    req.connectionId = QStringLiteral("sat-1");
    coord->apply(req);
    REQUIRE(env.finished.size() == 1U);
    CHECK(env.finished[0] ==
          std::tuple<bool, QString, bool>{false, QStringLiteral("slotGone"), false});

    // 2. Direct path switch -> claim settles -> binds Satellite -> host confirms.
    env.slotMap[QStringLiteral("pad-1")] = env.makeSlot(QStringLiteral("pad-1"));
    req.slotId = QStringLiteral("pad-1");
    req.connectionId = QStringLiteral("sat-1");
    req.type = 2;
    req.desiredPath = QStringLiteral("direct");
    req.motionOn = false;
    req.rumbleOn = true;
    req.touchpadMode = 2; // mouse
    req.micOn = true;
    req.speakerOn = false;
    coord->apply(req);

    CHECK(coord->inFlight());
    CHECK(coord->state().phase == ApplyPhase::SwitchingPath);
    CHECK(env.slotPaths[QStringLiteral("pad-1")] == QStringLiteral("direct"));
    CHECK(env.taskbarInFlight);

    // Simulate Direct claim settling with live poll rate.
    auto& pad = env.slotMap[QStringLiteral("pad-1")];
    pad.pathPhase = UsbPhase::Direct;
    pad.usbDirect = true;
    pad.liveRates.directPollHz = 250;
    env.clock.advanceMs(ApplyBindingCoordinator::kApplyTickMs);
    env.scheduler.fireAllDue();

    CHECK(coord->state().phase == ApplyPhase::Binding);
    CHECK(env.types[{"sat-1", "pad-1"}] == 2);
    CHECK(env.touchpadModes["sat-1"] == "mouse");
    CHECK(env.motion[QStringLiteral("pad-1")] == false);
    CHECK(env.mic[QStringLiteral("pad-1")] == true);
    CHECK(env.speaker[QStringLiteral("pad-1")] == false);
    CHECK(env.satBindings.value(QStringLiteral("pad-1")) == QStringLiteral("sat-1"));

    // Host accepts descriptor.
    pad.registering = false;
    pad.controllerResult = 0U;
    env.clock.advanceMs(ApplyBindingCoordinator::kApplyTickMs);
    env.scheduler.fireAllDue();

    CHECK_FALSE(coord->inFlight());
    CHECK_FALSE(env.taskbarInFlight);
    REQUIRE(env.finished.size() == 2U);
    CHECK(env.finished[1] == std::tuple<bool, QString, bool>{true, QString(), false});

    // 3. Direct path switch timeout (20 s) -> directFellBack = true -> binds Satellite and
    // succeeds.
    env.slotMap[QStringLiteral("pad-2")] = env.makeSlot(QStringLiteral("pad-2"));
    env.slotMap[QStringLiteral("pad-2")].pathPhase = UsbPhase::Claiming;
    req.slotId = QStringLiteral("pad-2");
    req.desiredPath = QStringLiteral("direct");
    coord->apply(req);
    REQUIRE(coord->state().phase == ApplyPhase::SwitchingPath);

    env.clock.advanceMs(ApplyBindingCoordinator::kPathBudgetMs);
    env.scheduler.fireAllDue();
    REQUIRE(coord->state().phase == ApplyPhase::Binding);
    CHECK(coord->state().directFellBack);

    env.slotMap[QStringLiteral("pad-2")].registering = false;
    env.slotMap[QStringLiteral("pad-2")].controllerResult = 0U;
    env.clock.advanceMs(ApplyBindingCoordinator::kApplyTickMs);
    env.scheduler.fireAllDue();

    REQUIRE(env.finished.size() == 3U);
    CHECK(env.finished[2] == std::tuple<bool, QString, bool>{true, QString(), true});
}

TEST_CASE("ApplyBindingCoordinator rolls back all 12 fields + displaced slot on cancel and handles "
          "Moonlight immediate apply",
          "[composer][apply]") {
    dish::test::ensureApp();
    FakeApplyEnv env;
    auto coord = env.makeCoord();

    // Set up pad-1 bound to sat-old, and pad-displaced bound to sat-new.
    env.slotMap[QStringLiteral("pad-1")] = env.makeSlot(QStringLiteral("pad-1"));
    env.slotMap[QStringLiteral("pad-displaced")] = env.makeSlot(QStringLiteral("pad-displaced"));
    env.satBindings[QStringLiteral("pad-1")] = QStringLiteral("sat-old");
    env.satBindings[QStringLiteral("pad-displaced")] = QStringLiteral("sat-new");
    env.types[{"sat-new", "pad-1"}] = 7;
    env.touchpadModes["sat-new"] = "pad";
    env.motion[QStringLiteral("pad-1")] = true;
    env.rumble[QStringLiteral("pad-1")] = false;
    env.mic[QStringLiteral("pad-1")] = false;
    env.speaker[QStringLiteral("pad-1")] = true;

    ApplyBindingRequest req;
    req.slotId = QStringLiteral("pad-1");
    req.connectionId = QStringLiteral("sat-new");
    req.type = 9;
    req.desiredPath = QStringLiteral("standard");
    req.motionOn = false;
    req.rumbleOn = true;
    req.touchpadMode = 0; // off
    req.micOn = true;
    req.speakerOn = false;
    coord->apply(req);

    REQUIRE(coord->state().phase == ApplyPhase::Binding);
    CHECK(env.types[{"sat-new", "pad-1"}] == 9);
    CHECK(env.touchpadModes["sat-new"] == "off");

    // Cancel while Binding -> rolls back every single modified field + restores prior & displaced!
    coord->cancel();
    CHECK_FALSE(coord->inFlight());
    CHECK_FALSE(env.taskbarInFlight);
    CHECK(env.types[{"sat-new", "pad-1"}] == 7);
    CHECK(env.touchpadModes["sat-new"] == "pad");
    CHECK(env.motion[QStringLiteral("pad-1")] == true);
    CHECK(env.rumble[QStringLiteral("pad-1")] == false);
    CHECK(env.mic[QStringLiteral("pad-1")] == false);
    CHECK(env.speaker[QStringLiteral("pad-1")] == true);
    CHECK(env.satBindings.value(QStringLiteral("pad-1")) == QStringLiteral("sat-old"));
    CHECK(env.satBindings.value(QStringLiteral("pad-displaced")) == QStringLiteral("sat-new"));
    REQUIRE(env.finished.size() == 1U);
    CHECK(env.finished[0] ==
          std::tuple<bool, QString, bool>{false, QStringLiteral("cancelled"), false});

    // Moonlight immediate apply (no path switch): propagates empty or non-empty refusal token.
    req.connectionId = env.moonlightHostId;
    req.rumbleOn = true;
    env.moonlightRefusal = QStringLiteral("hostFull");
    coord->apply(req);
    REQUIRE(env.finished.size() == 2U);
    CHECK(env.finished[1] ==
          std::tuple<bool, QString, bool>{false, QStringLiteral("hostFull"), false});

    env.moonlightRefusal.clear();
    coord->apply(req);
    REQUIRE(env.finished.size() == 3U);
    CHECK(env.finished[2] == std::tuple<bool, QString, bool>{true, QString(), false});
}
