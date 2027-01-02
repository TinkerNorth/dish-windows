// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the controller cards, the binding cards and a controller's page read.

#include "qml/ControllerCardMaps.h"

#include "Input/JoystickMapping.h"
#include "Input/SDLGamepadBridge.h"
#include "MapDifference.h"
#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "composer/ConnectionsComposer.h"
#include "core/model/Protocol.h"
#include "core/reducer/DirectClaimFailure.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/SatelliteLinkState.h"
#include "core/reducer/UsbPathMachine.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace {

namespace proto = dish::proto;
using dish::composer::ConnectionRow;
using dish::models::ControllerSlot;
using dish::models::LinkState;
using dish::qml::BindingCardInput;
using dish::qml::ControllerCardInput;
using dish::qml::SlotDetailInput;
using dish::reducer::DirectClaimFailure;
using dish::reducer::PathChoice;
using dish::reducer::UiLinkState;
using dish::reducer::UsbPhase;
using dish::test::whatMoves;
using Device = dish::input::SDLGamepadBridge::Device;

const QString kStudyPc = QStringLiteral("mid:m1");
const QString kXboxPlace =
    QStringLiteral("guid:030000005e0400008e02000000007200/xinput:1"); // the second Xbox pad

QString text(const QVariantMap& map, const char* key) {
    return map.value(QLatin1String(key)).toString();
}

QStringList ids(const QVariantList& items) {
    QStringList out;
    for (const QVariant& item : items) { out.append(text(item.toMap(), "id")); }
    return out;
}

// The slot's PC is connected and answered `result` about the controller.
void answered(ControllerSlot& slot, std::optional<std::uint8_t> result) {
    slot.boundStatus.emplace();
    slot.boundStatus->live = LinkState::Connected;
    slot.controllerResult = result;
}

} // namespace

// ── The remap page's names ──────────────────────────────────────────────────

TEST_CASE("controller maps: every control the remap page shows can be assigned by the same name",
          "[maps][controllers][remap]") {
    dish::input::JoystickRemap remap;
    for (std::size_t i = 0; i < remap.buttons.size(); ++i) {
        remap.buttons[i] = 40 + static_cast<int>(i);
    }
    remap.leftStickX = 1;
    remap.leftStickY = 2;
    remap.rightStickX = 3;
    remap.rightStickY = 4;
    remap.leftTrigger = {dish::input::TriggerSourceKind::Button, 5};
    remap.rightTrigger = {dish::input::TriggerSourceKind::Axis, 6};
    remap.hatIndex = 7;
    remap.invertLeftY = false;
    QVariantMap shown = dish::qml::buildSlotRemapMap(remap);
    CHECK(shown.take(QStringLiteral("hatIndex")) == 7);
    CHECK_FALSE(shown.take(QStringLiteral("invertLeftY")).toBool());
    CHECK(shown.take(QStringLiteral("invertRightY")).toBool());

    QSet<int> targets;
    QSet<QString> sources;
    for (auto it = shown.cbegin(); it != shown.cend(); ++it) {
        const auto target = dish::qml::remapTargetFromString(it.key());
        CAPTURE(it.key().toStdString());
        REQUIRE(target.has_value());
        targets.insert(static_cast<int>(*target));
        const QVariantMap trigger = it.value().toMap();
        sources.insert(trigger.isEmpty() ? it.value().toString()
                                         : text(trigger, "kind") + text(trigger, "index"));
    }
    CHECK(targets.size() == 20);
    CHECK(sources.size() == 20); // no two controls read one source
    CHECK(sources.contains(QStringLiteral("button5")));
    CHECK(sources.contains(QStringLiteral("axis6")));
    CHECK_FALSE(dish::qml::remapTargetFromString(QStringLiteral("hatIndex")).has_value());
}

// ── Which pad a slot is ─────────────────────────────────────────────────────

