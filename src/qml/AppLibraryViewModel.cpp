// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppLibraryViewModel.h"

#include "composer/AppLibraryCoordinator.h"
#include "core/library/GameLibraryFilter.h"
#include "core/reducer/CardContextMenu.h"
#include "qml/PlayViewMaps.h"

#include <QHash>
#include <QLocale>
#include <QPointer>
#include <QStringList>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace dish::qml {

AppLibraryViewModel::AppLibraryViewModel(composer::AppLibraryCoordinator* library,
                                         AppLibraryPorts ports, QObject* parent)
    : QObject(parent), library_(library), ports_(std::move(ports)), gamesModel_(this),
      launchersModel_(this) {
    gamesModel_.setGamesOnly(true);
    launchersModel_.setLaunchersOnly(true);
    if (library_ != nullptr) {
        QObject::connect(library_, &composer::AppLibraryCoordinator::favoriteChanged, this,
                         [this](const QString& pcId, const QString& appId, bool favorite) {
                             if (library_->activePcId() == pcId) {
                                 gamesModel_.setFavorite(appId, favorite);
                                 launchersModel_.setFavorite(appId, favorite);
                             }
                         });
    }
}

bool AppLibraryViewModel::isMoonlight(const QString& pcId) const {
    return ports_.isMoonlightHost && ports_.isMoonlightHost(pcId);
}

void AppLibraryViewModel::setArtworkCache(
    std::shared_ptr<repository::IOfflineAppLibraryStore> cache) {
    if (library_ != nullptr) { library_->setOfflineStore(std::move(cache)); }
}

void AppLibraryViewModel::notifyMoonlightAppsReady(const QString& pcId) {
    if (library_ != nullptr && library_->activePcId() == pcId) {
        syncModelsFor(pcId, /*liveStateOnly=*/false);
    }
    emit appLibraryChanged(pcId);
}

void AppLibraryViewModel::bindLibraryPc(const QString& pcId) {
    if (library_ == nullptr) { return; }
    library_->setActivePcId(pcId);
    if (!pcId.isEmpty() && !isMoonlight(pcId)) { library_->loadOfflineFallbackIfMissing(pcId); }
    syncModelsFor(pcId, /*liveStateOnly=*/false);
}

void AppLibraryViewModel::refreshAppLibrary(const QString& pcId) {
    if (library_ == nullptr || pcId.isEmpty()) { return; }
    if (isMoonlight(pcId)) {
        if (ports_.refreshMoonlightApps) { ports_.refreshMoonlightApps(pcId); }
        return;
    }
    if (library_->isFetchInFlight(pcId)) { return; }
    library_->setFetchInFlight(pcId, true);
    const QString etag = library_->satelliteLibrary(pcId).etag;
    const QStringList langs = QLocale::system().uiLanguages();
    const QString acceptLang = (!langs.isEmpty() && !langs.first().trimmed().isEmpty())
                                   ? langs.first().trimmed()
                                   : QStringLiteral("en");
    QPointer<AppLibraryViewModel> self(this);
    const bool sent =
        ports_.fetchSatelliteLibrary &&
        ports_.fetchSatelliteLibrary(
            pcId, acceptLang, etag, [self, pcId](const models::ScreenLibraryDto& lib) {
                if (self == nullptr || self->library_ == nullptr) { return; }
                self->library_->setFetchInFlight(pcId, false);
                if (lib.reachable && lib.httpStatus == 200) {
                    self->library_->storeSatelliteLibrary(pcId, lib);
                } else if (lib.notModified && self->library_->hasSatelliteLibrary(pcId)) {
                    auto cached = self->library_->satelliteLibrary(pcId);
                    cached.scanning = false;
                    if (!lib.etag.isEmpty()) { cached.etag = lib.etag; }
                    self->library_->storeSatelliteLibrary(pcId, cached);
                }
                self->syncModelsFor(pcId, /*liveStateOnly=*/false);
                emit self->appLibraryChanged(pcId);
                if (self->ports_.notifyScreenStateChanged) {
                    self->ports_.notifyScreenStateChanged();
                }
            });
    if (!sent) {
        library_->setFetchInFlight(pcId, false);
        library_->loadOfflineFallbackIfMissing(pcId);
        syncModelsFor(pcId, /*liveStateOnly=*/false);
    } else {
        emit appLibraryChanged(pcId);
    }
}

