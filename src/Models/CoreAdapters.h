// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin dish_io (Layer L2) Qt-DTO bridges over pure dish_pure_core reducers and
// catalog translators so dish_pure_core stays 100% Qt-free while Qt callers
// retain zero-duplication typed helpers.

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "core/catalog/BundledCatalog.h"
#include "core/catalog/CatalogTypes.h"
#include "core/catalog/LegacyCatalogTranslator.h"
#include "core/moonlight/MoonlightBindingReattach.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/EmulateSeed.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/PickerVisibility.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace dish::models {

inline QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

inline QStringList toQStringList(const std::vector<std::string_view>& items) {
    QStringList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto sv : items) { out.append(toQString(sv)); }
    return out;
}

inline catalog::CatalogTypeFact toCatalogTypeFact(const CatalogTypeDto& dto) {
    catalog::CatalogTypeFact fact;
    fact.id = dto.id;
    fact.slug = dto.slug.toStdString();
    fact.name = dto.name.toStdString();
    fact.shortName = dto.shortName.toStdString();
    fact.features.reserve(static_cast<std::size_t>(dto.features.size()));
    for (auto it = dto.features.constBegin(); it != dto.features.constEnd(); ++it) {
        catalog::CatalogFeatureFact f;
        f.supported = it.value().supported;
        f.modes.reserve(static_cast<std::size_t>(it.value().modes.size()));
        for (const auto& m : it.value().modes) { f.modes.push_back(m.toStdString()); }
        fact.features.push_back(catalog::CatalogFeatureEntry{it.key().toStdString(), std::move(f)});
    }
    if (dto.emulates.has_value()) {
        catalog::CatalogEmulatesFact e;
        e.sdlType = dto.emulates->sdlType.toStdString();
        e.usb.reserve(static_cast<std::size_t>(dto.emulates->usb.size()));
        for (const auto& u : dto.emulates->usb) { e.usb.push_back(u.toStdString()); }
        fact.emulates = std::move(e);
    }
    return fact;
}

inline CatalogTypeDto fromCatalogTypeFact(const catalog::CatalogTypeFact& fact) {
    CatalogTypeDto dto;
    dto.id = fact.id;
    dto.slug = QString::fromStdString(fact.slug);
    dto.name = QString::fromStdString(fact.name);
    dto.shortName = QString::fromStdString(fact.shortName);
    for (const auto& entry : fact.features) {
        CatalogFeatureDto cf;
        cf.supported = entry.value.supported;
        for (const auto& m : entry.value.modes) { cf.modes.append(QString::fromStdString(m)); }
        dto.features.insert(QString::fromStdString(entry.key), std::move(cf));
    }
    if (fact.emulates.has_value()) {
        CatalogEmulatesDto ce;
        ce.sdlType = QString::fromStdString(fact.emulates->sdlType);
        for (const auto& u : fact.emulates->usb) { ce.usb.append(QString::fromStdString(u)); }
        dto.emulates = std::move(ce);
    }
    return dto;
}

inline std::vector<catalog::CatalogHostFeatureEntry>
toHostFeatureFacts(const QHash<QString, CatalogHostFeatureDto>& hostFeatures) {
    std::vector<catalog::CatalogHostFeatureEntry> out;
    out.reserve(static_cast<std::size_t>(hostFeatures.size()));
    for (auto it = hostFeatures.constBegin(); it != hostFeatures.constEnd(); ++it) {
        out.push_back(catalog::CatalogHostFeatureEntry{
            it.key().toStdString(), catalog::CatalogHostFeatureFact{it.value().supported}});
    }
    return out;
}

inline catalog::CatalogFact toCatalogFact(const CatalogDto& dto) {
    catalog::CatalogFact fact;
    fact.catalogVersion = dto.catalogVersion;
    fact.controllerTypes.reserve(static_cast<std::size_t>(dto.controllerTypes.size()));
    for (const auto& t : dto.controllerTypes) {
        fact.controllerTypes.push_back(toCatalogTypeFact(t));
    }
    fact.hostFeatures = toHostFeatureFacts(dto.hostFeatures);
    return fact;
}

