// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which controller plays on which PC, and what the PC is told about it.
//
// The SatelliteClient receive threads read the bindings to find the slot a
// feedback message belongs to, while the UI thread binds and unbinds. Unguarded,
// the reader copies a table the writer is freeing, and the debug heap aborts this
// test.

#include "Network/ConnectionHub.h"

#include "Models/Models.h"
#include "Network/WifiConnection.h"
#include "SatelliteRun.h"
#include "core/model/Protocol.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QHash>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>

using dish::net::ConnectIntent;
using dish::net::ConnectionHub;
using dish::test::SatelliteRun;

namespace {

constexpr int kRebinds = 500;
const QString kSlot = QStringLiteral("sdl:3");
const QString kSatellite = QStringLiteral("mid:m1");
const QString kOtherSatellite = QStringLiteral("mid:m2");

// The PC as the manager holds it once somebody asked for it, whether or not it answers.
void askFor(SatelliteRun& run, const QString& name, const QString& machineId, const QString& ip) {
    run.manager.connectTo(dish::test::satelliteNamed(name, machineId, ip),
                          ConnectIntent::UserInitiated);
}

bool holds(SatelliteRun& run, const QString& connectionId, const QString& slotId) {
    return run.manager.get(connectionId)->descriptorFor(slotId).has_value();
}

bool isAPublishedTable(const QHash<QString, QString>& bindings) {
    const bool unbound = bindings.isEmpty();
    const bool bound = bindings.size() == 1 && bindings.value(kSlot) == kSatellite;
    return unbound || bound;
}

// A receive thread's side: read until the UI thread is done, counting any table
// that is neither of the two the UI thread ever published.
void readUntilDone(const ConnectionHub& hub, const std::atomic<bool>& done,
                   std::atomic<int>& unpublished) {
    while (!done.load()) {
        if (!isAPublishedTable(hub.bindings())) { ++unpublished; }
    }
}

} // namespace

TEST_CASE("a receive thread reading the bindings while the UI thread rebinds sees whole tables",
          "[hub][threads]") {
    SatelliteRun h;
    std::atomic<bool> done{false};
    std::atomic<int> unpublished{0};
    std::thread receiver(readUntilDone, std::cref(h.hub), std::cref(done), std::ref(unpublished));

    for (int i = 0; i < kRebinds; ++i) {
        h.hub.bind(kSlot, kSatellite);
        h.hub.unbind(kSlot);
    }
    done.store(true);
    receiver.join();

    CHECK(unpublished.load() == 0);
}

TEST_CASE("ConnectionHub binds multiple controllers to the same PC without evicting prior slots",
          "[hub][multipad]") {
    SatelliteRun h;
    const QString slot0 = QStringLiteral("sdl:0");
    const QString slot1 = QStringLiteral("sdl:1");
    const QString slot2 = QStringLiteral("sdl:2");

    h.hub.bind(slot0, kSatellite);
    h.hub.bind(slot1, kSatellite);
    const auto table = h.hub.bindings();
    CHECK(table.size() == 2);
    CHECK(table.value(slot0) == kSatellite);
    CHECK(table.value(slot1) == kSatellite);

    // Batched multi-slot bind assigns all slots atomically.
    h.hub.bindBatch({slot0, slot1, slot2}, kSatellite);
    const auto batched = h.hub.bindings();
    CHECK(batched.size() == 3);
    CHECK(batched.value(slot0) == kSatellite);
    CHECK(batched.value(slot1) == kSatellite);
    CHECK(batched.value(slot2) == kSatellite);
}

TEST_CASE("hub: a controller that moves to another PC leaves the one it was on", "[hub]") {
    const QStringList moved = GENERATE(QStringList{kSlot}, QStringList{kSlot, "sdl:4"});
    SatelliteRun h;
    askFor(h, QStringLiteral("Study PC"), QStringLiteral("m1"), QStringLiteral("10.0.0.1"));
    askFor(h, QStringLiteral("Den PC"), QStringLiteral("m2"), QStringLiteral("10.0.0.2"));
    h.hub.bindBatch({kSlot, QStringLiteral("sdl:4"), QStringLiteral("sdl:5")}, kSatellite);

    h.hub.bindBatch(moved, kOtherSatellite);
    for (const QString& slotId : moved) {
        CHECK_FALSE(holds(h, kSatellite, slotId));
        CHECK(holds(h, kOtherSatellite, slotId));
        CHECK(h.hub.boundConnection(slotId)->id == kOtherSatellite);
    }
    CHECK(holds(h, kSatellite, QStringLiteral("sdl:5")));
    CHECK(h.hub.boundSlotsFor(kOtherSatellite) == moved);

    h.hub.bind(kSlot, kSatellite);
    CHECK(holds(h, kSatellite, kSlot));
    CHECK_FALSE(holds(h, kOtherSatellite, kSlot));
}

