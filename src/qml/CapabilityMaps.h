// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QML projection helpers for controller capabilities, type-feature
// summaries, and binding-draft destination candidate rows (Layer-L7).

#pragma once

#include "Models/Models.h"
#include "core/catalog/CatalogTypes.h"
#include "core/reducer/ApplyBindingMachine.h"
#include "core/reducer/CapabilitySolver.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/SlotOccupancy.h"

#include <QHash>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace dish::qml {

struct CapabilityHardwareFlags {
    bool hasTriggerRumble = false;
    bool hasTriggerEffects = false;
    bool hasPlayerLeds = false;
    bool hasExtendedButtons = false;
    bool hasMicLed = false;
    bool sdlEffects = false;
    bool hasMic = false;
    bool hasSpeaker = false;
    bool hasHapticAudio = false;
};

struct CapabilityQueryContext {
    const models::ControllerSlot* slot = nullptr;
    CapabilityHardwareFlags hw{};
    bool globalMotionOn = true;
    bool globalRumbleOn = true;
    bool globalTouchpadOn = true;
    bool globalLightbarOn = true;
    QString hostKind;
    QString hostId;
    int type = 0;
    QString desiredPath;
    bool hostResolved = false;
    QHash<QString, models::CatalogHostFeatureDto> hostFeatures;
    reducer::HostAudioVerdict hostAudio{};
    std::optional<models::CatalogTypeDto> typeDto;
    bool userMotionOn = true;
    bool userRumbleOn = true;
    bool userLightbarOn = true;
    bool userMicOn = false;
    bool userSpeakerOn = true;
    int userTouchpadMode = 1;
};

QString capFeatureToken(reducer::CapFeature feature);
QString capVerdictToken(reducer::CapVerdict verdict);
QString capLayerToken(reducer::CapLayer layer);
QString applyStepToken(reducer::ApplyStepState state);

reducer::CapabilityInputs buildCapabilityInputs(const CapabilityQueryContext& ctx,
                                                bool includeMoonlightTriggerRumble);
QVariantList capabilityRowsToVariantList(const std::vector<reducer::CapabilityRow>& rows);
QVariantList buildCapabilityRows(const CapabilityQueryContext& ctx, bool canonical);
QVariantList buildTypeFeatureSummary(const std::optional<models::CatalogTypeDto>& dto);

struct SmartPreselectionResultInput {
    bool currentlyBound = false;
    QString boundSatId;
    QString boundMoonId;
    QVariantList rawCandidates;
};

QVariantMap buildSmartPreselection(const SmartPreselectionResultInput& input,
                                   const std::function<int(const QString&)>& satTypeFor,
                                   const std::function<bool(const QString&)>& satHasMemoryFor);

} // namespace dish::qml
