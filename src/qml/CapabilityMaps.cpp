// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/CapabilityMaps.h"

#include "Models/CoreAdapters.h"
#include "Models/MoonlightHost.h"
#include "core/catalog/BundledCatalog.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/PickerVisibility.h"
#include "core/reducer/SlotIdentity.h"

#include <string_view>
#include <utility>
#include <vector>

namespace dish::qml {

QString capFeatureToken(reducer::CapFeature f) {
    switch (f) {
    case reducer::CapFeature::Gamepad:
        return QStringLiteral("gamepad");
    case reducer::CapFeature::Triggers:
        return QStringLiteral("triggers");
    case reducer::CapFeature::Motion:
        return QStringLiteral("motion");
    case reducer::CapFeature::Touchpad:
        return QStringLiteral("touchpad");
    case reducer::CapFeature::Mouse:
        return QStringLiteral("mouse");
    case reducer::CapFeature::Rumble:
        return QStringLiteral("rumble");
    case reducer::CapFeature::TriggerRumble:
        return QStringLiteral("triggerRumble");
    case reducer::CapFeature::Lightbar:
        return QStringLiteral("lightbar");
    case reducer::CapFeature::TriggerEffects:
        return QStringLiteral("triggerEffects");
    case reducer::CapFeature::PlayerLeds:
        return QStringLiteral("playerLeds");
    case reducer::CapFeature::ExtendedButtons:
        return QStringLiteral("extendedButtons");
    case reducer::CapFeature::MicLed:
        return QStringLiteral("micLed");
    case reducer::CapFeature::Mic:
        return QStringLiteral("mic");
    case reducer::CapFeature::Speaker:
        return QStringLiteral("speaker");
    case reducer::CapFeature::HapticAudio:
        return QStringLiteral("hapticAudio");
    }
    return {};
}

QString capVerdictToken(reducer::CapVerdict v) {
    switch (v) {
    case reducer::CapVerdict::Available:
        return QStringLiteral("available");
    case reducer::CapVerdict::Unavailable:
        return QStringLiteral("unavailable");
    case reducer::CapVerdict::Pending:
        return QStringLiteral("pending");
    case reducer::CapVerdict::Off:
        return QStringLiteral("off");
    }
    return {};
}

QString capLayerToken(reducer::CapLayer l) {
    switch (l) {
    case reducer::CapLayer::Input:
        return QStringLiteral("input");
    case reducer::CapLayer::Link:
        return QStringLiteral("link");
    case reducer::CapLayer::Type:
        return QStringLiteral("type");
    case reducer::CapLayer::Host:
        return QStringLiteral("host");
    }
    return {};
}

QString applyStepToken(reducer::ApplyStepState s) {
    switch (s) {
    case reducer::ApplyStepState::Pending:
        return QStringLiteral("pending");
    case reducer::ApplyStepState::Active:
        return QStringLiteral("active");
    case reducer::ApplyStepState::Done:
        return QStringLiteral("done");
    case reducer::ApplyStepState::Failed:
        return QStringLiteral("failed");
    case reducer::ApplyStepState::Skipped:
        return QStringLiteral("skipped");
    }
    return {};
}

reducer::CapabilityInputs buildCapabilityInputs(const CapabilityQueryContext& ctx,
                                                bool includeMoonlightTriggerRumble) {
    reducer::CapabilityInputs in;
    in.linkRoutesMouse = reducer::kClientRoutesTouchpadAsMouse;
    in.globalMotionOn = ctx.globalMotionOn;
    in.globalRumbleOn = ctx.globalRumbleOn;
    in.globalTouchpadOn = ctx.globalTouchpadOn;
    in.globalLightbarOn = ctx.globalLightbarOn;

    if (ctx.slot != nullptr) {
        in.padMotion = ctx.slot->capabilities.hasMotion;
        in.padTouchpad = ctx.slot->capabilities.hasTouchpad;
        in.padLightbar = ctx.slot->capabilities.hasLightbar;
        in.padRumble = ctx.slot->capabilities.hasRumble;
        in.padTriggerRumble = ctx.hw.hasTriggerRumble;
        in.padTriggerEffects = ctx.hw.hasTriggerEffects;
        in.padPlayerLeds = ctx.hw.hasPlayerLeds;
        in.padExtendedButtons = ctx.hw.hasExtendedButtons;
        in.padMicLed = ctx.hw.hasMicLed;
        in.linkStandardEffects = ctx.hw.sdlEffects;
        in.padMic = ctx.hw.hasMic;
        in.padSpeaker = ctx.hw.hasSpeaker;
        in.padHapticAudio = ctx.hw.hasHapticAudio;
        in.linkUsb = !ctx.slot->bluetooth;
        in.padClaimable = ctx.slot->pathSupported;
        in.linkDirect =
            in.linkUsb && ctx.slot->pathSupported && ctx.desiredPath == QLatin1String("direct");
    }

    if (ctx.hostKind == QLatin1String("moonlight")) {
        in.linkDirect = false;
        in.hostIsBluetooth = false;
        in.hostResolved = !ctx.hostId.isEmpty();
        in.hostMouseControl = true;
        in.hostRumble = true;
        in.typeResolved = true;
        const std::uint8_t arrival = moonlight::arrivalTypeForBinding(ctx.type, in.padMotion);
        const std::uint8_t ceiling = moonlight::typeCapabilityCeiling(arrival);
        in.typeMotion = (ceiling & moonlight::kPadCapGyro) != 0;
        in.typeTouchpad = (ceiling & moonlight::kPadCapTouchpad) != 0;
        in.typeRumble = (ceiling & moonlight::kPadCapRumble) != 0;
        if (includeMoonlightTriggerRumble) {
            in.typeTriggerRumble = (arrival == moonlight::kPadTypeXbox) && in.typeRumble;
        }
        in.typeLightbar = (ceiling & moonlight::kPadCapRgbLed) != 0;
    } else {
        const bool hostIsBluetooth = ctx.hostKind == QLatin1String("bluetooth");
        in.hostIsBluetooth = hostIsBluetooth;
        in.hostResolved = hostIsBluetooth ? !ctx.hostId.isEmpty() : ctx.hostResolved;
        if (!hostIsBluetooth && in.hostResolved) {
            in.hostMouseControl = reducer::hostAdvertisesMouseControl(ctx.hostFeatures);
            const auto rumble =
                ctx.hostFeatures.constFind(models::toQString(catalog::kFeatureRumble));
            in.hostRumble = rumble == ctx.hostFeatures.constEnd() ? true : rumble->supported;
        }
        if (!hostIsBluetooth) {
            in.hostMic = ctx.hostAudio.mic;
            in.hostSpeaker = ctx.hostAudio.speaker;
            in.hostHapticAudio = ctx.hostAudio.hapticAudio;
        }
        if (ctx.typeDto.has_value()) {
            const auto known = catalog::knownFeatureSlugs();
            in.typeResolved = true;
            in.typeMotion = reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureMotion, known);
            in.typeTouchpad = reducer::typeOffersTouchpadDs4(*ctx.typeDto);
            in.typeRumble = reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureRumble, known);
            in.typeTriggerRumble = (ctx.type == proto::kControllerTypeXbox) && in.typeRumble;
            in.typeLightbar =
                reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureLightbar, known);
            const auto audioSlugs = catalog::audioFeatureSlugs();
            in.typeMic = reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureMic, audioSlugs);
            in.typeSpeaker =
                reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureSpeaker, audioSlugs);
            in.typeHapticAudio =
                reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureHapticAudio, audioSlugs);
            const auto feedbackSlugs = catalog::feedbackFeatureSlugs();
            in.typeTriggerEffects = reducer::isFeatureOffered(
                *ctx.typeDto, catalog::kFeatureTriggerEffects, feedbackSlugs);
            in.typePlayerLeds =
                reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeaturePlayerLeds, feedbackSlugs);
            in.typeMicLed = (ctx.type == proto::kControllerTypeDualSense ||
                             ctx.type == proto::kControllerTypeDualSenseEdge) &&
                            in.typeMic;
            const std::vector<std::string_view> extSlugs{catalog::kFeatureExtendedButtons};
            in.typeExtendedButtons =
                reducer::isFeatureOffered(*ctx.typeDto, catalog::kFeatureExtendedButtons, extSlugs);
        }
    }

    in.userMotionOn = ctx.userMotionOn;
    in.userRumbleOn = ctx.userRumbleOn;
    in.userLightbarOn = ctx.userLightbarOn;
    in.userMicOn = ctx.userMicOn;
    in.userSpeakerOn = ctx.userSpeakerOn;
    in.userTouchpadMode = ctx.userTouchpadMode;
    return in;
}

