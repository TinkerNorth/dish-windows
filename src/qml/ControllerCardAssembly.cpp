// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ControllerCardMaps.h"
#include "qml/UserNoticeCopy.h"

#include "Models/CoreAdapters.h"
#include "Models/MoonlightHost.h"
#include "Network/WifiConnection.h"
#include "UI/SlotLiveStats.h"
#include "composer/StreamingSlotCount.h"
#include "core/input/PadIdentity.h"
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

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <map>

namespace dish::qml {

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
            const bool satOk = card.satRow == nullptr ||
                               (card.satRow->backendAvailable && !card.satRow->serverBusy);
            const bool live = reg == reducer::BindingStatus::Confirmed && !slot.registering &&
                              !switching && satOk;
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
    const std::function<QString(const QString&, const QString&, int)>& bindSlotFn,
    const std::function<void(const QString&, const QString&)>& noticeFn) {
    if (moonlight == nullptr) { return; }
    const auto standing = moonlight->bindings();
    if (standing.isEmpty()) { return; }
    QList<moonlight::PresentPadQt> present;
    QSet<QString> driving;
    QHash<QString, QString> nameOf;
    QHash<QString, bool> builtInOf;
    for (const auto& slot : slotList) {
        nameOf.insert(slot.id, slotDisplayName(slot));
        builtInOf.insert(slot.id, slot.hostBuiltIn);
        present.append({slot.id, slot.padIdentity, slot.bindable});
        if (!moonlight->boundHostFor(slot.id).isEmpty()) { driving.insert(slot.id); }
    }
    for (const auto& item : moonlight::bindingsToReattach(standing, present, driving)) {
        models::MoonlightBinding binding = item.binding;
        const bool wasIdentityLess = binding.padIdentity.isEmpty();
        if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
            moonlight->forgetBinding(binding.slotId);
            binding.slotId = item.slotId;
            binding.padIdentity = item.identity;
            moonlight->rememberBinding(binding);
        }
        const QString refusal = bindSlotFn(binding.slotId, binding.hostId, binding.controllerType);
        if (!refusal.isEmpty()) { continue; }

        const bool isBuiltIn = builtInOf.value(binding.slotId, false);
        const auto kind =
            wasIdentityLess && !isBuiltIn
                ? input::PadIdentityKind::SlotOnly
                : input::classifyPadIdentity(binding.padIdentity.toStdString(), isBuiltIn);
        if (kind == input::PadIdentityKind::Unique) { continue; }

        const QString padName = nameOf.value(binding.slotId);
        const QString hostLabel = moonlightHostLabel(moonlight->hostRows(), binding.hostId);
        QString msg;
        switch (kind) {
        case input::PadIdentityKind::Unique:
            break;
        case input::PadIdentityKind::XInputSlot:
            msg =
                QCoreApplication::translate("dish::qml::ControllerCardMaps",
                                            "%1 is Xbox controller %2, so it is bound to %3 again")
                    .arg(padName)
                    .arg(input::xboxControllerOf(binding.padIdentity.toStdString()).value_or(1))
                    .arg(hostLabel);
            break;
        case input::PadIdentityKind::PortOnly:
            msg = QCoreApplication::translate(
                      "dish::qml::ControllerCardMaps",
                      "%1 is on the saved USB port, so it is bound to %2 again")
                      .arg(padName)
                      .arg(hostLabel);
            break;
        case input::PadIdentityKind::ModelOnly:
            msg = QCoreApplication::translate(
                      "dish::qml::ControllerCardMaps",
                      "%1 matches the saved controller model, so it is bound to %2 again")
                      .arg(padName)
                      .arg(hostLabel);
            break;
        case input::PadIdentityKind::SlotOnly:
            msg = QCoreApplication::translate(
                      "dish::qml::ControllerCardMaps",
                      "%1 took the saved controller slot, so it is bound to %2 again")
                      .arg(padName)
                      .arg(hostLabel);
            break;
        }
        if (!msg.isEmpty()) { noticeFn(binding.slotId, msg); }
    }
}

} // namespace dish::qml