void AppLibraryViewModel::syncModelsFor(const QString& pcId, bool liveStateOnly) {
    if (library_ == nullptr || pcId.isEmpty() || pcId != library_->activePcId()) { return; }
    if (liveStateOnly) {
        QString activeAppId;
        bool activeStarting = false;
        QString closingId;
        QString stillRunningId;
        if (isMoonlight(pcId)) {
            if (ports_.isMoonlightPlayActiveFor && ports_.isMoonlightPlayActiveFor(pcId) &&
                ports_.moonlightPlayAppId) {
                activeAppId = ports_.moonlightPlayAppId();
            }
        } else if (ports_.satelliteScreenSnapshot) {
            const auto snap = ports_.satelliteScreenSnapshot(pcId);
            if (snap.hasLiveState && snap.liveState.app.has_value()) {
                activeAppId = snap.liveState.app->id;
                activeStarting = snap.liveState.app->state == QLatin1String("starting");
            }
            if (snap.closingApp) { closingId = snap.closingAppId; }
            if (snap.appStillRunning) { stillRunningId = snap.stillRunningAppId; }
        }
        gamesModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
        launchersModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
        return;
    }

    QList<models::ScreenAppDto> merged;
    if (isMoonlight(pcId)) {
        QList<net::MoonlightApp> apps = library_->moonlightApps(pcId);
        if (apps.isEmpty() && ports_.cachedMoonlightApps) {
            apps = ports_.cachedMoonlightApps(pcId);
        }
        const QString runningName =
            ports_.moonlightRunningAppName ? ports_.moonlightRunningAppName(pcId) : QString();
        const bool isLive =
            ports_.isMoonlightPlayActiveFor && ports_.isMoonlightPlayActiveFor(pcId);
        const QString activeAppId =
            ports_.moonlightPlayAppId ? ports_.moonlightPlayAppId() : QString();
        merged.reserve(apps.size());
        for (const auto& app : apps) {
            models::ScreenAppDto dto;
            dto.id = app.id;
            dto.name = app.title.isEmpty() ? app.id : app.title;
            const QString lowerTitle = dto.name.toLower();
            const bool isDesk = lowerTitle == QLatin1String("desktop") ||
                                lowerTitle == QLatin1String("virtual display");
            const bool isLauncher = lowerTitle.contains(QLatin1String("big picture")) ||
                                    lowerTitle.contains(QLatin1String("playnite"));
            dto.kind =
                isDesk ? QStringLiteral("desktop")
                       : (isLauncher ? QStringLiteral("steamBigPicture") : QStringLiteral("game"));
            dto.category = isDesk
                               ? QStringLiteral("desktop")
                               : (isLauncher ? QStringLiteral("launcher") : QStringLiteral("game"));
            dto.source = QStringLiteral("moonlight");
            dto.running = isLive && (activeAppId == app.id ||
                                     (!runningName.isEmpty() && runningName == app.title));
            dto.closable = !isDesk;
            dto.installed = true;
            dto.hdrSupported = app.hdrSupported;
            dto.hasArt = true;
            dto.art.cover.available = true;
            dto.art.cover.aspect = QStringLiteral("2:3");
            merged.append(std::move(dto));
        }
    } else if (ports_.satelliteScreenSnapshot) {
        const auto snap = ports_.satelliteScreenSnapshot(pcId);
        QHash<QString, models::ScreenAppDto> byId;
        QStringList order;
        if (library_->hasSatelliteLibrary(pcId)) {
            for (const auto& app : library_->satelliteLibrary(pcId).apps) {
                if (app.id.isEmpty()) { continue; }
                if (!byId.contains(app.id)) { order.append(app.id); }
                byId.insert(app.id, app);
            }
        }
        const QList<models::ScreenAppDto>& screenApps =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        for (const auto& liveApp : screenApps) {
            if (liveApp.id.isEmpty()) { continue; }
            if (byId.contains(liveApp.id)) {
                auto& dst = byId[liveApp.id];
                dst.running = liveApp.running;
                dst.closing = liveApp.closing;
                dst.stillRunning = liveApp.stillRunning;
                if (!liveApp.closeState.isEmpty()) { dst.closeState = liveApp.closeState; }
            } else {
                order.append(liveApp.id);
                byId.insert(liveApp.id, liveApp);
            }
        }
        merged.reserve(order.size());
        for (const QString& id : order) { merged.append(byId.value(id)); }
    }
    const QSet<QString> customIds =
        ports_.customizedAppIdsForPc ? ports_.customizedAppIdsForPc(pcId) : QSet<QString>{};
    gamesModel_.setCustomSettingsAppIds(customIds);
    launchersModel_.setCustomSettingsAppIds(customIds);
    gamesModel_.setApps(pcId, merged);
    launchersModel_.setApps(pcId, merged);
}

bool AppLibraryViewModel::isAppLibraryScanning(const QString& pcId) const {
    if (library_ == nullptr || pcId.isEmpty()) { return false; }
    if (isMoonlight(pcId)) {
        return ports_.moonlightAppsInFlight && ports_.moonlightAppsInFlight(pcId);
    }
    return library_->isFetchInFlight(pcId) || library_->satelliteLibrary(pcId).scanning;
}