TEST_CASE("controller maps: a pad is counted among the wired ones of its model",
          "[maps][controllers][identity]") {
    const auto device = [](const char* id, int vendorId, bool isBluetooth = false) {
        Device d;
        d.id = QLatin1String(id);
        d.vendorId = vendorId;
        d.productId = 0x0CE6;
        d.bluetooth = isBluetooth;
        return d;
    };
    const QList<Device> pads = {device("sdl:0", 0x054C), device("sdl:1", 0x054C, true),
                                device("sdl:2", 0x045E), device("sdl:3", 0x054C),
                                device("sdl:4", 0)};
    const auto unitOf = [&pads](const char* id) {
        return dish::qml::computeSdlUnitKey(pads, QLatin1String(id), 0x054C, 0x0CE6);
    };
    CHECK(unitOf("sdl:0") == 0);
    CHECK(unitOf("sdl:3") == 1);
    CHECK(unitOf("sdl:1") == -1); // over Bluetooth there is no twin on USB
    CHECK(unitOf("sdl:2") == -1);

    const auto modelOf = [&pads](const char* id) {
        return dish::qml::resolveSlotVidPid(pads, QLatin1String(id));
    };
    CHECK(modelOf("sdl:2") == std::make_pair(0x045E, 0x0CE6));
    CHECK_FALSE(modelOf("sdl:4").has_value()); // the driver did not say
    CHECK_FALSE(modelOf("sdl:9").has_value());
    const QString direct = QString::fromStdString(dish::reducer::directSlotId({0x054C, 0x0CE6}));
    CHECK(modelOf(direct.toLatin1().constData()) == std::make_pair(0x054C, 0x0CE6));
}

TEST_CASE("controller maps: a touchpad reaches a Moonlight host where both ends have one",
          "[maps][controllers][moonlight]") {
    ControllerSlot slot;
    slot.capabilities.hasTouchpad = true;
    slot.capabilities.batteryLevel = 80;
    const auto routing = [&slot](int device, const std::optional<std::string>& pick = {}) {
        return dish::qml::moonlightTouchpadRoutingOf(&slot, device, pick);
    };
    CHECK(dish::qml::moonlightPadFactsOf(&slot).touchpad);
    CHECK(dish::qml::moonlightPadFactsOf(&slot).battery);
    CHECK_FALSE(dish::qml::moonlightPadFactsOf(nullptr).touchpad);
    CHECK(routing(dish::models::kMoonlightDevicePlayStation) == QStringLiteral("pad"));
    CHECK(routing(dish::models::kMoonlightDevicePlayStation, "off") == QStringLiteral("off"));
    CHECK(routing(dish::models::kMoonlightDeviceXbox) == QStringLiteral("off"));
    slot.capabilities.hasTouchpad = false;
    CHECK(routing(dish::models::kMoonlightDevicePlayStation) == QStringLiteral("off"));
}

// ── Menus ───────────────────────────────────────────────────────────────────

TEST_CASE("controller maps: the menus name every action they offer", "[maps][controllers][menu]") {
    CHECK(ids(dish::qml::buildControllerContextMenuItems(true, true, true, false, true, false,
                                                         false)) ==
          QStringList{"open", "switchToDirect", "openBinding", "unbind"});
    CHECK(ids(dish::qml::buildControllerContextMenuItems(true, false, true, false, false, false,
                                                         false)) == QStringList{"open", "bind"});
    for (const char* fix : {"pair", "reconnect", "switchToDirect", "allow", "seeWhy", "seeAll",
                            "bindElsewhere", "tryAgain"}) {
        CHECK(ids(dish::qml::buildBindingContextMenuItems(QLatin1String(fix))) ==
              QStringList{"open", QLatin1String(fix), "editBinding", "unbind"});
    }
    CHECK(ids(dish::qml::buildBindingContextMenuItems(QStringLiteral("switch"))) ==
          QStringList{"open", "switchToDirect", "editBinding", "unbind"});
    const auto plain = dish::qml::buildBindingContextMenuItems({});
    CHECK(ids(plain) == QStringList{"open", "editBinding", "unbind"});
    CHECK(plain.last().toMap().value(QStringLiteral("destructive")).toBool());
}

// ── Binding cards ───────────────────────────────────────────────────────────

