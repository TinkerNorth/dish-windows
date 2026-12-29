// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ControllerCardMaps.h"

#include "Models/CoreAdapters.h"
#include "Models/MoonlightHost.h"
#include "Network/WifiConnection.h"
#include "UI/SlotLiveStats.h"
#include "composer/StreamingSlotCount.h"
#include "core/moonlight/MoonlightBindingReattach.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/reducer/CardContextMenu.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/SlotOccupancy.h"
#include "core/reducer/SlotPathFields.h"
#include "qml/AppSettingsMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/RenderTokens.h"

#include <QSet>

#include <algorithm>
#include <map>

namespace dish::qml {

std::optional<input::RemapTarget> remapTargetFromString(const QString& t) {
    using T = input::RemapTarget;
    static const std::map<QString, T> kMap{
        {QStringLiteral("a"), T::A},
        {QStringLiteral("b"), T::B},
        {QStringLiteral("x"), T::X},
        {QStringLiteral("y"), T::Y},
        {QStringLiteral("dpadUp"), T::DpadUp},
        {QStringLiteral("dpadDown"), T::DpadDown},
        {QStringLiteral("dpadLeft"), T::DpadLeft},
        {QStringLiteral("dpadRight"), T::DpadRight},
        {QStringLiteral("leftShoulder"), T::LeftShoulder},
        {QStringLiteral("rightShoulder"), T::RightShoulder},
        {QStringLiteral("back"), T::Back},
        {QStringLiteral("start"), T::Start},
        {QStringLiteral("leftThumb"), T::LeftThumb},
        {QStringLiteral("rightThumb"), T::RightThumb},
        {QStringLiteral("leftStickX"), T::LeftStickX},
        {QStringLiteral("leftStickY"), T::LeftStickY},
        {QStringLiteral("rightStickX"), T::RightStickX},
        {QStringLiteral("rightStickY"), T::RightStickY},
        {QStringLiteral("leftTrigger"), T::LeftTrigger},
        {QStringLiteral("rightTrigger"), T::RightTrigger},
    };
    const auto it = kMap.find(t);
    if (it == kMap.end()) { return std::nullopt; }
    return it->second;
}

QVariantMap triggerSourceToMap(const input::TriggerSource& src) {
    QVariantMap m;
    m[QStringLiteral("kind")] = src.kind == input::TriggerSourceKind::Button
                                    ? QStringLiteral("button")
                                    : QStringLiteral("axis");
    m[QStringLiteral("index")] = src.index;
    return m;
}

namespace {

QString controllerActionToken(reducer::ControllerContextAction action) {
    switch (action) {
    case reducer::ControllerContextAction::Open:
        return QStringLiteral("open");
    case reducer::ControllerContextAction::SwitchToDirect:
        return QStringLiteral("switchToDirect");
    case reducer::ControllerContextAction::Bind:
        return QStringLiteral("bind");
    case reducer::ControllerContextAction::OpenBinding:
        return QStringLiteral("openBinding");
    case reducer::ControllerContextAction::Unbind:
        return QStringLiteral("unbind");
    }
    return {};
}

QString bindingActionToken(reducer::BindingContextAction action) {
    switch (action) {
    case reducer::BindingContextAction::Open:
        return QStringLiteral("open");
    case reducer::BindingContextAction::Pair:
        return QStringLiteral("pair");
    case reducer::BindingContextAction::Reconnect:
        return QStringLiteral("reconnect");
    case reducer::BindingContextAction::SwitchToDirect:
        return QStringLiteral("switchToDirect");
    case reducer::BindingContextAction::Allow:
        return QStringLiteral("allow");
    case reducer::BindingContextAction::SeeWhy:
        return QStringLiteral("seeWhy");
    case reducer::BindingContextAction::SeeAll:
        return QStringLiteral("seeAll");
    case reducer::BindingContextAction::BindElsewhere:
        return QStringLiteral("bindElsewhere");
    case reducer::BindingContextAction::TryAgain:
        return QStringLiteral("tryAgain");
    case reducer::BindingContextAction::EditBinding:
        return QStringLiteral("editBinding");
    case reducer::BindingContextAction::Unbind:
        return QStringLiteral("unbind");
    }
    return {};
}

reducer::BindingMenuFix bindingFixFromToken(const QString& token) {
    if (token == QLatin1String("pair")) { return reducer::BindingMenuFix::Pair; }
    if (token == QLatin1String("reconnect")) { return reducer::BindingMenuFix::Reconnect; }
    if (token == QLatin1String("switch") || token == QLatin1String("switchToDirect")) {
        return reducer::BindingMenuFix::SwitchToDirect;
    }
    if (token == QLatin1String("allow")) { return reducer::BindingMenuFix::Allow; }
    if (token == QLatin1String("seeWhy")) { return reducer::BindingMenuFix::SeeWhy; }
    if (token == QLatin1String("seeAll")) { return reducer::BindingMenuFix::SeeAll; }
    if (token == QLatin1String("bindElsewhere")) { return reducer::BindingMenuFix::BindElsewhere; }
    if (token == QLatin1String("tryAgain")) { return reducer::BindingMenuFix::TryAgain; }
    return reducer::BindingMenuFix::None;
}

} // namespace

QVariantMap buildSlotRemapMap(const input::JoystickRemap& r) {
    QVariantMap out;
    using Btn = input::RemapButton;
    const auto btn = [&](Btn b) { return r.buttons[static_cast<int>(b)]; };
    out[QStringLiteral("a")] = btn(Btn::A);
    out[QStringLiteral("b")] = btn(Btn::B);
    out[QStringLiteral("x")] = btn(Btn::X);
    out[QStringLiteral("y")] = btn(Btn::Y);
    out[QStringLiteral("dpadUp")] = btn(Btn::DpadUp);
    out[QStringLiteral("dpadDown")] = btn(Btn::DpadDown);
    out[QStringLiteral("dpadLeft")] = btn(Btn::DpadLeft);
    out[QStringLiteral("dpadRight")] = btn(Btn::DpadRight);
    out[QStringLiteral("leftShoulder")] = btn(Btn::LeftShoulder);
    out[QStringLiteral("rightShoulder")] = btn(Btn::RightShoulder);
    out[QStringLiteral("back")] = btn(Btn::Back);
    out[QStringLiteral("start")] = btn(Btn::Start);
    out[QStringLiteral("leftThumb")] = btn(Btn::LeftThumb);
    out[QStringLiteral("rightThumb")] = btn(Btn::RightThumb);
    out[QStringLiteral("leftStickX")] = r.leftStickX;
    out[QStringLiteral("leftStickY")] = r.leftStickY;
    out[QStringLiteral("rightStickX")] = r.rightStickX;
    out[QStringLiteral("rightStickY")] = r.rightStickY;
    out[QStringLiteral("leftTrigger")] = triggerSourceToMap(r.leftTrigger);
    out[QStringLiteral("rightTrigger")] = triggerSourceToMap(r.rightTrigger);
    out[QStringLiteral("hatIndex")] = r.hatIndex;
    out[QStringLiteral("invertLeftY")] = r.invertLeftY;
    out[QStringLiteral("invertRightY")] = r.invertRightY;
    return out;
}

QVariantList buildControllerContextMenuItems(bool connected, bool bound, bool bindable,
                                             bool registering, bool pathSupported,
                                             bool directDesired, bool claimInProgress) {
    reducer::ControllerMenuState st;
    st.connected = connected;
    st.bound = bound;
    st.bindable = bindable;
    st.registering = registering;
    st.pathSupported = pathSupported;
    st.directDesired = directDesired;
    st.claimInProgress = claimInProgress;
    const auto items = reducer::deriveControllerContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = controllerActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList buildBindingContextMenuItems(const QString& fixToken) {
    reducer::BindingMenuState st;
    st.fix = bindingFixFromToken(fixToken);
    const auto items = reducer::deriveBindingContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = bindingActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

int computeSdlUnitKey(const QList<input::SDLGamepadBridge::Device>& devices, const QString& slotId,
                      int vendorId, int productId) {
    int unit = 0;
    for (const auto& d : devices) {
        if (d.bluetooth || d.vendorId != vendorId || d.productId != productId) { continue; }
        if (d.id == slotId) { return unit; }
        ++unit;
    }
    return -1;
}

std::optional<std::pair<int, int>>
resolveSlotVidPid(const QList<input::SDLGamepadBridge::Device>& devices, const QString& slotId) {
    if (const auto pad = reducer::parseDirectSlotId(slotId.toStdString())) {
        return std::make_pair(pad->vendorId, pad->productId);
    }
    for (const auto& d : devices) {
        if (d.id == slotId) {
            if (d.vendorId == 0 || d.productId == 0) { return std::nullopt; }
            return std::make_pair(d.vendorId, d.productId);
        }
    }
    return std::nullopt;
}

MoonlightPadFacts moonlightPadFactsOf(const models::ControllerSlot* slot) {
    MoonlightPadFacts facts;
    if (slot == nullptr) { return facts; }
    facts.rumble = slot->capabilities.hasRumble;
    facts.motion = slot->capabilities.hasMotion;
    facts.touchpad = slot->capabilities.hasTouchpad;
    facts.lightbar = slot->capabilities.hasLightbar;
    facts.battery = slot->capabilities.batteryLevel != 0xFF;
    return facts;
}

QString moonlightTouchpadRoutingOf(const models::ControllerSlot* slot, int devicePick,
                                   const std::optional<std::string>& hostPick) {
    const MoonlightPadFacts pad = moonlightPadFactsOf(slot);
    const auto arrival = moonlight::arrivalForBinding(devicePick, pad.rumble, pad.motion,
                                                      pad.touchpad, pad.battery, pad.lightbar);
    return touchpadChoiceForMoonlight(
        moonlight::touchReachesHost(hostPick, pad.touchpad, arrival.type));
}

QVariantMap buildBindingRates(const models::ControllerSlot& slot) {
    const auto input = ui::gamepadRateChip(slot.liveRates, slot.usbDirect);
    const auto motion = ui::motionRateChip(slot.liveRates);
    return {{QStringLiteral("gamepadHz"), input.hz},
            {QStringLiteral("gamepadHzLive"), input.kind == ui::RateChipKind::Live},
            {QStringLiteral("motionHz"), slot.capabilities.hasMotion ? motion.hz : 0}};
}

QVariantMap buildBindingCard(const BindingCardInput& in) {
    const auto& slot = in.slot;
    const bool claimInProgress = reducer::slotPathSwitching(
        slot.pathPhase, slot.desiredPath, slot.usbDirect, slot.liveRates.directPollHz,
        slot.directFailure.has_value(), slot.waitingForController);
    const bool dropWiredBtBattery = slot.bluetooth && slot.capabilities.batteryStatus == 4;
    const int battLevel =
        dropWiredBtBattery ? 255 : static_cast<int>(slot.capabilities.batteryLevel);
    const int battStatus =
        dropWiredBtBattery ? 0 : static_cast<int>(slot.capabilities.batteryStatus);

    QString emulateName = in.emulateName;
    QString emulateToken;
    bool slotFull = false;
    bool live = false;
    QString statusKey = QStringLiteral("waitingPc");
    QString fixToken;
    QString primaryToken;
    int problemCount = 0;

    if (in.isMoonlight) {
        emulateName.clear();
        switch (in.moonlightBindingType) {
        case models::kMoonlightDeviceXbox:
            emulateToken = QStringLiteral("xbox");
            break;
        case models::kMoonlightDevicePlayStation:
            emulateToken = QStringLiteral("playstation");
            break;
        case models::kMoonlightDeviceNintendo:
            emulateToken = QStringLiteral("nintendo");
            break;
        default:
            emulateToken = QStringLiteral("auto");
            break;
        }
        const QString& mSt = in.moonlightSessionState;
        const bool moonChecking =
            slot.registering || claimInProgress || mSt == QLatin1String("checking") ||
            mSt == QLatin1String("joining") || mSt == QLatin1String("appsLoading");
        live = (mSt == QLatin1String("live")) && !moonChecking;
        slotFull = (mSt == QLatin1String("hostFull") || mSt == QLatin1String("busyOther"));

        if (slot.directFailure.has_value()) {
            statusKey = QStringLiteral("cantRead");
        } else if (mSt == QLatin1String("refused") || mSt == QLatin1String("setupFailed")) {
            statusKey = QStringLiteral("failed");
            primaryToken = QStringLiteral("tryAgain");
        } else if (mSt == QLatin1String("trustLost") || mSt == QLatin1String("notPaired") ||
                   mSt == QLatin1String("hostReplaced")) {
            statusKey = QStringLiteral("needsPairing");
            fixToken = QStringLiteral("pair");
        } else if (mSt == QLatin1String("dropped") || mSt == QLatin1String("endedByHost")) {
            statusKey = QStringLiteral("stoppedResponding");
            fixToken = QStringLiteral("reconnect");
        } else if (slotFull) {
            statusKey = QStringLiteral("pcFull");
            primaryToken = QStringLiteral("bindElsewhere");
        } else if (slot.usbDirect && !slot.verifiedModel) {
            statusKey = QStringLiteral("layoutGuessed");
        } else if (moonChecking) {
            statusKey = QStringLiteral("checking");
        } else if (slot.waitingForController) {
            statusKey = QStringLiteral("waitingController");
        } else if (live) {
            statusKey = QStringLiteral("streaming");
        } else {
            statusKey = QStringLiteral("waitingPc");
        }
    } else {
        const auto registration = slot.bindingStatus();
        const bool satUnstable =
            in.satRow != nullptr && in.satRow->live == reducer::UiLinkState::Unstable;
        const bool satStale =
            in.satRow != nullptr && in.satRow->live == reducer::UiLinkState::Stale;
        const bool satBackendDown = in.satRow != nullptr && !in.satRow->backendAvailable;
        slotFull = registration == reducer::BindingStatus::Full ||
                   (in.satRow != nullptr && in.satRow->serverBusy);
        const bool checking =
            slot.registering || claimInProgress || registration == reducer::BindingStatus::Pending;
        live = registration == reducer::BindingStatus::Confirmed && !checking && !satBackendDown &&
               !slotFull;

        const bool mouseOffProblem = live && in.mouseOffProblem;
        problemCount = (in.directProblemCount > 0 ? 1 : 0) + (mouseOffProblem ? 1 : 0);

        if (slot.directFailure.has_value()) {
            statusKey = QStringLiteral("cantRead");
        } else if (registration == reducer::BindingStatus::Refused ||
                   registration == reducer::BindingStatus::BackendUnavailable ||
                   registration == reducer::BindingStatus::ReplugFailed ||
                   (satBackendDown && !checking)) {
            statusKey = QStringLiteral("failed");
            primaryToken = QStringLiteral("tryAgain");
        } else if (satStale) {
            statusKey = QStringLiteral("needsPairing");
            fixToken = QStringLiteral("pair");
        } else if (satUnstable) {
            statusKey = QStringLiteral("stoppedResponding");
            fixToken = QStringLiteral("reconnect");
        } else if (slotFull) {
            statusKey = QStringLiteral("pcFull");
            primaryToken = QStringLiteral("bindElsewhere");
        } else if (slot.usbDirect && !slot.verifiedModel) {
            statusKey = QStringLiteral("layoutGuessed");
        } else if (checking) {
            statusKey = QStringLiteral("checking");
        } else if (slot.waitingForController) {
            statusKey = QStringLiteral("waitingController");
        } else if (!live) {
            statusKey = QStringLiteral("waitingPc");
        } else if (problemCount > 1) {
            statusKey = QStringLiteral("problems");
            fixToken = QStringLiteral("seeAll");
        } else if (in.directProblemCount > 0) {
            statusKey = QStringLiteral("problemDirect");
            fixToken = QStringLiteral("switch");
        } else if (mouseOffProblem) {
            statusKey = QStringLiteral("problemMouseOff");
        } else {
            statusKey = QStringLiteral("streaming");
        }
    }

    QVariantMap row = buildBindingRates(slot);
    row[QStringLiteral("slotId")] = slot.id;
    row[QStringLiteral("name")] = slot.name;
    row[QStringLiteral("boundConnectionId")] = in.boundConnectionId;
    row[QStringLiteral("hostKind")] =
        in.isMoonlight ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    row[QStringLiteral("destinationLabel")] = in.destLabel;
    row[QStringLiteral("batteryLevel")] = battLevel;
    row[QStringLiteral("batteryStatus")] = battStatus;
    row[QStringLiteral("emulateName")] = emulateName;
    row[QStringLiteral("emulateToken")] = emulateToken;
    row[QStringLiteral("slotNumber")] = in.slotNumber;
    row[QStringLiteral("maxSlots")] = in.maxSlots;
    row[QStringLiteral("slotFull")] = slotFull;
    row[QStringLiteral("live")] = live;
    row[QStringLiteral("latencyText")] = in.latencyText;
    row[QStringLiteral("statusKey")] = statusKey;
    row[QStringLiteral("fixToken")] = fixToken;
    row[QStringLiteral("primaryToken")] = primaryToken;
    row[QStringLiteral("problemCount")] = problemCount;
    row[QStringLiteral("directProblemCount")] = in.directProblemCount;
    row[QStringLiteral("pathSupported")] = slot.pathSupported;
    row[QStringLiteral("usbDirect")] = slot.usbDirect;
    row[QStringLiteral("bluetooth")] = slot.bluetooth;
    row[QStringLiteral("registering")] = slot.registering;
    row[QStringLiteral("micArmed")] = slot.micArmed;
    row[QStringLiteral("micMuted")] = slot.micMuted;
    return row;
}

QVariantMap buildControllerCard(const ControllerCardInput& in) {
    const auto& slot = in.slot;
    const bool claimInProgress = reducer::slotPathSwitching(
        slot.pathPhase, slot.desiredPath, slot.usbDirect, slot.liveRates.directPollHz,
        slot.directFailure.has_value(), slot.waitingForController);
    const bool dropWiredBtBattery = slot.bluetooth && slot.capabilities.batteryStatus == 4;
    const int battLevel =
        dropWiredBtBattery ? 255 : static_cast<int>(slot.capabilities.batteryLevel);
    const int battStatus =
        dropWiredBtBattery ? 0 : static_cast<int>(slot.capabilities.batteryStatus);
    const bool bound = !in.boundConnectionId.isEmpty();

    QString bindingStateToken = QStringLiteral("notBound");
    if (bound) {
        if (in.isMoonlight) {
            const QString& mSt = in.moonlightSessionState;
            if (slot.registering || claimInProgress || mSt == QLatin1String("checking") ||
                mSt == QLatin1String("joining") || mSt == QLatin1String("appsLoading")) {
                bindingStateToken = QStringLiteral("checking");
            } else if (mSt == QLatin1String("live")) {
                bindingStateToken = QStringLiteral("streaming");
            } else {
                bindingStateToken = QStringLiteral("waiting");
            }
        } else {
            const auto registration = slot.bindingStatus();
            const bool satLive = registration == reducer::BindingStatus::Confirmed &&
                                 (in.satRow == nullptr || in.satRow->backendAvailable);
            if (slot.registering || claimInProgress ||
                registration == reducer::BindingStatus::Pending) {
                bindingStateToken = QStringLiteral("checking");
            } else if (satLive) {
                bindingStateToken = QStringLiteral("streaming");
            } else {
                bindingStateToken = QStringLiteral("waiting");
            }
        }
    }

    QString statusKey = QStringLiteral("connected");
    QString statusFixToken;
    if (slot.directFailure.has_value()) {
        statusKey = QStringLiteral("cantRead");
    } else if (!slot.bluetooth && slot.pathSupported && !slot.usbDirect && !claimInProgress &&
               in.directProblemCount > 0) {
        statusKey = QStringLiteral("needsDirect");
        statusFixToken = QStringLiteral("switch");
    } else if (slot.usbDirect && !slot.verifiedModel) {
        statusKey = QStringLiteral("layoutGuessed");
    } else if (slot.waitingForController) {
        statusKey = QStringLiteral("notConnected");
    } else if (!slot.bluetooth && slot.pathSupported && !slot.usbDirect && !claimInProgress) {
        statusKey = QStringLiteral("directAvailable");
        statusFixToken = QStringLiteral("switch");
    }

    const bool supportsRumble =
        slot.capabilities.hasRumble || in.hasTriggerRumble || in.hasHapticSink;
    const bool supportsMic = !slot.bluetooth && in.hasMic;
    const bool supportsSpeaker = !slot.bluetooth && in.hasSpeaker;

    QVariantMap row;
    row[QStringLiteral("slotId")] = slot.id;
    row[QStringLiteral("name")] = slot.name;
    row[QStringLiteral("bluetooth")] = slot.bluetooth;
    row[QStringLiteral("usbDirect")] = slot.usbDirect;
    row[QStringLiteral("pathSupported")] = slot.pathSupported;
    row[QStringLiteral("pathPhase")] = tokens::pathPhaseToken(slot.pathPhase);
    row[QStringLiteral("desiredPath")] = slot.desiredPath == reducer::PathChoice::Direct
                                             ? QStringLiteral("direct")
                                             : QStringLiteral("standard");
    row[QStringLiteral("claimInProgress")] = claimInProgress;
    row[QStringLiteral("directFailure")] = slot.directFailure.has_value()
                                               ? tokens::directFailureToken(*slot.directFailure)
                                               : QString();
    row[QStringLiteral("waitingForController")] = slot.waitingForController;
    row[QStringLiteral("bindable")] = slot.bindable;
    row[QStringLiteral("registering")] = slot.registering;
    row[QStringLiteral("verifiedModel")] = slot.verifiedModel;
    row[QStringLiteral("batteryLevel")] = battLevel;
    row[QStringLiteral("batteryStatus")] = battStatus;
    row[QStringLiteral("supportsMotion")] = slot.capabilities.hasMotion;
    row[QStringLiteral("supportsTouchpad")] = slot.capabilities.hasTouchpad;
    row[QStringLiteral("supportsRumble")] = supportsRumble;
    row[QStringLiteral("supportsTriggerEffects")] = in.hasTriggerEffects;
    row[QStringLiteral("supportsLightbar")] = slot.capabilities.hasLightbar;
    row[QStringLiteral("supportsMic")] = supportsMic;
    row[QStringLiteral("supportsSpeaker")] = supportsSpeaker;
    row[QStringLiteral("statusKey")] = statusKey;
    row[QStringLiteral("statusFixToken")] = statusFixToken;
    row[QStringLiteral("bound")] = bound;
    row[QStringLiteral("boundConnectionId")] = in.boundConnectionId;
    row[QStringLiteral("boundLabel")] = in.boundLabel;
    row[QStringLiteral("bindingStateToken")] = bindingStateToken;
    return row;
}

QVariantMap buildSlotDetail(const SlotDetailInput& in) {
    const auto& slot = in.slot;
    QVariantMap m;
    m[QStringLiteral("slotId")] = slot.id;
    m[QStringLiteral("resolvedSlotId")] = slot.id;
    m[QStringLiteral("name")] = slot.name;
    m[QStringLiteral("vendorId")] = slot.vendorId;
    m[QStringLiteral("productId")] = slot.productId;
    m[QStringLiteral("usbDirect")] = slot.usbDirect;
    m[QStringLiteral("bluetooth")] = slot.bluetooth;
    m[QStringLiteral("pathSupported")] = slot.pathSupported;
    m[QStringLiteral("desiredPath")] = slot.desiredPath == reducer::PathChoice::Direct
                                           ? QStringLiteral("direct")
                                           : QStringLiteral("standard");
    m[QStringLiteral("verifiedModel")] = slot.verifiedModel;
    m[QStringLiteral("remappable")] = slot.remappable;
    m[QStringLiteral("bindable")] = slot.bindable;
    m[QStringLiteral("waitingForController")] = slot.waitingForController;
    m[QStringLiteral("bound")] = !in.boundConnectionId.isEmpty();
    m[QStringLiteral("boundConnectionId")] = in.boundConnectionId;
    m[QStringLiteral("boundHostKind")] =
        in.isMoonlight
            ? QStringLiteral("moonlight")
            : (!in.boundConnectionId.isEmpty() ? QStringLiteral("satellite") : QString());
    m[QStringLiteral("boundLabel")] = in.boundLabel;
    m[QStringLiteral("boundLive")] = in.boundLive;
    const auto registration = slot.bindingStatus();
    m[QStringLiteral("canRetryBinding")] =
        !in.isMoonlight && (registration == reducer::BindingStatus::Full ||
                            registration == reducer::BindingStatus::Refused ||
                            registration == reducer::BindingStatus::BackendUnavailable ||
                            registration == reducer::BindingStatus::ReplugFailed);
    m[QStringLiteral("emulateName")] = slot.emulateName;
    m[QStringLiteral("batteryLevel")] = slot.capabilities.batteryLevel;
    m[QStringLiteral("batteryStatus")] = slot.capabilities.batteryStatus;
    m[QStringLiteral("hasMotion")] = slot.capabilities.hasMotion;
    m[QStringLiteral("hasTouchpad")] = slot.capabilities.hasTouchpad;
    m[QStringLiteral("hasRumble")] = slot.capabilities.hasRumble;
    m[QStringLiteral("hasTriggerRumble")] = in.hasTriggerRumble;
    m[QStringLiteral("hasLightbar")] = slot.capabilities.hasLightbar;
    m[QStringLiteral("hasMic")] = in.hasMic;
    m[QStringLiteral("hasSpeaker")] = in.hasSpeaker;
    m[QStringLiteral("hasHapticAudio")] = in.hasHapticAudio;
    m[QStringLiteral("hasTriggerEffects")] = in.hasTriggerEffects;
    m[QStringLiteral("hasPlayerLeds")] = in.hasPlayerLeds;
    m[QStringLiteral("hasExtendedButtons")] = in.hasExtendedButtons;
    m[QStringLiteral("micArmed")] = slot.micArmed;
    m[QStringLiteral("micMuted")] = slot.micMuted;
    m[QStringLiteral("gamepadHz")] = slot.liveRates.gamepadHz;
    m[QStringLiteral("directPollHz")] = slot.liveRates.directPollHz;
    m[QStringLiteral("steamTrackpads")] = in.steamTrackpads;
    m[QStringLiteral("trackpadPick")] = in.trackpadPick;
    m[QStringLiteral("trackpadPickChoices")] = in.trackpadPickChoices;
    m[QStringLiteral("touchpadMode")] =
        in.boundConnectionId.isEmpty() ? QStringLiteral("pad") : in.touchpadMode;
    m[QStringLiteral("motionOn")] = in.motionOn;
    m[QStringLiteral("rumbleOn")] = in.rumbleOn;
    m[QStringLiteral("lightbarOn")] = in.lightbarOn;
    m[QStringLiteral("micOn")] = in.micOn;
    m[QStringLiteral("speakerOn")] = in.speakerOn;
    return m;
}

std::vector<reducer::SlotIdentityEntry>
buildSlotIdentityList(const QList<models::ControllerSlot>& slotList,
                      const QList<input::SDLGamepadBridge::Device>& devices,
                      const net::MoonlightManager* moonlight) {
    std::vector<reducer::SlotIdentityEntry> out;
    out.reserve(static_cast<std::size_t>(slotList.size()));
    std::map<std::pair<int, int>, int> fallbackUnitCount;
    for (const auto& s : slotList) {
        reducer::SlotIdentityEntry e;
        e.id = s.id.toStdString();
        e.vendorId = s.vendorId;
        e.productId = s.productId;
        e.usbDirect = s.usbDirect;
        e.bluetooth = s.bluetooth;
        e.bindable = s.bindable;
        if (s.boundConnectionId.has_value()) {
            e.boundConnectionId = s.boundConnectionId->toStdString();
        } else if (moonlight != nullptr) {
            const QString moonHost = moonlight->boundHostFor(s.id);
            if (!moonHost.isEmpty()) { e.boundConnectionId = moonHost.toStdString(); }
        }
        if (s.usbDirect) {
            if (const auto parsed = reducer::parseDirectSlotId(e.id)) { e.unitKey = parsed->unit; }
        } else if (!s.bluetooth && s.vendorId != 0 && s.productId != 0) {
            const int bridgeUnit = computeSdlUnitKey(devices, s.id, s.vendorId, s.productId);
            auto& seq = fallbackUnitCount[{s.vendorId, s.productId}];
            e.unitKey = bridgeUnit >= 0 ? bridgeUnit : seq;
            ++seq;
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::optional<reducer::SlotIdentityEntry>
resolveBridgeSlotIdentity(const QList<input::SDLGamepadBridge::Device>& devices,
                          const QString& slotId) {
    for (const auto& d : devices) {
        if (d.id != slotId) { continue; }
        if (d.vendorId == 0 && d.productId == 0) { return std::nullopt; }
        reducer::SlotIdentityEntry e;
        e.id = slotId.toStdString();
        e.vendorId = d.vendorId;
        e.productId = d.productId;
        e.usbDirect = false;
        e.bluetooth = d.bluetooth;
        e.bindable = true;
        if (!d.bluetooth) {
            const int u = computeSdlUnitKey(devices, slotId, d.vendorId, d.productId);
            if (u >= 0) { e.unitKey = u; }
        }
        return e;
    }
    return std::nullopt;
}

int countDirectLinkProblems(const QVariantList& stdRows, const QVariantList& directRows) {
    int count = 0;
    const qsizetype n = std::min(stdRows.size(), directRows.size());
    for (qsizetype i = 0; i < n; ++i) {
        const QVariantMap s = stdRows.at(i).toMap();
        const QVariantMap d = directRows.at(i).toMap();
        if (s.value(QStringLiteral("verdict")).toString() == QLatin1String("unavailable") &&
            s.value(QStringLiteral("failingLayer")).toString() == QLatin1String("link") &&
            d.value(QStringLiteral("verdict")).toString() == QLatin1String("available")) {
            ++count;
        }
    }
    return count;
}

QVariantList buildAllBindingCards(const BindingCardsAssemblyInput& in) {
    QVariantList out;
    const auto moonRows =
        in.moonlight != nullptr ? in.moonlight->hostRows() : QList<net::MoonlightHostRow>{};
    const auto moonActive = in.moonlight != nullptr ? in.moonlight->activeBindings()
                                                    : decltype(in.moonlight->activeBindings()){};
    for (const auto& slot : in.slotList) {
        const QString moonHost =
            in.moonlight != nullptr ? in.moonlight->boundHostFor(slot.id) : QString();
        const bool isMoon = !moonHost.isEmpty();
        const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());
        if (boundId.isEmpty()) { continue; }
        BindingCardInput card;
        card.slot = slot;
        card.isMoonlight = isMoon;
        card.boundConnectionId = boundId;
        card.emulateName = slot.emulateName;
        card.maxSlots =
            isMoon ? reducer::kMoonlightMaxControllers : reducer::kDefaultSatelliteMaxControllers;
        if (isMoon) {
            card.destLabel = moonlightHostLabel(moonRows, moonHost);
            card.moonlightSessionState = in.moonlightSessionState
                                             ? in.moonlightSessionState(moonHost, slot.id)
                                             : QStringLiteral("notPaired");
            card.moonlightBindingType = in.moonlightBindingType ? in.moonlightBindingType(slot.id)
                                                                : models::kMoonlightDeviceAuto;
            for (const auto& ab : moonActive) {
                if (ab.slotId == slot.id && QString::fromStdString(ab.hostId) == moonHost) {
                    card.slotNumber = ab.controllerNumber + 1;
                    break;
                }
            }
        } else {
            const std::string boundStd = boundId.toStdString();
            for (const auto& r : in.satRows) {
                if (r.id == boundStd) {
                    card.satRow = &r;
                    break;
                }
            }
            card.destLabel =
                card.satRow != nullptr
                    ? QString::fromStdString(card.satRow->label)
                    : (slot.boundStatus.has_value() ? slot.boundStatus->label : boundId);
            if (card.satRow != nullptr) {
                card.maxSlots = card.satRow->maxControllers;
                if (card.satRow->latencySamples > 0) {
                    card.latencyText = QString::fromStdString(
                        reducer::formatLatencyMs(card.satRow->latencyOneWayMs));
                }
            }
            if (in.wifiConnection) {
                if (const auto* conn = in.wifiConnection(boundId); conn != nullptr) {
                    card.maxSlots = conn->maxControllers();
                    if (const auto desc = conn->descriptorFor(slot.id)) {
                        card.slotNumber = desc->ctrlIdx + 1;
                    }
                }
            }
            const int curType = in.currentTypeForSlot ? in.currentTypeForSlot(slot.id) : 0;
            if (card.emulateName.isEmpty() && in.pickableTypesForConnection) {
                for (const auto& t : in.pickableTypesForConnection(boundId)) {
                    if (t.type == curType && !t.name.isEmpty()) {
                        card.emulateName = t.name;
                        break;
                    }
                }
            }
            const auto reg = slot.bindingStatus();
            const bool switching = reducer::slotPathSwitching(
                slot.pathPhase, slot.desiredPath, slot.usbDirect, slot.liveRates.directPollHz,
                slot.directFailure.has_value(), slot.waitingForController);
            const bool live = reg == reducer::BindingStatus::Confirmed && !slot.registering &&
                              !switching &&
                              !(card.satRow != nullptr && !card.satRow->backendAvailable) &&
                              !(card.satRow != nullptr && card.satRow->serverBusy);
            card.directProblemCount =
                live && in.directProblemCount
                    ? in.directProblemCount(slot, QStringLiteral("satellite"), boundId, curType)
                    : 0;
            card.mouseOffProblem =
                card.satRow != nullptr &&
                card.satRow->mouseControlStatus == reducer::MouseControlStatus::DisabledByHost &&
                in.touchpadModeFor && in.touchpadModeFor(boundId) == QLatin1String("mouse") &&
                slot.capabilities.hasTouchpad;
        }
        out.append(buildBindingCard(card));
    }
    return out;
}

QVariantList buildAllControllerCards(const ControllerCardsAssemblyInput& in) {
    QVariantList out;
    const auto moonRows =
        in.moonlight != nullptr ? in.moonlight->hostRows() : QList<net::MoonlightHostRow>{};
    for (const auto& slot : in.slotList) {
        const auto hw =
            in.slotHardwareFlags ? in.slotHardwareFlags(slot.id) : CapabilityHardwareFlags{};
        const QString moonHost =
            in.moonlight != nullptr ? in.moonlight->boundHostFor(slot.id) : QString();
        const bool isMoon = !moonHost.isEmpty();
        const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());
        ControllerCardInput card;
        card.slot = slot;
        card.hasTriggerRumble = hw.hasTriggerRumble;
        card.hasTriggerEffects = hw.hasTriggerEffects;
        card.hasMic = hw.hasMic;
        card.hasSpeaker = hw.hasSpeaker;
        card.hasHapticSink = hw.hasHapticAudio;
        card.isMoonlight = isMoon;
        card.boundConnectionId = boundId;
        if (!boundId.isEmpty()) {
            if (isMoon) {
                card.boundLabel = moonlightHostLabel(moonRows, moonHost);
                card.moonlightSessionState = in.moonlightSessionState
                                                 ? in.moonlightSessionState(moonHost, slot.id)
                                                 : QStringLiteral("notPaired");
            } else {
                const std::string boundStd = boundId.toStdString();
                for (const auto& r : in.satRows) {
                    if (r.id == boundStd) {
                        card.satRow = &r;
                        break;
                    }
                }
                card.boundLabel =
                    card.satRow != nullptr
                        ? QString::fromStdString(card.satRow->label)
                        : (slot.boundStatus.has_value() ? slot.boundStatus->label : boundId);
                const int curType = in.currentTypeForSlot ? in.currentTypeForSlot(slot.id) : 0;
                card.directProblemCount =
                    in.directProblemCount
                        ? in.directProblemCount(slot, QStringLiteral("satellite"), boundId, curType)
                        : 0;
            }
        }
        out.append(buildControllerCard(card));
    }
    return out;
}

QVariantMap buildSlotDetailFor(
    const models::ControllerSlot& slot, const net::MoonlightManager* moonlight,
    const CapabilityHardwareFlags& hw,
    const std::function<QString(const QString&, const QString&)>& moonlightSessionState,
    const QString& steamTrackpads, const QString& trackpadPick,
    const QStringList& trackpadPickChoices, const QString& touchpadMode, bool motionOn,
    bool rumbleOn, bool lightbarOn, bool micOn, bool speakerOn) {
    const QString moonHost = moonlight != nullptr ? moonlight->boundHostFor(slot.id) : QString();
    const bool isMoon = !moonHost.isEmpty();
    const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());

    SlotDetailInput in;
    in.slot = slot;
    in.isMoonlight = isMoon;
    in.boundConnectionId = boundId;
    if (isMoon && moonlight != nullptr) {
        in.boundLabel = moonlightHostLabel(moonlight->hostRows(), moonHost);
        in.boundLive = moonlightSessionState &&
                       moonlightSessionState(moonHost, slot.id) == QLatin1String("live");
    } else if (slot.boundStatus.has_value()) {
        in.boundLabel = slot.boundStatus->label;
        in.boundLive = slot.bindingStatus() == reducer::BindingStatus::Confirmed;
    }
    in.hasTriggerRumble = hw.hasTriggerRumble;
    in.hasTriggerEffects = hw.hasTriggerEffects;
    in.hasPlayerLeds = hw.hasPlayerLeds;
    in.hasExtendedButtons = hw.hasExtendedButtons;
    in.hasMic = hw.hasMic;
    in.hasSpeaker = hw.hasSpeaker;
    in.hasHapticAudio = hw.hasHapticAudio;
    in.steamTrackpads = steamTrackpads;
    in.trackpadPick = trackpadPick;
    in.trackpadPickChoices = trackpadPickChoices;
    in.touchpadMode = boundId.isEmpty() ? QStringLiteral("pad") : touchpadMode;
    in.motionOn = motionOn;
    in.rumbleOn = rumbleOn;
    in.lightbarOn = lightbarOn;
    in.micOn = micOn;
    in.speakerOn = speakerOn;
    return buildSlotDetail(in);
}

SlotCountsSummary computeSlotCounts(const QList<models::ControllerSlot>& slotList,
                                    const net::MoonlightManager* moonlight) {
    SlotCountsSummary out;
    out.slotCount = static_cast<int>(slotList.size());
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (s.bindable) {
            candidates.push_back(&s);
            hostBuiltIn.push_back(s.hostBuiltIn);
        }
        const bool isBound = s.boundConnectionId.has_value() ||
                             (moonlight != nullptr && !moonlight->boundHostFor(s.id).isEmpty());
        if (isBound) {
            ++out.boundSlotCount;
        } else if (s.bindable && !s.waitingForController) {
            ++out.unboundControllerCount;
        }
    }
    const int idx = reducer::defaultPadIndex(hostBuiltIn);
    if (idx >= 0) { out.defaultPadSlotId = candidates[static_cast<std::size_t>(idx)]->id; }
    out.streamingSlotCount = composer::streamingSlotCount(slotList);
    return out;
}

void applyMoonlightReattachments(
    net::MoonlightManager* moonlight, const QList<models::ControllerSlot>& slotList,
    const std::function<void(const QString&, const QString&, int)>& bindSlotFn) {
    if (moonlight == nullptr) { return; }
    const auto standing = moonlight->bindings();
    if (standing.isEmpty()) { return; }
    QList<moonlight::PresentPadQt> present;
    QSet<QString> driving;
    for (const auto& slot : slotList) {
        present.append({slot.id, slot.padIdentity, slot.bindable});
        if (!moonlight->boundHostFor(slot.id).isEmpty()) { driving.insert(slot.id); }
    }
    for (const auto& item : moonlight::bindingsToReattach(standing, present, driving)) {
        models::MoonlightBinding binding = item.binding;
        if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
            moonlight->forgetBinding(binding.slotId);
            binding.slotId = item.slotId;
            binding.padIdentity = item.identity;
            moonlight->rememberBinding(binding);
        }
        if (bindSlotFn) { bindSlotFn(binding.slotId, binding.hostId, binding.controllerType); }
    }
}

} // namespace dish::qml
