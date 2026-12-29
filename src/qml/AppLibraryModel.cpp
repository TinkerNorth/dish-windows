// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppLibraryModel.h"

#include "core/library/FallbackArt.h"

#include <QUrl>

#include <algorithm>
#include <utility>

namespace dish::qml {

namespace {

bool isLauncherEntry(const models::ScreenAppDto& dto) {
    return dto.category == QLatin1String("launcher") || dto.category == QLatin1String("desktop") ||
           dto.kind == QLatin1String("desktop") || dto.kind == QLatin1String("launcher") ||
           dto.id == QLatin1String("desktop");
}

QString effectiveSortKey(const models::ScreenAppDto& dto) {
    return dto.sortTitle.isEmpty() ? dto.name : dto.sortTitle;
}

} // namespace

AppLibraryModel::AppLibraryModel(QObject* parent) : QAbstractListModel(parent) {
    artCoalesceTimer_.setSingleShot(true);
    artCoalesceTimer_.setInterval(32);
    QObject::connect(&artCoalesceTimer_, &QTimer::timeout, this, &AppLibraryModel::flushPendingArt);
}

int AppLibraryModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) { return 0; }
    return static_cast<int>(visibleIndices_.size());
}

QHash<int, QByteArray> AppLibraryModel::roleNames() const {
    return {
        {AppIdRole, QByteArrayLiteral("appId")},
        {NameRole, QByteArrayLiteral("name")},
        {KindRole, QByteArrayLiteral("kind")},
        {SourceRole, QByteArrayLiteral("source")},
        {CategoryRole, QByteArrayLiteral("category")},
        {RunningRole, QByteArrayLiteral("running")},
        {ClosingRole, QByteArrayLiteral("closing")},
        {CloseStateRole, QByteArrayLiteral("closeState")},
        {ClosableRole, QByteArrayLiteral("closable")},
        {FavoriteRole, QByteArrayLiteral("favorite")},
        {InstalledRole, QByteArrayLiteral("installed")},
        {HasArtRole, QByteArrayLiteral("hasArt")},
        {ArtUrlRole, QByteArrayLiteral("artUrl")},
        {HeroUrlRole, QByteArrayLiteral("heroUrl")},
        {LogoUrlRole, QByteArrayLiteral("logoUrl")},
        {ArtAspectRole, QByteArrayLiteral("artAspect")},
        {ArtRevisionRole, QByteArrayLiteral("artRevision")},
        {FallbackIndexRole, QByteArrayLiteral("fallbackIndex")},
        {MonogramRole, QByteArrayLiteral("monogram")},
        {PlaytimeMinutesRole, QByteArrayLiteral("playtimeMinutes")},
        {LastPlayedEpochSecRole, QByteArrayLiteral("lastPlayedEpochSec")},
        {SizeOnDiskBytesRole, QByteArrayLiteral("sizeOnDiskBytes")},
        {ReleaseYearRole, QByteArrayLiteral("releaseYear")},
        {HdrSupportedRole, QByteArrayLiteral("hdrSupported")},
        {PcIdRole, QByteArrayLiteral("pcId")},
        {HasCustomSettingsRole, QByteArrayLiteral("hasCustomSettings")},
    };
}

QVariant AppLibraryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= visibleIndices_.size()) {
        return {};
    }
    const Entry& e = allApps_[visibleIndices_[static_cast<std::size_t>(index.row())]];
    switch (role) {
    case AppIdRole:
        return e.dto.id;
    case NameRole:
        return e.dto.name;
    case KindRole:
        return e.dto.kind;
    case SourceRole:
        return e.dto.source;
    case CategoryRole:
        return e.dto.category;
    case RunningRole:
        return e.dto.running;
    case ClosingRole:
        return e.dto.closing;
    case CloseStateRole:
        return e.dto.closeState;
    case ClosableRole:
        return e.dto.closable;
    case FavoriteRole:
        return e.dto.favorite;
    case InstalledRole:
        return e.dto.installed;
    case HasArtRole:
        return e.dto.hasArt || e.dto.art.hasAny();
    case ArtUrlRole:
        return e.artUrl;
    case HeroUrlRole:
        return e.heroUrl;
    case LogoUrlRole:
        return e.logoUrl;
    case ArtAspectRole:
        return e.artAspect;
    case ArtRevisionRole:
        return e.artRevision;
    case FallbackIndexRole:
        return e.fallbackIndex;
    case MonogramRole:
        return e.monogram;
    case PlaytimeMinutesRole:
        return e.dto.playtimeMinutes;
    case LastPlayedEpochSecRole:
        return e.dto.lastPlayedEpochSec;
    case SizeOnDiskBytesRole:
        return e.dto.sizeOnDiskBytes;
    case ReleaseYearRole:
        return e.dto.releaseYear;
    case HdrSupportedRole:
        return e.dto.hdrSupported;
    case PcIdRole:
        return pcId_;
    case HasCustomSettingsRole:
        return customSettingsAppIds_.contains(e.dto.id);
    default:
        return {};
    }
}