inline std::optional<catalog::CatalogFact>
toOptionalCatalogFact(const std::optional<CatalogDto>& c) {
    if (!c.has_value()) { return std::nullopt; }
    return toCatalogFact(*c);
}

inline reducer::PickerLinkKind toPickerLinkKind(LinkState live) noexcept {
    switch (live) {
    case LinkState::Connected:
        return reducer::PickerLinkKind::Connected;
    case LinkState::Unstable:
        return reducer::PickerLinkKind::Unstable;
    case LinkState::Connecting:
        return reducer::PickerLinkKind::Connecting;
    case LinkState::Ready:
        return reducer::PickerLinkKind::Ready;
    case LinkState::Found:
        return reducer::PickerLinkKind::Found;
    case LinkState::Saved:
        return reducer::PickerLinkKind::Saved;
    case LinkState::Stale:
        return reducer::PickerLinkKind::Stale;
    }
    return reducer::PickerLinkKind::Saved;
}

} // namespace dish::models

namespace dish::catalog {

inline models::CatalogDto normalizeCatalog(const models::CatalogDto& fetched) {
    if (fetched.catalogVersion >= kCatalogVersionCurrent) { return fetched; }
    const auto normalized = normalizeCatalogFact(models::toCatalogFact(fetched));
    models::CatalogDto out = fetched;
    out.catalogVersion = normalized.catalogVersion;
    out.controllerTypes.clear();
    out.controllerTypes.reserve(static_cast<qsizetype>(normalized.controllerTypes.size()));
    for (const auto& t : normalized.controllerTypes) {
        out.controllerTypes.append(models::fromCatalogTypeFact(t));
    }
    return out;
}

} // namespace dish::catalog

