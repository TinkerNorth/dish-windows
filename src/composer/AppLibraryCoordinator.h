// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns unified Satellite + Moonlight app library state, offline artwork/metadata
// caching, favorites, and surgical AppLibraryModel updates.

#pragma once

#include "Models/Models.h"
#include "Network/MoonlightHost.h"
#include "Network/MoonlightHttpClient.h"
#include "qml/AppLibraryModel.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <memory>

namespace dish::source::library {
class AppArtworkCache;
} // namespace dish::source::library

namespace dish::composer {

class AppLibraryCoordinator : public QObject {
    Q_OBJECT

  public:
    explicit AppLibraryCoordinator(QObject* parent = nullptr);

    dish::qml::AppLibraryModel* gamesModel() noexcept { return &gamesModel_; }
    dish::qml::AppLibraryModel* launchersModel() noexcept { return &launchersModel_; }

    void setArtworkCache(std::shared_ptr<source::library::AppArtworkCache> cache);
    std::shared_ptr<source::library::AppArtworkCache> artworkCache() const noexcept {
        return artworkCache_;
    }

    const QString& activePcId() const noexcept { return activePcId_; }
    void setActivePcId(const QString& pcId) { activePcId_ = pcId; }

    bool isFetchInFlight(const QString& pcId) const { return fetchInFlight_.value(pcId, false); }
    void setFetchInFlight(const QString& pcId, bool inFlight) {
        fetchInFlight_.insert(pcId, inFlight);
    }

    bool hasSatelliteLibrary(const QString& pcId) const {
        return satelliteLibraries_.contains(pcId);
    }
    models::ScreenLibraryDto satelliteLibrary(const QString& pcId) const {
        return satelliteLibraries_.value(pcId);
    }
    void storeSatelliteLibrary(const QString& pcId, const models::ScreenLibraryDto& lib);
    void loadOfflineFallbackIfMissing(const QString& pcId);
    bool toggleFavorite(const QString& pcId, const QString& appId);

    void storeMoonlightApps(const QString& pcId, QList<net::MoonlightApp> apps);
    QList<net::MoonlightApp> moonlightApps(const QString& pcId) const {
        return moonlightAppsByHost_.value(pcId);
    }
    void purgeConnection(const QString& pcId);

    void updateLiveStates(const QString& activeAppId, bool activeStarting, const QString& closingId,
                          const QString& stillRunningId);
    void setModelsApps(const QString& pcId, const QList<models::ScreenAppDto>& merged,
                       const QSet<QString>& customSettingsIds);

  private:
    dish::qml::AppLibraryModel gamesModel_;
    dish::qml::AppLibraryModel launchersModel_;
    QString activePcId_;
    QHash<QString, models::ScreenLibraryDto> satelliteLibraries_;
    QHash<QString, bool> fetchInFlight_;
    QHash<QString, QList<net::MoonlightApp>> moonlightAppsByHost_;
    std::shared_ptr<source::library::AppArtworkCache> artworkCache_;
};

} // namespace dish::composer