QVariantMap AppLibraryModel::get(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= visibleIndices_.size()) { return {}; }
    const Entry& e = allApps_[visibleIndices_[static_cast<std::size_t>(row)]];
    return {
        {QStringLiteral("id"), e.dto.id},
        {QStringLiteral("appId"), e.dto.id},
        {QStringLiteral("name"), e.dto.name},
        {QStringLiteral("kind"), e.dto.kind},
        {QStringLiteral("source"), e.dto.source},
        {QStringLiteral("category"), e.dto.category},
        {QStringLiteral("running"), e.dto.running},
        {QStringLiteral("closing"), e.dto.closing},
        {QStringLiteral("closeState"), e.dto.closeState},
        {QStringLiteral("closable"), e.dto.closable},
        {QStringLiteral("favorite"), e.dto.favorite},
        {QStringLiteral("installed"), e.dto.installed},
        {QStringLiteral("hasArt"), e.dto.hasArt || e.dto.art.hasAny()},
        {QStringLiteral("artUrl"), e.artUrl},
        {QStringLiteral("heroUrl"), e.heroUrl},
        {QStringLiteral("logoUrl"), e.logoUrl},
        {QStringLiteral("artAspect"), e.artAspect},
        {QStringLiteral("artRevision"), e.artRevision},
        {QStringLiteral("fallbackIndex"), e.fallbackIndex},
        {QStringLiteral("monogram"), e.monogram},
        {QStringLiteral("playtimeMinutes"), e.dto.playtimeMinutes},
        {QStringLiteral("lastPlayedEpochSec"), e.dto.lastPlayedEpochSec},
        {QStringLiteral("sizeOnDiskBytes"), e.dto.sizeOnDiskBytes},
        {QStringLiteral("releaseYear"), e.dto.releaseYear},
        {QStringLiteral("hdrSupported"), e.dto.hdrSupported},
        {QStringLiteral("pcId"), pcId_},
        {QStringLiteral("hasCustomSettings"), customSettingsAppIds_.contains(e.dto.id)},
    };
}

QString AppLibraryModel::buildArtUrl(const QString& pcId, const QString& appId,
                                     const QString& variant, const QString& etag, int rev) {
    if (pcId.isEmpty() || appId.isEmpty()) { return {}; }
    QString url = QStringLiteral("image://app-art/%1/%2/%3")
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(pcId)),
                           QString::fromUtf8(QUrl::toPercentEncoding(variant)),
                           QString::fromUtf8(QUrl::toPercentEncoding(appId)));
    QStringList params;
    if (!etag.isEmpty()) {
        params.append(QStringLiteral("etag=") + QString::fromUtf8(QUrl::toPercentEncoding(etag)));
    }
    if (rev > 0) { params.append(QStringLiteral("rev=%1").arg(rev)); }
    if (!params.isEmpty()) { url += QLatin1Char('?') + params.join(QLatin1Char('&')); }
    return url;
}