QVariantMap AppLibraryViewModel::appLibraryView(const QString& pcId, const QString& searchQuery,
                                                const QString& filterChip,
                                                const QString& sortMode) const {
    QVariantMap out;
    out[QStringLiteral("scanning")] = isAppLibraryScanning(pcId);
    out[QStringLiteral("totalCount")] = 0;
    out[QStringLiteral("availableSources")] = QStringList{};
    out[QStringLiteral("pinnedTop")] = QVariantList{};
    out[QStringLiteral("posters")] = QVariantList{};
    if (library_ == nullptr || pcId.isEmpty()) { return out; }

    const QSet<QString> customIds =
        ports_.customizedAppIdsForPc ? ports_.customizedAppIdsForPc(pcId) : QSet<QString>{};
    std::vector<dish::library::LibraryAppEntry> rawEntries;

    if (isMoonlight(pcId)) {
        QList<net::MoonlightApp> apps = library_->moonlightApps(pcId);
        if (apps.isEmpty() && ports_.cachedMoonlightApps) {
            apps = ports_.cachedMoonlightApps(pcId);
        }
        const QString runningName =
            ports_.moonlightRunningAppName ? ports_.moonlightRunningAppName(pcId) : QString();
        const bool isLive =
            ports_.isMoonlightPlayActiveFor && ports_.isMoonlightPlayActiveFor(pcId);
        const QString activeAppId =
            ports_.moonlightPlayAppId ? ports_.moonlightPlayAppId() : QString();
        rawEntries.reserve(static_cast<std::size_t>(apps.size()));
        for (const auto& app : apps) {
            dish::library::LibraryAppEntry e;
            e.id = app.id.toStdString();
            e.name = app.title.isEmpty() ? app.id.toStdString() : app.title.toStdString();
            const QString lowerTitle = app.title.toLower();
            const bool isDesk = (lowerTitle == QLatin1String("desktop") ||
                                 lowerTitle == QLatin1String("virtual display"));
            const bool isLauncher = lowerTitle.contains(QLatin1String("big picture")) ||
                                    lowerTitle.contains(QLatin1String("playnite"));
            e.kind = isDesk ? "desktop" : (isLauncher ? "steamBigPicture" : "game");
            e.category = isDesk ? "desktop" : (isLauncher ? "launcher" : "game");
            e.source = "moonlight";
            e.running = isLive && (activeAppId == app.id ||
                                   (!runningName.isEmpty() && runningName == app.title));
            e.closable = !isDesk;
            e.installed = true;
            e.hdrSupported = app.hdrSupported;
            e.hasCustomSettings = customIds.contains(app.id);
            e.hasCoverArt = true;
            rawEntries.push_back(std::move(e));
        }
    } else if (ports_.satelliteScreenSnapshot) {
        const auto snap = ports_.satelliteScreenSnapshot(pcId);
        QHash<QString, models::ScreenAppDto> mergedById;
        QStringList order;
        if (library_->hasSatelliteLibrary(pcId)) {
            for (const auto& app : library_->satelliteLibrary(pcId).apps) {
                if (app.id.isEmpty()) { continue; }
                if (!mergedById.contains(app.id)) { order.append(app.id); }
                mergedById.insert(app.id, app);
            }
        }
        const QList<models::ScreenAppDto>& screenApps =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        for (const auto& liveApp : screenApps) {
            if (liveApp.id.isEmpty()) { continue; }
            if (mergedById.contains(liveApp.id)) {
                auto& dst = mergedById[liveApp.id];
                dst.running = liveApp.running;
                dst.closing = liveApp.closing;
                dst.stillRunning = liveApp.stillRunning;
                if (!liveApp.closeState.isEmpty()) { dst.closeState = liveApp.closeState; }
            } else {
                order.append(liveApp.id);
                mergedById.insert(liveApp.id, liveApp);
            }
        }

        const QString closingAppId = snap.closingApp ? snap.closingAppId : QString();
        const QString stillRunningAppId = snap.appStillRunning ? snap.stillRunningAppId : QString();
        rawEntries.reserve(static_cast<std::size_t>(order.size()));
        for (const QString& appId : order) {
            const models::ScreenAppDto& app = mergedById[appId];
            dish::library::LibraryAppEntry e;
            e.id = app.id.toStdString();
            e.name = app.name.isEmpty() ? app.id.toStdString() : app.name.toStdString();
            e.sortTitle = app.sortTitle.toStdString();
            e.kind = app.kind.toStdString();
            e.source = app.source.toStdString();
            e.category = app.category.toStdString();
            e.running = app.running;
            e.stillRunning = app.stillRunning || app.closeState == QLatin1String("stillRunning") ||
                             (!stillRunningAppId.isEmpty() && app.id == stillRunningAppId);
            e.closing = !e.stillRunning &&
                        (app.closing || (!closingAppId.isEmpty() && app.id == closingAppId));
            e.closable = app.closable;
            e.installed = app.installed;
            e.favorite = app.favorite;
            e.hidden = app.hidden;
            e.hdrSupported = app.hdrSupported;
            e.hasCustomSettings = customIds.contains(app.id);
            e.lastPlayedEpochSec = app.lastPlayedEpochSec;
            e.playtimeMinutes = static_cast<std::uint32_t>(std::max(0, app.playtimeMinutes));
            e.sizeOnDiskBytes =
                static_cast<std::uint64_t>(std::max<qint64>(0, app.sizeOnDiskBytes));
            e.releaseYear = app.releaseYear;
            for (const auto& g : app.genres) { e.genres.push_back(g.toStdString()); }
            e.hasCoverArt = app.art.cover.available || app.hasArt;
            e.coverEtag =
                (!app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag).toStdString();
            e.hasHeroArt = app.art.hero.available;
            e.heroEtag = app.art.hero.etag.toStdString();
            e.hasLogoArt = app.art.logo.available;
            e.logoEtag = app.art.logo.etag.toStdString();
            e.hasIconArt = app.art.icon.available;
            e.iconEtag = app.art.icon.etag.toStdString();
            e.sessionModeHint = app.sessionModeHint.toStdString();
            rawEntries.push_back(std::move(e));
        }
    }

    const auto sources = dish::library::collectAvailableSourceChips(rawEntries);
    QStringList sourceList;
    sourceList.reserve(static_cast<qsizetype>(sources.size()));
    for (const auto& s : sources) { sourceList.append(QString::fromStdString(s)); }

    const auto filtered = dish::library::filterAndSortLibrary(
        rawEntries, searchQuery.trimmed().toStdString(), filterChip.toStdString(),
        dish::library::parseLibrarySortMode(sortMode.toStdString()));

    QVariantList pinnedRows;
    pinnedRows.reserve(static_cast<qsizetype>(filtered.pinnedTop.size()));
    for (const auto& e : filtered.pinnedTop) {
        pinnedRows.append(libraryEntryToVariantMap(pcId, e));
    }
    QVariantList posterRows;
    posterRows.reserve(static_cast<qsizetype>(filtered.posters.size()));
    for (const auto& e : filtered.posters) { posterRows.append(libraryEntryToVariantMap(pcId, e)); }

    out[QStringLiteral("totalCount")] = static_cast<int>(rawEntries.size());
    out[QStringLiteral("availableSources")] = sourceList;
    out[QStringLiteral("pinnedTop")] = pinnedRows;
    out[QStringLiteral("posters")] = posterRows;
    return out;
}

