// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QML projection helpers for controller cards, binding cards, slot
// detail maps, and configure-controls remap tokens (Layer-L7).

#pragma once

#include "Input/JoystickMapping.h"
#include "Models/Models.h"
#include "composer/ConnectionsComposer.h"

#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <optional>
#include <string>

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

} // namespace dish::qml