AppLibraryModel::Entry
AppLibraryModel::makeEntry(const QString& pcId, const models::ScreenAppDto& dto, int artRevision) {
    Entry e;
    e.dto = dto;
    e.artRevision = artRevision;
    e.fallbackIndex =
        static_cast<int>(dish::library::fallbackPaletteIndex(dto.id.toUtf8().toStdString()));
    e.monogram =
        QString::fromStdString(dish::library::fallbackMonogram(dto.name.toUtf8().toStdString()));

    const bool hasCover = dto.art.cover.available || dto.hasArt;
    const QString coverEtag = !dto.art.cover.etag.isEmpty() ? dto.art.cover.etag : dto.artEtag;
    if (hasCover) {
        e.artUrl = buildArtUrl(pcId, dto.id, QStringLiteral("cover"), coverEtag, artRevision);
        e.artAspect = dto.art.cover.aspect.isEmpty() ? QStringLiteral("2:3") : dto.art.cover.aspect;
    } else if (dto.art.hero.available) {
        e.artUrl =
            buildArtUrl(pcId, dto.id, QStringLiteral("hero"), dto.art.hero.etag, artRevision);
        e.artAspect = dto.art.hero.aspect.isEmpty() ? QStringLiteral("16:9") : dto.art.hero.aspect;
    } else if (dto.art.icon.available) {
        e.artUrl =
            buildArtUrl(pcId, dto.id, QStringLiteral("icon"), dto.art.icon.etag, artRevision);
        e.artAspect = dto.art.icon.aspect.isEmpty() ? QStringLiteral("1:1") : dto.art.icon.aspect;
    }

    if (dto.art.hero.available) {
        e.heroUrl =
            buildArtUrl(pcId, dto.id, QStringLiteral("hero"), dto.art.hero.etag, artRevision);
    }
    if (dto.art.logo.available) {
        e.logoUrl =
            buildArtUrl(pcId, dto.id, QStringLiteral("logo"), dto.art.logo.etag, artRevision);
    }
    return e;
}

void AppLibraryModel::setPcId(const QString& pcId) {
    if (pcId_ == pcId) { return; }
    pcId_ = pcId;
    artRevisions_.clear();
    pendingArtAppIds_.clear();
    rebuildVisible();
}

void AppLibraryModel::setSearchQuery(const QString& query) {
    if (searchQuery_ == query) { return; }
    searchQuery_ = query;
    rebuildVisible();
    emit filterChanged();
}

void AppLibraryModel::setSourceFilter(const QString& source) {
    const QString normalized = source.trimmed().toLower();
    const QString next = normalized.isEmpty() ? QStringLiteral("all") : normalized;
    if (sourceFilter_ == next) { return; }
    sourceFilter_ = next;
    rebuildVisible();
    emit filterChanged();
}

void AppLibraryModel::setSortBy(const QString& sort) {
    const QString normalized = sort.trimmed().toLower();
    const QString next = normalized.isEmpty() ? QStringLiteral("recent") : normalized;
    if (sortBy_ == next) { return; }
    sortBy_ = next;
    rebuildVisible();
    emit filterChanged();
}

void AppLibraryModel::setFavoritesOnly(bool enabled) {
    if (favoritesOnly_ == enabled) { return; }
    favoritesOnly_ = enabled;
    rebuildVisible();
    emit filterChanged();
}

void AppLibraryModel::setLaunchersOnly(bool enabled) {
    if (launchersOnly_ == enabled) { return; }
    launchersOnly_ = enabled;
    if (enabled) { gamesOnly_ = false; }
    rebuildVisible();
    emit filterChanged();
}

void AppLibraryModel::setGamesOnly(bool enabled) {
    if (gamesOnly_ == enabled) { return; }
    gamesOnly_ = enabled;
    if (enabled) { launchersOnly_ = false; }
    rebuildVisible();
    emit filterChanged();
}