namespace dish::reducer {

inline HostAudioFacts hostAudioFactsFrom(const models::CapabilitiesDto& caps) {
    HostAudioFacts f;
    f.blockPresent = caps.hasControllerAudioBlock;
    f.enabled = caps.controllerAudioEnabled;
    f.mic = caps.controllerAudioMic;
    f.speaker = caps.controllerAudioSpeaker;
    f.hapticAudio = caps.controllerAudioHapticAudio;
    for (const auto& b : caps.backends) {
        if (b.available && b.audio) {
            f.anyBackendAudio = true;
            break;
        }
    }
    return f;
}

inline HostAudioVerdict resolveHostControllerAudio(const models::CapabilitiesDto& caps) {
    return resolveHostControllerAudio(hostAudioFactsFrom(caps));
}

inline bool isAvailableForPicker(models::LinkState live) noexcept {
    return isAvailableForPickerKind(models::toPickerLinkKind(live));
}

inline QList<models::ConnectionSummary>
connectionsVisibleInPicker(const QList<models::ConnectionSummary>& all,
                           const std::optional<QString>& boundConnectionId) {
    std::vector<PickerConnectionFact> facts;
    facts.reserve(static_cast<std::size_t>(all.size()));
    for (const auto& c : all) {
        facts.push_back({c.id.toStdString(), models::toPickerLinkKind(c.live)});
    }
    std::optional<std::string> boundStd;
    if (boundConnectionId.has_value()) { boundStd = boundConnectionId->toStdString(); }
    const auto indices = pickerVisibleIndices(facts, boundStd);
    QList<models::ConnectionSummary> visible;
    visible.reserve(static_cast<qsizetype>(indices.size()));
    for (const std::size_t idx : indices) { visible.push_back(all[static_cast<qsizetype>(idx)]); }
    return visible;
}

inline QList<models::DiscoveredServer>
serversVisibleInFound(const QList<models::DiscoveredServer>& discovered,
                      const QSet<QString>& connectionRowIds) {
    std::vector<std::string> ids;
    ids.reserve(static_cast<std::size_t>(discovered.size()));
    for (const auto& s : discovered) { ids.push_back(s.id().toStdString()); }
    std::unordered_set<std::string> rows;
    rows.reserve(static_cast<std::size_t>(connectionRowIds.size()));
    for (const auto& id : connectionRowIds) { rows.insert(id.toStdString()); }
    const auto indices = foundVisibleIndices(ids, rows);
    QList<models::DiscoveredServer> visible;
    visible.reserve(static_cast<qsizetype>(indices.size()));
    for (const std::size_t idx : indices) {
        visible.push_back(discovered[static_cast<qsizetype>(idx)]);
    }
    return visible;
}

inline bool isTypeOfferable(const models::CatalogTypeDto& type) {
    return !type.name.isEmpty() || !type.shortName.isEmpty();
}

inline bool typeOffersTouchpadDs4(const models::CatalogTypeDto& type) {
    return typeOffersTouchpadDs4(models::toCatalogTypeFact(type));
}

inline bool catalogTypeOffersTouchpadDs4(const models::CatalogDto& catalog, int typeId) {
    return catalogTypeOffersTouchpadDs4(models::toCatalogFact(catalog), typeId);
}

inline bool
hostAdvertisesMouseControl(const QHash<QString, models::CatalogHostFeatureDto>& hostFeatures) {
    return hostAdvertisesMouseControl(models::toHostFeatureFacts(hostFeatures));
}

inline bool boundTypeOffersTouchpadDs4(int typeId,
                                       const std::optional<models::CatalogDto>& catalog) {
    return boundTypeOffersTouchpadDs4(typeId, models::toOptionalCatalogFact(catalog));
}

inline bool boundTypeOffersTouchpadDs4(int typeId, std::nullopt_t) {
    return boundTypeOffersTouchpadDs4(typeId, std::optional<catalog::CatalogFact>{});
}

inline std::uint8_t declaredTouchpadMode(const std::optional<std::string>& storedPick,
                                         bool padHasTouchpad, int typeId,
                                         const std::optional<models::CatalogDto>& catalog) {
    return declaredTouchpadMode(storedPick, padHasTouchpad, typeId,
                                models::toOptionalCatalogFact(catalog));
}

inline std::uint8_t declaredTouchpadMode(const std::optional<std::string>& storedPick,
                                         bool padHasTouchpad, int typeId, std::nullopt_t) {
    return declaredTouchpadMode(storedPick, padHasTouchpad, typeId,
                                std::optional<catalog::CatalogFact>{});
}

inline bool boundHostAdvertisesMouseControl(const std::optional<models::CatalogDto>& catalog) {
    return boundHostAdvertisesMouseControl(models::toOptionalCatalogFact(catalog));
}

inline bool boundHostAdvertisesMouseControl(std::nullopt_t) {
    return boundHostAdvertisesMouseControl(std::optional<catalog::CatalogFact>{});
}

inline TrackpadPick boundTrackpadPick(const std::optional<std::string>& storedPick,
                                      SteamTrackpads model, int typeId,
                                      const std::optional<models::CatalogDto>& catalog) {
    return boundTrackpadPick(storedPick, model, typeId, models::toOptionalCatalogFact(catalog));
}

inline TrackpadPick boundTrackpadPick(const std::optional<std::string>& storedPick,
                                      SteamTrackpads model, int typeId, std::nullopt_t) {
    return boundTrackpadPick(storedPick, model, typeId, std::optional<catalog::CatalogFact>{});
}

inline std::uint8_t declaredSteamTouchpadMode(const std::optional<std::string>& storedPick,
                                              SteamTrackpads model, int typeId,
                                              const std::optional<models::CatalogDto>& catalog) {
    return declaredSteamTouchpadMode(storedPick, model, typeId,
                                     models::toOptionalCatalogFact(catalog));
}

inline std::uint8_t declaredSteamTouchpadMode(const std::optional<std::string>& storedPick,
                                              SteamTrackpads model, int typeId, std::nullopt_t) {
    return declaredSteamTouchpadMode(storedPick, model, typeId,
                                     std::optional<catalog::CatalogFact>{});
}

inline int seedControllerType(std::optional<int> userOverride,
                              const std::optional<models::CatalogDto>& catalog,
                              const QString& sdlTypeSlug, const QString& vidPid) {
    return seedControllerType(userOverride, models::toOptionalCatalogFact(catalog),
                              sdlTypeSlug.toStdString(), vidPid.toStdString());
}

inline int seedControllerType(std::optional<int> userOverride, std::nullopt_t,
                              const QString& sdlTypeSlug, const QString& vidPid) {
    return seedControllerType(userOverride, std::optional<catalog::CatalogFact>{},
                              sdlTypeSlug.toStdString(), vidPid.toStdString());
}

inline int seedControllerType(std::optional<int> userOverride,
                              const std::optional<models::CatalogDto>& catalog) {
    return seedControllerType(userOverride, models::toOptionalCatalogFact(catalog));
}

inline int seedControllerType(std::optional<int> userOverride, std::nullopt_t) {
    return seedControllerType(userOverride, std::optional<catalog::CatalogFact>{});
}

inline bool isFeatureOffered(const models::CatalogTypeDto& type, std::string_view featureSlug,
                             const std::vector<std::string_view>& known) {
    return isFeatureOffered(models::toCatalogTypeFact(type), featureSlug, known);
}

inline bool isFeatureOffered(const models::CatalogTypeDto& type, const QString& featureSlug,
                             const QStringList& known) {
    if (!known.contains(featureSlug)) { return false; }
    const auto it = type.features.constFind(featureSlug);
    return it != type.features.constEnd() && it->supported;
}

inline bool emulatesMatches(const models::CatalogEmulatesDto& hint, const QString& sdlTypeSlug,
                            const QString& vidPid) {
    catalog::CatalogEmulatesFact fact;
    fact.sdlType = hint.sdlType.toStdString();
    for (const auto& u : hint.usb) { fact.usb.push_back(u.toStdString()); }
    return emulatesMatches(fact, sdlTypeSlug.toStdString(), vidPid.toStdString());
}

inline std::optional<int> seedFromEmulates(const QList<models::CatalogTypeDto>& offeredTypes,
                                           const QString& sdlTypeSlug, const QString& vidPid) {
    std::vector<catalog::CatalogTypeFact> facts;
    facts.reserve(static_cast<std::size_t>(offeredTypes.size()));
    for (const auto& t : offeredTypes) { facts.push_back(models::toCatalogTypeFact(t)); }
    return seedFromEmulates(facts, sdlTypeSlug.toStdString(), vidPid.toStdString());
}

} // namespace dish::reducer

