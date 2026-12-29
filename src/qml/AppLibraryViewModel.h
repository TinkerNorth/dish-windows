// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.library`) owning AppLibraryModel gamesModel_ and
// launchersModel_ cleanly in Layer-L7 over composer::AppLibraryCoordinator.

#pragma once

#include "Models/ScreenModels.h"
#include "Network/MoonlightHttpClient.h"
#include "composer/MultiStreamTypes.h"
#include "qml/AppLibraryModel.h"

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace dish::composer {
class AppLibraryCoordinator;
} // namespace dish::composer

namespace dish::repository {
class IOfflineAppLibraryStore;
} // namespace dish::repository

namespace dish::qml {

struct AppLibraryPorts {
    std::function<bool(const QString&)> isMoonlightHost;
    std::function<void(const QString&)> refreshMoonlightApps;
    std::function<QList<net::MoonlightApp>(const QString&)> cachedMoonlightApps;
    std::function<QString(const QString&)> moonlightRunningAppName;
    std::function<bool(const QString&)> moonlightAppsInFlight;
    std::function<bool(const QString&)> isMoonlightPlayActiveFor;
    std::function<QString()> moonlightPlayAppId;
    std::function<bool(const QString&, const QString&, const QString&,
                       std::function<void(const models::ScreenLibraryDto&)>)>
        fetchSatelliteLibrary;
    std::function<composer::PcScreenView(const QString&)> satelliteScreenSnapshot;
    std::function<QSet<QString>(const QString&)> customizedAppIdsForPc;
    std::function<void()> notifyScreenStateChanged;
};

class AppLibraryViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::AppLibraryModel* gamesModel READ gamesModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* launchersModel READ launchersModel CONSTANT)

  public:
    AppLibraryViewModel(composer::AppLibraryCoordinator* library, AppLibraryPorts ports,
                        QObject* parent = nullptr);
    ~AppLibraryViewModel() override = default;

    AppLibraryModel* gamesModel() { return &gamesModel_; }
    AppLibraryModel* launchersModel() { return &launchersModel_; }

    void setArtworkCache(std::shared_ptr<repository::IOfflineAppLibraryStore> cache);
    void syncModelsFor(const QString& pcId, bool liveStateOnly = false);
    void notifyMoonlightAppsReady(const QString& pcId);

    Q_INVOKABLE void bindLibraryPc(const QString& pcId);
    Q_INVOKABLE void refreshAppLibrary(const QString& pcId);
    Q_INVOKABLE bool isAppLibraryScanning(const QString& pcId) const;
    Q_INVOKABLE QVariantMap appLibraryView(const QString& pcId, const QString& searchQuery,
                                           const QString& filterChip,
                                           const QString& sortMode) const;
    Q_INVOKABLE QVariantList allAppsForPc(const QString& pcId) const;
    Q_INVOKABLE void toggleAppFavorite(const QString& pcId, const QString& appId);
    Q_INVOKABLE QVariantList libraryAppContextMenuItems(bool running, bool closable,
                                                        bool stillRunning, bool isDesktop) const;
    Q_INVOKABLE QVariantList moonlightAppsFor(const QString& pcId) const;

  signals:
    void appLibraryChanged(const QString& pcId);

  private:
    bool isMoonlight(const QString& pcId) const;

    composer::AppLibraryCoordinator* library_ = nullptr;
    AppLibraryPorts ports_;
    AppLibraryModel gamesModel_;
    AppLibraryModel launchersModel_;
};

} // namespace dish::qml