TEST_CASE("controller maps: a satellite binding's card names the first thing that is wrong",
          "[maps][controllers][binding]") {
    ConnectionRow pc;
    pc.live = UiLinkState::Connected;
    pc.trust = dish::reducer::SatelliteTrust::Paired;
    // The binding streams, until `change` takes something away.
    const auto card = [&pc](const std::function<void(BindingCardInput&, ConnectionRow&)>& change) {
        BindingCardInput in;
        ConnectionRow row = pc;
        in.satRow = &row;
        in.slot.verifiedModel = true;
        answered(in.slot, proto::kApplyOk);
        change(in, row);
        const QVariantMap out = dish::qml::buildBindingCard(in);
        return (text(out, "statusKey") + QLatin1Char('/') + text(out, "fixToken") +
                text(out, "primaryToken"))
            .toStdString();
    };
    CHECK(card([](auto&, auto&) {}) == "streaming/");
    CHECK(card([](auto& in, auto&) { in.slot.boundStatus.reset(); }) == "waitingPc/");
    CHECK(card([](auto& in, auto&) { answered(in.slot, {}); }) == "checking/");
    CHECK(card([](auto& in, auto&) { in.slot.registering = true; }) == "checking/");
    CHECK(card([](auto& in, auto&) { in.slot.waitingForController = true; }) ==
          "waitingController/");
    CHECK(card([](auto& in, auto&) { answered(in.slot, proto::kApplyNoSlots); }) ==
          "pcFull/bindElsewhere");
    CHECK(card([](auto&, auto& row) { row.serverBusy = true; }) == "pcFull/bindElsewhere");
    CHECK(card([](auto&, auto& row) { row.backendAvailable = false; }) == "failed/tryAgain");
    CHECK(card([](auto& in, auto&) { answered(in.slot, proto::kApplyBackendUnavailable); }) ==
          "failed/tryAgain");
    CHECK(card([](auto& in, auto&) { answered(in.slot, proto::kApplyReplugFailed); }) ==
          "failed/tryAgain");
    CHECK(card([](auto&, auto& row) { row.live = UiLinkState::Unstable; }) ==
          "stoppedResponding/reconnect");
    CHECK(card([](auto&, auto& row) {
              row.live = UiLinkState::Stale;
              row.trust = dish::reducer::SatelliteTrust::Refused;
          }) == "needsPairing/pair");
    CHECK(card([](auto&, auto& row) {
              row.live = UiLinkState::Found;
              row.trust = dish::reducer::SatelliteTrust::NotPaired;
          }) == "notPaired/pair");
    CHECK(card([](auto&, auto& row) {
              row.live = UiLinkState::Saved;
              row.trust = dish::reducer::SatelliteTrust::NotPaired;
          }) == "notPaired/pair");
    CHECK(card([](auto& in, auto&) { in.slot.directFailure = DirectClaimFailure::Busy; }) ==
          "cantRead/");
    CHECK(card([](auto& in, auto&) {
              in.slot.usbDirect = true;
              in.slot.desiredPath = PathChoice::Direct;
              in.slot.liveRates.directPollHz = 1000;
              in.slot.verifiedModel = false;
          }) == "layoutGuessed/");
    CHECK(card([](auto& in, auto&) { in.directProblemCount = 2; }) == "problemDirect/switch");
    CHECK(card([](auto& in, auto&) { in.mouseOffProblem = true; }) == "problemMouseOff/");
    CHECK(card([](auto& in, auto&) {
              in.directProblemCount = 1;
              in.mouseOffProblem = true;
          }) == "problems/seeAll");
}

