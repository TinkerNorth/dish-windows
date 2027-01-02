// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QML projection helpers for controller cards, binding cards, slot
// detail maps, and configure-controls remap tokens (Layer-L7).

#pragma once

#include "Input/JoystickMapping.h"
#include "Input/SDLGamepadBridge.h"
#include "Models/Models.h"
#include "Network/MoonlightManager.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/SlotIdentity.h"
#include "qml/CapabilityMaps.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dish::net {
class WifiConnection;
} // namespace dish::net

namespace dish::qml {

struct MoonlightPadFacts {
    bool rumble = false;
    bool motion = false;
    bool touchpad = false;
    bool battery = false;
    bool lightbar = false;
};

std::optional<input::RemapTarget> remapTargetFromString(const QString& target);
QVariantMap triggerSourceToMap(const input::TriggerSource& src);
QVariantMap buildSlotRemapMap(const input::JoystickRemap& remap);
QVariantList buildControllerContextMenuItems(bool connected, bool bound, bool bindable,
                                             bool registering, bool pathSupported,
                                             bool directDesired, bool claimInProgress);
QVariantList buildBindingContextMenuItems(const QString& fixToken);
int computeSdlUnitKey(const QList<input::SDLGamepadBridge::Device>& devices, const QString& slotId,
                      int vendorId, int productId);
std::optional<std::pair<int, int>>
resolveSlotVidPid(const QList<input::SDLGamepadBridge::Device>& devices, const QString& slotId);
MoonlightPadFacts moonlightPadFactsOf(const models::ControllerSlot* slot);
QString moonlightTouchpadRoutingOf(const models::ControllerSlot* slot, int devicePick,
                                   const std::optional<std::string>& hostPick);
QVariantMap buildBindingRates(const models::ControllerSlot& slot);

struct BindingCardInput {
    models::ControllerSlot slot;
    bool isMoonlight = false;
    QString boundConnectionId;
    QString destLabel;
    QString emulateName;
    int moonlightBindingType = 0;
    QString moonlightSessionState;
    int slotNumber = 0;
    int maxSlots = 0;
    QString latencyText;
    const composer::ConnectionRow* satRow = nullptr;
    int directProblemCount = 0;
    bool mouseOffProblem = false;
};

struct ControllerCardInput {
    models::ControllerSlot slot;
    bool hasTriggerRumble = false;
    bool hasTriggerEffects = false;
    bool hasMic = false;
    bool hasSpeaker = false;
    bool hasHapticSink = false;
    bool isMoonlight = false;
    QString boundConnectionId;
    QString boundLabel;
    QString moonlightSessionState;
    const composer::ConnectionRow* satRow = nullptr;
    int directProblemCount = 0;
};

struct SlotDetailInput {
    models::ControllerSlot slot;
    bool isMoonlight = false;
    QString boundConnectionId;
    QString boundLabel;
    bool boundLive = false;
    bool hasTriggerRumble = false;
    bool hasTriggerEffects = false;
    bool hasPlayerLeds = false;
    bool hasExtendedButtons = false;
    bool hasMic = false;
    bool hasSpeaker = false;
    bool hasHapticAudio = false;
    QString steamTrackpads;
    QString trackpadPick;
    QStringList trackpadPickChoices;
    QString touchpadMode;
    bool motionOn = true;
    bool rumbleOn = true;
    bool lightbarOn = true;
    bool micOn = false;
    bool speakerOn = true;
};

QVariantMap buildBindingCard(const BindingCardInput& in);
QVariantMap buildControllerCard(const ControllerCardInput& in);
QVariantMap buildSlotDetail(const SlotDetailInput& in);

std::vector<reducer::SlotIdentityEntry>
buildSlotIdentityList(const QList<models::ControllerSlot>& slotList,
                      const QList<input::SDLGamepadBridge::Device>& devices,
                      const net::MoonlightManager* moonlight);
std::optional<reducer::SlotIdentityEntry>
resolveBridgeSlotIdentity(const QList<input::SDLGamepadBridge::Device>& devices,
                          const QString& slotId);
int countDirectLinkProblems(const QVariantList& stdRows, const QVariantList& directRows);

struct BindingCardsAssemblyInput {
    QList<models::ControllerSlot> slotList;
    std::vector<composer::ConnectionRow> satRows;
    const net::MoonlightManager* moonlight = nullptr;
    std::function<const net::WifiConnection*(const QString&)> wifiConnection;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
    std::function<int(const QString&)> moonlightBindingType;
    std::function<int(const QString&)> currentTypeForSlot;
    std::function<QList<composer::PickableType>(const QString&)> pickableTypesForConnection;
    std::function<QString(const QString&)> touchpadModeFor;
    std::function<int(const models::ControllerSlot&, const QString&, const QString&, int)>
        directProblemCount;
};

struct ControllerCardsAssemblyInput {
    QList<models::ControllerSlot> slotList;
    std::vector<composer::ConnectionRow> satRows;
    const net::MoonlightManager* moonlight = nullptr;
    std::function<CapabilityHardwareFlags(const QString&)> slotHardwareFlags;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
    std::function<int(const QString&)> currentTypeForSlot;
    std::function<int(const models::ControllerSlot&, const QString&, const QString&, int)>
        directProblemCount;
};

QVariantList buildAllBindingCards(const BindingCardsAssemblyInput& in);
QVariantList buildAllControllerCards(const ControllerCardsAssemblyInput& in);
QVariantMap buildSlotDetailFor(
    const models::ControllerSlot& slot, const net::MoonlightManager* moonlight,
    const CapabilityHardwareFlags& hw,
    const std::function<QString(const QString&, const QString&)>& moonlightSessionState,
    const QString& steamTrackpads, const QString& trackpadPick,
    const QStringList& trackpadPickChoices, const QString& touchpadMode, bool motionOn,
    bool rumbleOn, bool lightbarOn, bool micOn, bool speakerOn);

struct SlotCountsSummary {
    int slotCount = 0;
    QString defaultPadSlotId;
    int boundSlotCount = 0;
    int unboundControllerCount = 0;
    int streamingSlotCount = 0;
};

SlotCountsSummary computeSlotCounts(const QList<models::ControllerSlot>& slotList,
                                    const net::MoonlightManager* moonlight);
// `bindSlotFn` answers with what stopped it, nothing when the slot is bound. `noticeFn` gets a slot
// and what to say about it when the binding was saved for a place on XInput: whether this pad is
// the one it was made with, nobody can tell.
void applyMoonlightReattachments(
    net::MoonlightManager* moonlight, const QList<models::ControllerSlot>& slotList,
    const std::function<QString(const QString&, const QString&, int)>& bindSlotFn,
    const std::function<void(const QString& slotId, const QString& message)>& noticeFn);

} // namespace dish::qml