void AppLibraryModel::setApps(const QString& pcId, const QList<models::ScreenAppDto>& apps) {
    const bool pcChanged = (pcId_ != pcId);
    if (pcChanged) {
        pcId_ = pcId;
        artRevisions_.clear();
        pendingArtAppIds_.clear();
    }

    // Fast path: if the app list and order are identical, avoid model reset and
    // emit surgical dataChanged only for entries whose fields actually changed.
    if (!pcChanged && apps.size() == static_cast<qsizetype>(allApps_.size())) {
        bool sameIds = true;
        for (std::size_t i = 0U; i < allApps_.size(); ++i) {
            if (allApps_[i].dto.id != apps[static_cast<qsizetype>(i)].id) {
                sameIds = false;
                break;
            }
        }
        if (sameIds) {
            bool anyFilterAffected = false;
            std::vector<std::size_t> changedMaster;
            for (std::size_t i = 0U; i < allApps_.size(); ++i) {
                const auto& nextDto = apps[static_cast<qsizetype>(i)];
                if (allApps_[i].dto == nextDto) { continue; }
                const bool wasVisible = passesFilter(allApps_[i]);
                allApps_[i] = makeEntry(pcId_, nextDto, artRevisions_.value(nextDto.id, 0));
                const bool nowVisible = passesFilter(allApps_[i]);
                if (wasVisible != nowVisible) { anyFilterAffected = true; }
                changedMaster.push_back(i);
            }
            if (changedMaster.empty()) { return; }
            if (anyFilterAffected) {
                rebuildVisible();
                emit countsChanged();
                return;
            }
            for (int row = 0; row < static_cast<int>(visibleIndices_.size()); ++row) {
                const std::size_t masterIdx = visibleIndices_[static_cast<std::size_t>(row)];
                if (std::find(changedMaster.begin(), changedMaster.end(), masterIdx) !=
                    changedMaster.end()) {
                    const QModelIndex idx = index(row, 0);
                    emit dataChanged(idx, idx);
                }
            }
            return;
        }
    }

    allApps_.clear();
    allApps_.reserve(static_cast<std::size_t>(apps.size()));
    for (const auto& dto : apps) {
        if (dto.hidden) { continue; }
        allApps_.push_back(makeEntry(pcId_, dto, artRevisions_.value(dto.id, 0)));
    }
    rebuildVisible();
    emit countsChanged();
}

void AppLibraryModel::updateLiveStates(const QString& activeAppId, bool /*activeStarting*/,
                                       const QString& closingId, const QString& stillRunningId) {
    for (int row = 0; row < static_cast<int>(visibleIndices_.size()); ++row) {
        Entry& e = allApps_[visibleIndices_[static_cast<std::size_t>(row)]];
        const bool nextRunning = (!activeAppId.isEmpty() && e.dto.id == activeAppId);
        const bool nextClosing = (!closingId.isEmpty() && e.dto.id == closingId);
        const QString nextCloseState = (!stillRunningId.isEmpty() && e.dto.id == stillRunningId)
                                           ? QStringLiteral("stillRunning")
                                           : (nextClosing ? QStringLiteral("closing") : QString());
        if (e.dto.running == nextRunning && e.dto.closing == nextClosing &&
            e.dto.closeState == nextCloseState) {
            continue;
        }
        e.dto.running = nextRunning;
        e.dto.closing = nextClosing;
        e.dto.closeState = nextCloseState;
        const QModelIndex idx = index(row, 0);
        emit dataChanged(idx, idx, {RunningRole, ClosingRole, CloseStateRole});
    }
}

void AppLibraryModel::notifyArtReady(const QString& appId) {
    if (appId.isEmpty()) { return; }
    pendingArtAppIds_.insert(appId);
    if (!artCoalesceTimer_.isActive()) { artCoalesceTimer_.start(); }
}

void AppLibraryModel::flushPendingArt() {
    if (pendingArtAppIds_.isEmpty()) { return; }
    const QSet<QString> batch = std::exchange(pendingArtAppIds_, {});
    for (const QString& appId : batch) {
        const int nextRev = artRevisions_.value(appId, 0) + 1;
        artRevisions_.insert(appId, nextRev);
        for (Entry& e : allApps_) {
            if (e.dto.id == appId) {
                e.artRevision = nextRev;
                e.dto.hasArt = true;
                e = makeEntry(pcId_, e.dto, nextRev);
                break;
            }
        }
    }
    for (int row = 0; row < static_cast<int>(visibleIndices_.size()); ++row) {
        const Entry& e = allApps_[visibleIndices_[static_cast<std::size_t>(row)]];
        if (batch.contains(e.dto.id)) {
            const QModelIndex idx = index(row, 0);
            emit dataChanged(
                idx, idx,
                {HasArtRole, ArtUrlRole, HeroUrlRole, LogoUrlRole, ArtAspectRole, ArtRevisionRole});
        }
    }
}

void AppLibraryModel::setFavorite(const QString& appId, bool favorite) {
    bool found = false;
    for (Entry& e : allApps_) {
        if (e.dto.id == appId) {
            if (e.dto.favorite == favorite) { return; }
            e.dto.favorite = favorite;
            found = true;
            break;
        }
    }
    if (!found) { return; }
    if (favoritesOnly_) {
        rebuildVisible();
        emit countsChanged();
        return;
    }
    for (int row = 0; row < static_cast<int>(visibleIndices_.size()); ++row) {
        const Entry& e = allApps_[visibleIndices_[static_cast<std::size_t>(row)]];
        if (e.dto.id == appId) {
            const QModelIndex idx = index(row, 0);
            emit dataChanged(idx, idx, {FavoriteRole});
            return;
        }
    }
}