TEST_CASE("hub: an unbound controller leaves its PC, and plays on none", "[hub]") {
    SatelliteRun h;
    askFor(h, QStringLiteral("Study PC"), QStringLiteral("m1"), QStringLiteral("10.0.0.1"));
    h.hub.bind(kSlot, kSatellite);
    REQUIRE(holds(h, kSatellite, kSlot));

    h.hub.unbind(kSlot);
    CHECK_FALSE(holds(h, kSatellite, kSlot));
    CHECK_FALSE(h.hub.boundConnection(kSlot).has_value());

    // Nothing to do, so nothing to say.
    int changes = 0;
    QObject::connect(&h.hub, &ConnectionHub::changed, &h.hub, [&changes] { ++changes; });
    h.hub.unbind(kSlot);
    h.hub.bindBatch({}, kSatellite);
    CHECK(changes == 0);
}

TEST_CASE("hub: a PC without a name goes by its address", "[hub]") {
    SatelliteRun h;
    askFor(h, {}, QStringLiteral("m1"), QStringLiteral("10.0.0.1"));
    REQUIRE(h.hub.summary(kSatellite).has_value());
    CHECK(h.hub.summary(kSatellite)->label == QStringLiteral("10.0.0.1"));
}

// ── What a PC is told about a controller ────────────────────────────────────

TEST_CASE("hub: the PC is told of what the controller has, each thing for itself",
          "[hub][descriptor]") {
    namespace proto = dish::proto;
    using Answer = std::function<bool(const QString&)>;
    struct Row {
        void (ConnectionHub::*install)(Answer);
        std::uint16_t cap;
    };
    const auto row =
        GENERATE(Row{&ConnectionHub::setLightbarCapabilityFn, proto::kCapLightbar},
                 Row{&ConnectionHub::setMotionCapabilityFn, proto::kCapMotion},
                 Row{&ConnectionHub::setRumbleCapabilityFn, proto::kCapRumble},
                 Row{&ConnectionHub::setTriggerEffectsCapabilityFn, proto::kCapTriggerEffects},
                 Row{&ConnectionHub::setPlayerLedsCapabilityFn, proto::kCapPlayerLeds},
                 Row{&ConnectionHub::setMicCapabilityFn, proto::kCapMic},
                 Row{&ConnectionHub::setSpeakerCapabilityFn, proto::kCapSpeaker},
                 Row{&ConnectionHub::setHapticAudioCapabilityFn, proto::kCapHapticAudio},
                 Row{&ConnectionHub::setExtendedButtonsCapabilityFn, proto::kCapExtendedButtons});
    SatelliteRun h;
    askFor(h, QStringLiteral("Study PC"), QStringLiteral("m1"), QStringLiteral("10.0.0.1"));
    const auto capsOf = [&h](const QString& slotId) {
        h.hub.bind(slotId, kSatellite);
        return h.manager.get(kSatellite)->descriptorFor(slotId)->caps;
    };
    const std::uint16_t whatEveryPadHas = capsOf(QStringLiteral("before"));
    CHECK((whatEveryPadHas & row.cap) == 0);

    (h.hub.*row.install)([](const QString& slotId) { return slotId == kSlot; });
    CHECK(capsOf(kSlot) == (whatEveryPadHas | row.cap));
    CHECK(capsOf(QStringLiteral("another")) == whatEveryPadHas);
}

TEST_CASE("hub: the PC is told the controller's type and what its touchpad is for",
          "[hub][descriptor]") {
    namespace proto = dish::proto;
    SatelliteRun h;
    askFor(h, QStringLiteral("Study PC"), QStringLiteral("m1"), QStringLiteral("10.0.0.1"));
    h.hub.bind(kSlot, kSatellite);
    const auto plain = h.manager.get(kSatellite)->descriptorFor(kSlot);
    CHECK(plain->type == proto::kControllerTypeXbox);
    CHECK(plain->touchpadMode == proto::kTouchpadModeOff);

    h.hub.setControllerTypeFn([](const QString&) { return proto::kControllerTypePlayStation; });
    h.hub.setTouchpadModeFn([](const QString&) { return proto::kTouchpadModeMouse; });
    h.hub.bind(kSlot, kSatellite);
    const auto sony = h.manager.get(kSatellite)->descriptorFor(kSlot);
    CHECK(sony->type == proto::kControllerTypePlayStation);
    CHECK(sony->touchpadMode == proto::kTouchpadModeMouse);
}