TEST_CASE("controller maps: a Moonlight binding's card follows the session of its host",
          "[maps][controllers][binding][moonlight]") {
    const auto card = [](const char* session,
                         const std::function<void(ControllerSlot&)>& change = {}) {
        BindingCardInput in;
        in.isMoonlight = true;
        in.moonlightSessionState = QLatin1String(session);
        if (change) { change(in.slot); }
        const QVariantMap out = dish::qml::buildBindingCard(in);
        return (text(out, "statusKey") + QLatin1Char('/') + text(out, "fixToken") +
                text(out, "primaryToken"))
            .toStdString();
    };
    CHECK(card("live") == "streaming/");
    CHECK(card("joining") == "checking/");
    CHECK(card("remembered") == "waitingPc/");
    CHECK(card("refused") == "failed/tryAgain");
    CHECK(card("setupFailed") == "failed/tryAgain");
    CHECK(card("notPaired") == "notPaired/pair");
    CHECK(card("trustLost") == "needsPairing/pair");
    CHECK(card("hostReplaced") == "needsPairing/pair");
    CHECK(card("dropped") == "stoppedResponding/reconnect");
    CHECK(card("endedByHost") == "stoppedResponding/reconnect");
    CHECK(card("hostFull") == "pcFull/bindElsewhere");
    CHECK(card("live", [](ControllerSlot& s) { s.directFailure = DirectClaimFailure::Dropped; }) ==
          "cantRead/");
    CHECK(card("remembered", [](ControllerSlot& s) { s.waitingForController = true; }) ==
          "waitingController/");
    CHECK(card("live", [](ControllerSlot& s) {
              s.usbDirect = true;
              s.desiredPath = PathChoice::Direct;
              s.liveRates.directPollHz = 1000;
          }) == "layoutGuessed/");

    const auto emulates = [](int type) {
        BindingCardInput in;
        in.isMoonlight = true;
        in.moonlightBindingType = type;
        return text(dish::qml::buildBindingCard(in), "emulateToken");
    };
    CHECK(emulates(dish::models::kMoonlightDeviceAuto) == QStringLiteral("auto"));
    CHECK(emulates(dish::models::kMoonlightDeviceXbox) == QStringLiteral("xbox"));
    CHECK(emulates(dish::models::kMoonlightDevicePlayStation) == QStringLiteral("playstation"));
    CHECK(emulates(dish::models::kMoonlightDeviceNintendo) == QStringLiteral("nintendo"));
}

TEST_CASE("controller maps: a pad charging on its cable shows no level over Bluetooth",
          "[maps][controllers][battery]") {
    constexpr std::uint8_t kWired = 4;
    ControllerSlot slot;
    slot.capabilities.batteryLevel = 40;
    slot.capabilities.batteryStatus = kWired;
    const auto level = [&slot] {
        BindingCardInput binding;
        binding.slot = slot;
        ControllerCardInput card;
        card.slot = slot;
        const int shown =
            dish::qml::buildControllerCard(card).value(QStringLiteral("batteryLevel")).toInt();
        CHECK(dish::qml::buildBindingCard(binding).value(QStringLiteral("batteryLevel")) == shown);
        return shown;
    };
    CHECK(level() == 40);
    slot.bluetooth = true;
    CHECK(level() == 255);
}

// ── Controller cards ────────────────────────────────────────────────────────

TEST_CASE("controller maps: a controller's card names its own state, whatever it is bound to",
          "[maps][controllers][card]") {
    const auto card = [](const std::function<void(ControllerCardInput&)>& change) {
        ControllerCardInput in;
        change(in);
        const QVariantMap out = dish::qml::buildControllerCard(in);
        return (text(out, "statusKey") + QLatin1Char('/') + text(out, "statusFixToken"))
            .toStdString();
    };
    const auto wired = [](ControllerCardInput& in) { in.slot.pathSupported = true; };
    CHECK(card([](auto&) {}) == "connected/");
    CHECK(card(wired) == "directAvailable/switch");
    CHECK(card([&](auto& in) {
              wired(in);
              in.directProblemCount = 1;
          }) == "needsDirect/switch");
    CHECK(card([&](auto& in) {
              wired(in);
              in.slot.bluetooth = true;
          }) == "connected/");
    CHECK(card([](auto& in) { in.slot.waitingForController = true; }) == "notConnected/");
    CHECK(card([](auto& in) { in.slot.usbDirect = true; }) == "layoutGuessed/");
    CHECK(card([](auto& in) { in.slot.directFailure = DirectClaimFailure::Busy; }) == "cantRead/");
}

TEST_CASE("controller maps: a controller's card says how its binding does",
          "[maps][controllers][card]") {
    ConnectionRow pc;
    const auto binding = [&pc](const std::function<void(ControllerCardInput&)>& change) {
        ControllerCardInput in;
        in.boundConnectionId = kStudyPc;
        in.satRow = &pc;
        change(in);
        return text(dish::qml::buildControllerCard(in), "bindingStateToken").toStdString();
    };
    CHECK(binding([](auto& in) { in.boundConnectionId.clear(); }) == "notBound");
    CHECK(binding([](auto&) {}) == "waiting");
    CHECK(binding([](auto& in) { answered(in.slot, {}); }) == "checking");
    CHECK(binding([](auto& in) { answered(in.slot, proto::kApplyOk); }) == "streaming");
    pc.backendAvailable = false;
    CHECK(binding([](auto& in) { answered(in.slot, proto::kApplyOk); }) == "waiting");

    const auto moonlight = [&binding](const char* session) {
        return binding([session](auto& in) {
            in.isMoonlight = true;
            in.moonlightSessionState = QLatin1String(session);
        });
    };
    CHECK(moonlight("live") == "streaming");
    CHECK(moonlight("appsLoading") == "checking");
    CHECK(moonlight("remembered") == "waiting");
}