QVariantList AppLibraryViewModel::allAppsForPc(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    const QVariantMap lib =
        appLibraryView(pcId, QString(), QStringLiteral("all"), QStringLiteral("default"));
    QVariantList out = lib.value(QStringLiteral("pinnedTop")).toList();
    out.append(lib.value(QStringLiteral("posters")).toList());
    return out;
}

void AppLibraryViewModel::toggleAppFavorite(const QString& pcId, const QString& appId) {
    if (library_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    static_cast<void>(library_->toggleFavorite(pcId, appId));
    emit appLibraryChanged(pcId);
}

QVariantList AppLibraryViewModel::libraryAppContextMenuItems(bool running, bool closable,
                                                             bool stillRunning,
                                                             bool isDesktop) const {
    reducer::LibraryAppMenuState st;
    st.running = running;
    st.closable = closable;
    st.stillRunning = stillRunning;
    st.isDesktop = isDesktop;
    const auto items = reducer::deriveLibraryAppContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = libraryAppActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList AppLibraryViewModel::moonlightAppsFor(const QString& pcId) const {
    if (library_ == nullptr || pcId.isEmpty()) { return {}; }
    QList<net::MoonlightApp> apps = library_->moonlightApps(pcId);
    if (apps.isEmpty() && ports_.cachedMoonlightApps) { apps = ports_.cachedMoonlightApps(pcId); }
    QVariantList out;
    out.reserve(apps.size());
    for (const auto& app : apps) {
        out.append(QVariantMap{{QStringLiteral("id"), app.id},
                               {QStringLiteral("title"), app.title},
                               {QStringLiteral("hdrSupported"), app.hdrSupported}});
    }
    return out;
}

} // namespace dish::qml