namespace dish::moonlight {

struct PresentPadQt {
    QString slotId;
    QString identity;
    bool bindable = true;
};

struct ReattachQt {
    models::MoonlightBinding binding;
    QString slotId;
    QString identity;
};

inline QList<ReattachQt> bindingsToReattach(const QList<models::MoonlightBinding>& standing,
                                            const QList<PresentPadQt>& present,
                                            const QSet<QString>& moonlightBoundSlotIds) {
    std::vector<MoonlightBindingFact> standingFacts;
    standingFacts.reserve(static_cast<std::size_t>(standing.size()));
    for (const auto& b : standing) {
        standingFacts.push_back({b.slotId.toStdString(), b.hostId.toStdString(), b.controllerType,
                                 b.padIdentity.toStdString()});
    }
    std::vector<PresentPad> presentFacts;
    presentFacts.reserve(static_cast<std::size_t>(present.size()));
    for (const auto& p : present) {
        presentFacts.push_back({p.slotId.toStdString(), p.identity.toStdString(), p.bindable});
    }
    std::unordered_set<std::string> boundSet;
    boundSet.reserve(static_cast<std::size_t>(moonlightBoundSlotIds.size()));
    for (const auto& id : moonlightBoundSlotIds) { boundSet.insert(id.toStdString()); }

    const auto pureOut = bindingsToReattach(standingFacts, presentFacts, boundSet);
    QList<ReattachQt> out;
    out.reserve(static_cast<qsizetype>(pureOut.size()));
    for (const auto& r : pureOut) {
        models::MoonlightBinding b;
        b.slotId = QString::fromStdString(r.binding.slotId);
        b.hostId = QString::fromStdString(r.binding.hostId);
        b.controllerType = r.binding.controllerType;
        b.padIdentity = QString::fromStdString(r.binding.padIdentity);
        out.append(
            {std::move(b), QString::fromStdString(r.slotId), QString::fromStdString(r.identity)});
    }
    return out;
}

} // namespace dish::moonlight
