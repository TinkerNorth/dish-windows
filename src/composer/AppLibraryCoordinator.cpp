// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AppLibraryCoordinator.h"

#include <utility>

namespace dish::composer {

AppLibraryCoordinator::AppLibraryCoordinator(QObject* parent) : QObject(parent) {}

void AppLibraryCoordinator::setOfflineStore(
    std::shared_ptr<repository::IOfflineAppLibraryStore> store) {
    offlineStore_ = std::move(store);
}

void AppLibraryCoordinator::storeSatelliteLibrary(const QString& pcId,
                                                  const models::ScreenLibraryDto& lib) {
    satelliteLibraries_.insert(pcId, lib);
    if (offlineStore_ != nullptr) { offlineStore_->saveLibraryMetadata(pcId, lib.apps); }
    emit libraryChanged(pcId);
}

void AppLibraryCoordinator::loadOfflineFallbackIfMissing(const QString& pcId) {
    if (pcId.isEmpty() || satelliteLibraries_.contains(pcId) || offlineStore_ == nullptr) {
        return;
    }
    const auto offlineApps = offlineStore_->loadLibraryMetadata(pcId);
    if (!offlineApps.isEmpty()) {
        models::ScreenLibraryDto cached;
        cached.apps = offlineApps;
        satelliteLibraries_.insert(pcId, std::move(cached));
        emit libraryChanged(pcId);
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
        if (offlineStore_ != nullptr) { offlineStore_->saveLibraryMetadata(pcId, lib.apps); }
    }
    emit favoriteChanged(pcId, appId, nextFav);
    return nextFav;
}

void AppLibraryCoordinator::storeMoonlightApps(const QString& pcId, QList<net::MoonlightApp> apps) {
    moonlightAppsByHost_.insert(pcId, std::move(apps));
    emit libraryChanged(pcId);
}

void AppLibraryCoordinator::purgeConnection(const QString& pcId) {
    if (offlineStore_ != nullptr) { offlineStore_->purgeConnection(pcId); }
    satelliteLibraries_.remove(pcId);
    moonlightAppsByHost_.remove(pcId);
    fetchInFlight_.remove(pcId);
    emit libraryChanged(pcId);
}

} // namespace dish::composer
