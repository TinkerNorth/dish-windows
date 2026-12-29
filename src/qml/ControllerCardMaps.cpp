// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ControllerCardMaps.h"

#include "Models/MoonlightHost.h"
#include "UI/SlotLiveStats.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/SlotPathFields.h"
#include "qml/AppSettingsMaps.h"
#include "qml/RenderTokens.h"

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

} // namespace dish::qml
