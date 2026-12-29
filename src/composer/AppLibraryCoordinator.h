// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure QtCore-only coordinator owning unified Satellite + Moonlight app library
// state, offline metadata persistence (via IOfflineAppLibraryStore), and
// favorites. Emits typed data signals; QML models (AppLibraryModel) live
// exclusively in src/qml/.

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightHttpClient.h"
#include "repository/OfflineAppLibraryStore.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <memory>

namespace dish::composer {

class AppLibraryCoordinator : public QObject {
    Q_OBJECT

  public:
    explicit AppLibraryCoordinator(QObject* parent = nullptr);

    void setOfflineStore(std::shared_ptr<repository::IOfflineAppLibraryStore> store);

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

  signals:
    void libraryChanged(const QString& pcId);
    void favoriteChanged(const QString& pcId, const QString& appId, bool favorite);

  private:
    QString activePcId_;
    QHash<QString, models::ScreenLibraryDto> satelliteLibraries_;
    QHash<QString, bool> fetchInFlight_;
    QHash<QString, QList<net::MoonlightApp>> moonlightAppsByHost_;
    std::shared_ptr<repository::IOfflineAppLibraryStore> offlineStore_;
};

} // namespace dish::composer