QVariantList capabilityRowsToVariantList(const std::vector<reducer::CapabilityRow>& rows) {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(rows.size()));
    for (const auto& row : rows) {
        QVariantMap m;
        m[QStringLiteral("feature")] = capFeatureToken(row.feature);
        m[QStringLiteral("inOk")] = row.inOk;
        m[QStringLiteral("linkOk")] = row.linkOk;
        m[QStringLiteral("typeOk")] = row.typeOk;
        m[QStringLiteral("hostOk")] = row.hostOk;
        m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
        m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
        m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
        out.append(m);
    }
    return out;
}

QVariantList buildCapabilityRows(const CapabilityQueryContext& ctx, bool canonical) {
    const auto in = buildCapabilityInputs(ctx, /*includeMoonlightTriggerRumble=*/canonical);
    return capabilityRowsToVariantList(canonical ? reducer::solveCanonicalCapabilities(in)
                                                 : reducer::solveCapabilities(in));
}

QVariantList buildTypeFeatureSummary(const std::optional<models::CatalogTypeDto>& dto) {
    if (!dto.has_value()) { return {}; }
    const auto known = catalog::knownFeatureSlugs();
    const std::pair<const char*, bool> rows[] = {
        {"gamepad", true},
        {"triggers", true},
        {"motion", reducer::isFeatureOffered(*dto, catalog::kFeatureMotion, known)},
        {"touchpad", reducer::typeOffersTouchpadDs4(*dto)},
        {"mouse", true},
        {"rumble", reducer::isFeatureOffered(*dto, catalog::kFeatureRumble, known)},
        {"lightbar", reducer::isFeatureOffered(*dto, catalog::kFeatureLightbar, known)},
    };
    QVariantList out;
    for (const auto& [feature, supported] : rows) {
        QVariantMap m;
        m[QStringLiteral("feature")] = QString::fromLatin1(feature);
        m[QStringLiteral("supported")] = supported;
        out.append(m);
    }
    return out;
}

