// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AppLibraryCoordinator.h"

#include "source/library/AppArtworkCache.h"

namespace dish::composer {

AppLibraryCoordinator::AppLibraryCoordinator(QObject* parent)
    : QObject(parent), gamesModel_(this), launchersModel_(this) {
    gamesModel_.setGamesOnly(true);
    launchersModel_.setLaunchersOnly(true);
}

void AppLibraryCoordinator::setArtworkCache(
    std::shared_ptr<source::library::AppArtworkCache> cache) {
    artworkCache_ = std::move(cache);
}

void AppLibraryCoordinator::storeSatelliteLibrary(const QString& pcId,
                                                  const models::ScreenLibraryDto& lib) {
    satelliteLibraries_.insert(pcId, lib);
    if (artworkCache_ != nullptr) { artworkCache_->saveLibraryMetadata(pcId, lib.apps); }
}

void AppLibraryCoordinator::loadOfflineFallbackIfMissing(const QString& pcId) {
    if (pcId.isEmpty() || satelliteLibraries_.contains(pcId) || artworkCache_ == nullptr) {
        return;
    }
    const auto offlineApps = artworkCache_->loadLibraryMetadata(pcId);
    if (!offlineApps.isEmpty()) {
        models::ScreenLibraryDto cached;
        cached.apps = offlineApps;
        satelliteLibraries_.insert(pcId, std::move(cached));
    }
}

bool AppLibraryCoordinator::toggleFavorite(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return false; }
    bool nextFav = false;
    if (satelliteLibraries_.contains(pcId)) {
        auto lib = satelliteLibraries_.value(pcId);
        for (auto& app : lib.apps) {
            if (app.id == appId) {
                app.favorite = !app.favorite;
                nextFav = app.favorite;
                break;
            }
        }
        satelliteLibraries_.insert(pcId, lib);
        if (artworkCache_ != nullptr) { artworkCache_->saveLibraryMetadata(pcId, lib.apps); }
    }
    if (activePcId_ == pcId) {
        gamesModel_.setFavorite(appId, nextFav);
        launchersModel_.setFavorite(appId, nextFav);
    }
    return nextFav;
}

void AppLibraryCoordinator::storeMoonlightApps(const QString& pcId, QList<net::MoonlightApp> apps) {
    moonlightAppsByHost_.insert(pcId, std::move(apps));
}

void AppLibraryCoordinator::purgeConnection(const QString& pcId) {
    if (artworkCache_ != nullptr) { artworkCache_->purgeConnection(pcId); }
    satelliteLibraries_.remove(pcId);
    moonlightAppsByHost_.remove(pcId);
    fetchInFlight_.remove(pcId);
}

void AppLibraryCoordinator::updateLiveStates(const QString& activeAppId, bool activeStarting,
                                             const QString& closingId,
                                             const QString& stillRunningId) {
    gamesModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
    launchersModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
}

void AppLibraryCoordinator::setModelsApps(const QString& pcId,
                                          const QList<models::ScreenAppDto>& merged,
                                          const QSet<QString>& customSettingsIds) {
    gamesModel_.setCustomSettingsAppIds(customSettingsIds);
    launchersModel_.setCustomSettingsAppIds(customSettingsIds);
    gamesModel_.setApps(pcId, merged);
    launchersModel_.setApps(pcId, merged);
}

} // namespace dish::composer