void AppLibraryModel::setCustomSettingsAppIds(const QSet<QString>& appIds) {
    if (customSettingsAppIds_ == appIds) { return; }
    customSettingsAppIds_ = appIds;
    if (sourceFilter_ == QLatin1String("custom_settings")) {
        rebuildVisible();
        return;
    }
    if (!visibleIndices_.empty()) {
        emit dataChanged(index(0, 0), index(static_cast<int>(visibleIndices_.size()) - 1, 0),
                         {HasCustomSettingsRole});
    }
}

bool AppLibraryModel::passesFilter(const Entry& entry) const {
    const bool launcher = isLauncherEntry(entry.dto);
    if (launchersOnly_ && !launcher) { return false; }
    if (gamesOnly_ && launcher) { return false; }
    if (favoritesOnly_ && !entry.dto.favorite) { return false; }
    if (sourceFilter_ == QLatin1String("favorites")) {
        if (!entry.dto.favorite) { return false; }
    } else if (sourceFilter_ == QLatin1String("installed")) {
        if (!entry.dto.installed) { return false; }
    } else if (sourceFilter_ == QLatin1String("running")) {
        if (!entry.dto.running) { return false; }
    } else if (sourceFilter_ == QLatin1String("custom_settings")) {
        if (!customSettingsAppIds_.contains(entry.dto.id)) { return false; }
    } else if (sourceFilter_ != QLatin1String("all") && !sourceFilter_.isEmpty()) {
        if (entry.dto.source.compare(sourceFilter_, Qt::CaseInsensitive) != 0) { return false; }
    }
    if (!searchQuery_.trimmed().isEmpty()) {
        const QString needle = searchQuery_.trimmed();
        if (!entry.dto.name.contains(needle, Qt::CaseInsensitive) &&
            !entry.dto.source.contains(needle, Qt::CaseInsensitive)) {
            return false;
        }
    }
    return true;
}

void AppLibraryModel::rebuildVisible() {
    beginResetModel();
    visibleIndices_.clear();
    visibleIndices_.reserve(allApps_.size());
    for (std::size_t i = 0U; i < allApps_.size(); ++i) {
        if (passesFilter(allApps_[i])) { visibleIndices_.push_back(i); }
    }

    std::stable_sort(
        visibleIndices_.begin(), visibleIndices_.end(), [this](std::size_t aIdx, std::size_t bIdx) {
            const auto& a = allApps_[aIdx].dto;
            const auto& b = allApps_[bIdx].dto;
            if (sortBy_ == QLatin1String("alpha") || sortBy_ == QLatin1String("az") ||
                sortBy_ == QLatin1String("name")) {
                return QString::compare(effectiveSortKey(a), effectiveSortKey(b),
                                        Qt::CaseInsensitive) < 0;
            }
            if (sortBy_ == QLatin1String("playtime") || sortBy_ == QLatin1String("most_played")) {
                if (a.playtimeMinutes != b.playtimeMinutes) {
                    return a.playtimeMinutes > b.playtimeMinutes;
                }
                return QString::compare(effectiveSortKey(a), effectiveSortKey(b),
                                        Qt::CaseInsensitive) < 0;
            }
            // Default / "recent" / "recently_played": running first, then favorites,
            // then lastPlayed desc, then playtime desc, then A-Z.
            if (a.running != b.running) { return a.running; }
            if (a.favorite != b.favorite) { return a.favorite; }
            if (a.lastPlayedEpochSec != b.lastPlayedEpochSec) {
                return a.lastPlayedEpochSec > b.lastPlayedEpochSec;
            }
            if (a.playtimeMinutes != b.playtimeMinutes) {
                return a.playtimeMinutes > b.playtimeMinutes;
            }
            return QString::compare(effectiveSortKey(a), effectiveSortKey(b), Qt::CaseInsensitive) <
                   0;
        });
    endResetModel();
    emit countsChanged();
}

} // namespace dish::qml