QVariantMap buildSmartPreselection(const SmartPreselectionResultInput& input,
                                   const std::function<int(const QString&)>& satTypeFor,
                                   const std::function<bool(const QString&)>& satHasMemoryFor) {
    QVariantMap out;
    std::vector<reducer::DestinationCandidate> candidates;
    candidates.reserve(static_cast<std::size_t>(input.rawCandidates.size()));
    for (const auto& entry : input.rawCandidates) {
        const QVariantMap map = entry.toMap();
        reducer::DestinationCandidate c;
        c.id = map.value(QStringLiteral("id")).toString().toStdString();
        c.kind = map.value(QStringLiteral("kind")).toString() == QLatin1String("moonlight")
                     ? reducer::DestinationKind::Moonlight
                     : reducer::DestinationKind::Satellite;
        c.paired = map.value(QStringLiteral("paired")).toBool();
        c.ready = map.value(QStringLiteral("ready")).toBool();
        candidates.push_back(std::move(c));
    }

    const auto res = reducer::preselectUnboundDestination(input.currentlyBound, candidates);
    out[QStringLiteral("autoSelected")] = res.autoSelected;
    if (res.autoSelected) {
        const QString hostId = QString::fromStdString(res.hostId);
        const bool isMoon = res.hostKind == reducer::DestinationKind::Moonlight;
        out[QStringLiteral("hostId")] = hostId;
        out[QStringLiteral("hostKind")] =
            isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
        out[QStringLiteral("emulateType")] =
            isMoon ? models::kMoonlightDeviceAuto : satTypeFor(hostId);
        out[QStringLiteral("hasLastUsed")] = isMoon ? false : satHasMemoryFor(hostId);
    } else {
        out[QStringLiteral("hostId")] =
            input.currentlyBound
                ? (input.boundMoonId.isEmpty() ? input.boundSatId : input.boundMoonId)
                : QString();
        out[QStringLiteral("hostKind")] =
            !input.boundMoonId.isEmpty()
                ? QStringLiteral("moonlight")
                : (!input.boundSatId.isEmpty() ? QStringLiteral("satellite") : QString());
        out[QStringLiteral("emulateType")] = 0;
        out[QStringLiteral("hasLastUsed")] = false;
    }
    return out;
}

} // namespace dish::qml