TEST_CASE("controller maps: a controller's card lists what the pad can do on the way it is read",
          "[maps][controllers][card]") {
    using In = ControllerCardInput;
    const auto says = [](const auto& change) {
        return whatMoves(&dish::qml::buildControllerCard, change);
    };
    CHECK(says([](In& in) { in.hasTriggerRumble = true; }) == R"({"supportsRumble":true})");
    CHECK(says([](In& in) { in.hasHapticSink = true; }) == R"({"supportsRumble":true})");
    CHECK(says([](In& in) { in.hasTriggerEffects = true; }) ==
          R"({"supportsTriggerEffects":true})");
    CHECK(says([](In& in) { in.hasMic = true; }) == R"({"supportsMic":true})");
    CHECK(says([](In& in) { in.hasSpeaker = true; }) == R"({"supportsSpeaker":true})");
    CHECK(says([](In& in) {
              in.hasMic = true;
              in.hasSpeaker = true;
              in.slot.bluetooth = true;
          }) == R"({"bluetooth":true})");
    CHECK(says([](In& in) { in.slot.pathPhase = UsbPhase::NeedsReplug; }) ==
          R"({"pathPhase":"needsReplug"})");
    CHECK(says([](In& in) { in.slot.pathPhase = UsbPhase::Claiming; }) ==
          R"({"claimInProgress":true,"pathPhase":"claiming"})");
    CHECK(says([](In& in) { in.slot.directFailure = DirectClaimFailure::Dropped; }) ==
          R"({"directFailure":"dropped","statusKey":"cantRead"})");
    CHECK(says([](In& in) { in.slot.desiredPath = PathChoice::Direct; }) ==
          R"({"claimInProgress":true,"desiredPath":"direct"})");
}

// ── A controller's page ─────────────────────────────────────────────────────

TEST_CASE(
    "controller maps: a controller's page says for which Xbox pad a Moonlight binding is saved",
    "[maps][controllers][detail][pad-identity]") {
    const auto savedFor = [](bool isMoonlight, const QString& identity) {
        SlotDetailInput in;
        in.isMoonlight = isMoonlight;
        in.boundConnectionId = QStringLiteral("ml:ip:192.0.2.20");
        in.slot.padIdentity = identity;
        return dish::qml::buildSlotDetail(in)
            .value(QStringLiteral("savedForXboxController"))
            .toInt();
    };
    CHECK(savedFor(true, kXboxPlace) == 2);
    CHECK(savedFor(true, QStringLiteral("guid:03/serial:a1b2")) == 0); // that pad, wherever it is
    CHECK(savedFor(true, {}) == 0);
    CHECK(savedFor(false, kXboxPlace) == 0); // a satellite binding ends with the run
}

TEST_CASE("controller maps: a controller's page has each fact of its slot in its own place",
          "[maps][controllers][detail]") {
    using In = SlotDetailInput;
    const auto says = [](const auto& change) {
        return whatMoves(&dish::qml::buildSlotDetail, change);
    };
    CHECK(says([](In& in) { in.boundConnectionId = kStudyPc; }) ==
          R"({"bound":true,"boundConnectionId":"mid:m1","boundHostKind":"satellite",)"
          R"("touchpadMode":""})");
    CHECK(says([](In& in) {
              in.boundConnectionId = kStudyPc;
              in.touchpadMode = QStringLiteral("mouse");
              in.isMoonlight = true;
          }) == R"({"bound":true,"boundConnectionId":"mid:m1","boundHostKind":"moonlight",)"
                R"("savedBindingNote":"Saved for this controller slot, not for this controller",)"
                R"("touchpadMode":"mouse"})");
    CHECK(says([](In& in) { in.boundLabel = QStringLiteral("Study PC"); }) ==
          R"({"boundLabel":"Study PC"})");
    CHECK(says([](In& in) { in.boundLive = true; }) == R"({"boundLive":true})");
    CHECK(says([](In& in) { in.slot.id = QStringLiteral("sdl:0"); }) ==
          R"({"resolvedSlotId":"sdl:0","slotId":"sdl:0"})");
    CHECK(says([](In& in) { in.slot.desiredPath = PathChoice::Direct; }) ==
          R"({"desiredPath":"direct"})");
    CHECK(says([](In& in) { in.hasTriggerRumble = true; }) == R"({"hasTriggerRumble":true})");
    CHECK(says([](In& in) { in.hasMic = true; }) == R"({"hasMic":true})");
    CHECK(says([](In& in) { in.micOn = true; }) == R"({"micOn":true})");
    CHECK(says([](In& in) { in.motionOn = false; }) == R"({"motionOn":false})");
    CHECK(says([](In& in) { in.rumbleOn = false; }) == R"({"rumbleOn":false})");
    CHECK(says([](In& in) { in.lightbarOn = false; }) == R"({"lightbarOn":false})");
    CHECK(says([](In& in) { in.speakerOn = false; }) == R"({"speakerOn":false})");
    CHECK(says([](In& in) { in.trackpadPick = QStringLiteral("stick"); }) ==
          R"({"trackpadPick":"stick"})");

    // A refusal can be tried again; an answer that is still to come, or a Moonlight host, cannot.
    for (const auto result :
         {proto::kApplyNoSlots, proto::kApplyBackendUnavailable, proto::kApplyReplugFailed}) {
        CHECK(says([result](In& in) { answered(in.slot, result); }) ==
              R"({"canRetryBinding":true})");
        CHECK(says([result](In& in) {
                  answered(in.slot, result);
                  in.isMoonlight = true;
              }) == R"({"boundHostKind":"moonlight"})");
    }
    CHECK(says([](In& in) { answered(in.slot, {}); }) == "{}");
    CHECK(says([](In& in) { answered(in.slot, proto::kApplyOk); }) == "{}");

    // External XInput pad on Moonlight shows its Xbox controller number; built-in handheld never
    // does. Port-only, model-only (WGI), and identity-less records each carry a clear note
    // (WIN-31).
    const auto noteFor = [](bool isMoonlight, const QString& identity, bool builtIn = false) {
        In in;
        in.isMoonlight = isMoonlight;
        in.boundConnectionId = QStringLiteral("ml:ip:192.0.2.20");
        in.slot.padIdentity = identity;
        in.slot.hostBuiltIn = builtIn;
        return dish::qml::buildSlotDetail(in).value(QStringLiteral("savedBindingNote")).toString();
    };
    const QString dualSenseGuid = QStringLiteral("guid:0300509d4c050000e60c000000016800");
    CHECK(noteFor(true, QStringLiteral("guid:030000005e0400008e02000000007801/xinput:0")) ==
          QStringLiteral("Saved for Xbox controller 1, not for this controller"));
    CHECK(noteFor(true, dualSenseGuid + QStringLiteral("/path:hid#0001")) ==
          QStringLiteral("Saved for this USB port, not for this controller"));
    CHECK(noteFor(true, dualSenseGuid) ==
          QStringLiteral("Saved for this controller model, not for this controller"));
    CHECK(noteFor(true, QString()) ==
          QStringLiteral("Saved for this controller slot, not for this controller"));
    CHECK(noteFor(true, dualSenseGuid + QStringLiteral("/serial:7c-66-ef")).isEmpty());
    CHECK(noteFor(true, QStringLiteral("guid:030000005e0400008e02000000007801/xinput:0"), true)
              .isEmpty());
    CHECK(noteFor(false, dualSenseGuid).isEmpty());

    In external;
    external.isMoonlight = true;
    external.slot.padIdentity = QStringLiteral("guid:030000005e0400008e02000000007801/xinput:0");
    CHECK(dish::qml::buildSlotDetail(external).value(QStringLiteral("savedForXboxController")) ==
          1);
    In builtIn = external;
    builtIn.slot.hostBuiltIn = true;
    CHECK(dish::qml::buildSlotDetail(builtIn).value(QStringLiteral("savedForXboxController")) == 0);
}
