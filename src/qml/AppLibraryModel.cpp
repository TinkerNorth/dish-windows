// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppLibraryModel.h"

#include "Util/FallbackMonogram.h"
#include "core/library/FallbackArt.h"
#include "qml/ModelListDiff.h"

#include <QAbstractListModel>
#include <QHash>
#include <QSignalBlocker>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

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

QString buildArtUrl(const QString& pcId, const QString& appId, const QString& variant,
                    const QString& etag, int rev) {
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

} // namespace

class AppLibrarySourceModel final : public QAbstractListModel {
  public:
    struct Entry {
        models::ScreenAppDto dto;
        int fallbackIndex = 0;
        QString monogram;
        QString artUrl;
        QString heroUrl;
        QString logoUrl;
        QString artAspect;
        int artRevision = 0;
    };

    using ArtNotifyFn = std::function<void(const QList<int>&, const QList<int>&)>;

    explicit AppLibrarySourceModel(ArtNotifyFn onArtRows, QObject* parent = nullptr)
        : QAbstractListModel(parent), onArtRows_(std::move(onArtRows)) {
        artCoalesceTimer_.setSingleShot(true);
        artCoalesceTimer_.setInterval(32);
        QObject::connect(&artCoalesceTimer_, &QTimer::timeout, this,
                         &AppLibrarySourceModel::flushPendingArt);
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override {
        if (parent.isValid()) { return 0; }
        return static_cast<int>(entries_.size());
    }

    int totalCount() const noexcept { return static_cast<int>(entries_.size()); }

    const Entry& entryAt(int row) const { return entries_[static_cast<std::size_t>(row)]; }

    bool hasCustomSettings(const QString& appId) const {
        return customSettingsAppIds_.contains(appId);
    }

    QString pcId() const { return pcId_; }

    QHash<int, QByteArray> roleNames() const override {
        using R = AppLibraryModel::Roles;
        return {
            {R::AppIdRole, QByteArrayLiteral("appId")},
            {R::NameRole, QByteArrayLiteral("name")},
            {R::KindRole, QByteArrayLiteral("kind")},
            {R::SourceRole, QByteArrayLiteral("source")},
            {R::CategoryRole, QByteArrayLiteral("category")},
            {R::RunningRole, QByteArrayLiteral("running")},
            {R::ClosingRole, QByteArrayLiteral("closing")},
            {R::CloseStateRole, QByteArrayLiteral("closeState")},
            {R::ClosableRole, QByteArrayLiteral("closable")},
            {R::FavoriteRole, QByteArrayLiteral("favorite")},
            {R::InstalledRole, QByteArrayLiteral("installed")},
            {R::HasArtRole, QByteArrayLiteral("hasArt")},
            {R::ArtUrlRole, QByteArrayLiteral("artUrl")},
            {R::HeroUrlRole, QByteArrayLiteral("heroUrl")},
            {R::LogoUrlRole, QByteArrayLiteral("logoUrl")},
            {R::ArtAspectRole, QByteArrayLiteral("artAspect")},
            {R::ArtRevisionRole, QByteArrayLiteral("artRevision")},
            {R::FallbackIndexRole, QByteArrayLiteral("fallbackIndex")},
            {R::MonogramRole, QByteArrayLiteral("monogram")},
            {R::PlaytimeMinutesRole, QByteArrayLiteral("playtimeMinutes")},
            {R::LastPlayedEpochSecRole, QByteArrayLiteral("lastPlayedEpochSec")},
            {R::SizeOnDiskBytesRole, QByteArrayLiteral("sizeOnDiskBytes")},
            {R::ReleaseYearRole, QByteArrayLiteral("releaseYear")},
            {R::HdrSupportedRole, QByteArrayLiteral("hdrSupported")},
            {R::PcIdRole, QByteArrayLiteral("pcId")},
            {R::HasCustomSettingsRole, QByteArrayLiteral("hasCustomSettings")},
        };
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
        if (!index.isValid() || index.row() < 0 ||
            static_cast<std::size_t>(index.row()) >= entries_.size()) {
            return {};
        }
        const Entry& e = entries_[static_cast<std::size_t>(index.row())];
        using R = AppLibraryModel::Roles;
        switch (role) {
        case R::AppIdRole:
            return e.dto.id;
        case R::NameRole:
            return e.dto.name;
        case R::KindRole:
            return e.dto.kind;
        case R::SourceRole:
            return e.dto.source;
        case R::CategoryRole:
            return e.dto.category;
        case R::RunningRole:
            return e.dto.running;
        case R::ClosingRole:
            return e.dto.closing;
        case R::CloseStateRole:
            return e.dto.closeState;
        case R::ClosableRole:
            return e.dto.closable;
        case R::FavoriteRole:
            return e.dto.favorite;
        case R::InstalledRole:
            return e.dto.installed;
        case R::HasArtRole:
            return e.dto.hasArt || e.dto.art.hasAny();
        case R::ArtUrlRole:
            return e.artUrl;
        case R::HeroUrlRole:
            return e.heroUrl;
        case R::LogoUrlRole:
            return e.logoUrl;
        case R::ArtAspectRole:
            return e.artAspect;
        case R::ArtRevisionRole:
            return e.artRevision;
        case R::FallbackIndexRole:
            return e.fallbackIndex;
        case R::MonogramRole:
            return e.monogram;
        case R::PlaytimeMinutesRole:
            return e.dto.playtimeMinutes;
        case R::LastPlayedEpochSecRole:
            return e.dto.lastPlayedEpochSec;
        case R::SizeOnDiskBytesRole:
            return e.dto.sizeOnDiskBytes;
        case R::ReleaseYearRole:
            return e.dto.releaseYear;
        case R::HdrSupportedRole:
            return e.dto.hdrSupported;
        case R::PcIdRole:
            return pcId_;
        case R::HasCustomSettingsRole:
            return customSettingsAppIds_.contains(e.dto.id);
        default:
            return {};
        }
    }

    QVariantMap mapAt(int row) const {
        const QModelIndex idx = index(row, 0);
        if (!idx.isValid()) { return {}; }
        QVariantMap out;
        const auto roles = roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            out.insert(QString::fromLatin1(it.value()), data(idx, it.key()));
        }
        out.insert(QStringLiteral("id"), out.value(QStringLiteral("appId")));
        return out;
    }

    void setPcId(const QString& pcId) {
        if (pcId_ == pcId) { return; }
        pcId_ = pcId;
        artRevisions_.clear();
        pendingArtAppIds_.clear();
        if (entries_.empty()) { return; }
        QList<int> rows;
        rows.reserve(static_cast<qsizetype>(entries_.size()));
        for (int row = 0; row < static_cast<int>(entries_.size()); ++row) {
            Entry& e = entries_[static_cast<std::size_t>(row)];
            e = makeEntry(pcId_, e.dto, 0);
            rows.push_back(row);
        }
        using R = AppLibraryModel::Roles;
        if (onArtRows_) {
            onArtRows_(rows, {R::PcIdRole, R::HasArtRole, R::ArtUrlRole, R::HeroUrlRole,
                              R::LogoUrlRole, R::ArtAspectRole, R::ArtRevisionRole});
        }
    }

    void setApps(const QString& pcId, const QList<models::ScreenAppDto>& apps) {
        const bool pcChanged = (pcId_ != pcId);
        if (pcChanged) {
            pcId_ = pcId;
            artRevisions_.clear();
            pendingArtAppIds_.clear();
        }
        std::vector<Entry> next;
        next.reserve(static_cast<std::size_t>(apps.size()));
        for (const auto& dto : apps) {
            if (dto.hidden) { continue; }
            next.push_back(makeEntry(pcId_, dto, artRevisions_.value(dto.id, 0)));
        }

        detail::syncListById(
            entries_, next, [](const Entry& e) { return e.dto.id; },
            [pcChanged](const Entry& cur, const Entry& nxt) -> std::optional<QList<int>> {
                if (!pcChanged && cur.dto == nxt.dto && cur.artUrl == nxt.artUrl &&
                    cur.heroUrl == nxt.heroUrl && cur.logoUrl == nxt.logoUrl &&
                    cur.artAspect == nxt.artAspect && cur.artRevision == nxt.artRevision) {
                    return std::nullopt;
                }
                return QList<int>{};
            },
            [this](int first, int last) {
                beginRemoveRows(QModelIndex{}, first, last);
                entries_.erase(entries_.begin() + first, entries_.begin() + last + 1);
                endRemoveRows();
            },
            [this](int from, int to) {
                beginMoveRows(QModelIndex{}, from, from, QModelIndex{}, to < from ? to : to + 1);
                auto item = std::move(entries_[static_cast<std::size_t>(from)]);
                entries_.erase(entries_.begin() + from);
                entries_.insert(entries_.begin() + to, std::move(item));
                endMoveRows();
            },
            [this, &next](int first, int last) {
                beginInsertRows(QModelIndex{}, first, last);
                entries_.insert(entries_.begin() + first, next.begin() + first,
                                next.begin() + last + 1);
                endInsertRows();
            },
            [this](int first, int last, const QList<int>& roles) {
                emit dataChanged(index(first, 0), index(last, 0), roles);
            });
    }

    void updateLiveStates(const QString& activeAppId, const QString& closingId,
                          const QString& stillRunningId) {
        using R = AppLibraryModel::Roles;
        for (int row = 0; row < static_cast<int>(entries_.size()); ++row) {
            Entry& e = entries_[static_cast<std::size_t>(row)];
            const bool nextRunning = (!activeAppId.isEmpty() && e.dto.id == activeAppId);
            const bool nextClosing = (!closingId.isEmpty() && e.dto.id == closingId);
            const QString nextCloseState =
                (!stillRunningId.isEmpty() && e.dto.id == stillRunningId)
                    ? QStringLiteral("stillRunning")
                    : (nextClosing ? QStringLiteral("closing") : QString());
            const bool runningChanged = (e.dto.running != nextRunning);
            const bool closingChanged =
                (e.dto.closing != nextClosing || e.dto.closeState != nextCloseState);
            if (!runningChanged && !closingChanged) { continue; }
            e.dto.running = nextRunning;
            e.dto.closing = nextClosing;
            e.dto.closeState = nextCloseState;
            QList<int> roles;
            if (runningChanged) { roles.push_back(R::RunningRole); }
            if (closingChanged) {
                roles.push_back(R::ClosingRole);
                roles.push_back(R::CloseStateRole);
            }
            const QModelIndex idx = index(row, 0);
            emit dataChanged(idx, idx, roles);
        }
    }

    void notifyArtReady(const QString& appId) {
        if (appId.isEmpty()) { return; }
        pendingArtAppIds_.insert(appId);
        if (!artCoalesceTimer_.isActive()) { artCoalesceTimer_.start(); }
    }

    void setFavorite(const QString& appId, bool favorite) {
        for (int row = 0; row < static_cast<int>(entries_.size()); ++row) {
            Entry& e = entries_[static_cast<std::size_t>(row)];
            if (e.dto.id != appId) { continue; }
            if (e.dto.favorite == favorite) { return; }
            e.dto.favorite = favorite;
            const QModelIndex idx = index(row, 0);
            emit dataChanged(idx, idx, {AppLibraryModel::FavoriteRole});
            return;
        }
    }

    void setCustomSettingsAppIds(const QSet<QString>& appIds) {
        if (customSettingsAppIds_ == appIds) { return; }
        customSettingsAppIds_ = appIds;
        if (!entries_.empty()) {
            emit dataChanged(index(0, 0), index(static_cast<int>(entries_.size()) - 1, 0),
                             {AppLibraryModel::HasCustomSettingsRole});
        }
    }

  private:
    static Entry makeEntry(const QString& pcId, const models::ScreenAppDto& dto, int artRevision) {
        Entry e;
        e.dto = dto;
        e.artRevision = artRevision;
        e.fallbackIndex =
            static_cast<int>(dish::library::fallbackPaletteIndex(dto.id.toUtf8().toStdString()));
        e.monogram = dish::library::fallbackMonogram(dto.name);

        const bool hasCover = dto.art.cover.available || dto.hasArt;
        const QString coverEtag = !dto.art.cover.etag.isEmpty() ? dto.art.cover.etag : dto.artEtag;
        if (hasCover) {
            e.artUrl = buildArtUrl(pcId, dto.id, QStringLiteral("cover"), coverEtag, artRevision);
            e.artAspect =
                dto.art.cover.aspect.isEmpty() ? QStringLiteral("2:3") : dto.art.cover.aspect;
        } else if (dto.art.hero.available) {
            e.artUrl =
                buildArtUrl(pcId, dto.id, QStringLiteral("hero"), dto.art.hero.etag, artRevision);
            e.artAspect =
                dto.art.hero.aspect.isEmpty() ? QStringLiteral("16:9") : dto.art.hero.aspect;
        } else if (dto.art.icon.available) {
            e.artUrl =
                buildArtUrl(pcId, dto.id, QStringLiteral("icon"), dto.art.icon.etag, artRevision);
            e.artAspect =
                dto.art.icon.aspect.isEmpty() ? QStringLiteral("1:1") : dto.art.icon.aspect;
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

    void flushPendingArt() {
        if (pendingArtAppIds_.isEmpty()) { return; }
        const QSet<QString> batch = std::exchange(pendingArtAppIds_, {});
        using R = AppLibraryModel::Roles;
        const QList<int> artRoles{R::HasArtRole,  R::ArtUrlRole,    R::HeroUrlRole,
                                  R::LogoUrlRole, R::ArtAspectRole, R::ArtRevisionRole};
        for (const QString& appId : batch) {
            artRevisions_.insert(appId, artRevisions_.value(appId, 0) + 1);
        }
        QList<int> updatedRows;
        for (int row = 0; row < static_cast<int>(entries_.size()); ++row) {
            Entry& e = entries_[static_cast<std::size_t>(row)];
            if (!batch.contains(e.dto.id)) { continue; }
            e.dto.hasArt = true;
            e = makeEntry(pcId_, e.dto, artRevisions_.value(e.dto.id, 1));
            updatedRows.push_back(row);
        }
        if (!updatedRows.isEmpty() && onArtRows_) { onArtRows_(updatedRows, artRoles); }
    }

    ArtNotifyFn onArtRows_;
    QString pcId_;
    std::vector<Entry> entries_;
    QSet<QString> customSettingsAppIds_;
    QHash<QString, int> artRevisions_;
    QSet<QString> pendingArtAppIds_;
    QTimer artCoalesceTimer_;
};

AppLibraryModel::AppLibraryModel(QObject* parent)
    : QSortFilterProxyModel(parent),
      source_(std::make_unique<AppLibrarySourceModel>(
          [this](const QList<int>& rows, const QList<int>& roles) { notifyArtRows(rows, roles); },
          nullptr)) {
    setSourceModel(source_.get());
    setDynamicSortFilter(true);
    sort(0, Qt::AscendingOrder);

    QObject::connect(this, &QAbstractItemModel::rowsInserted, this,
                     &AppLibraryModel::countsChanged);
    QObject::connect(this, &QAbstractItemModel::rowsRemoved, this, &AppLibraryModel::countsChanged);
    QObject::connect(this, &QAbstractItemModel::modelReset, this, &AppLibraryModel::countsChanged);
    QObject::connect(source_.get(), &QAbstractItemModel::rowsInserted, this,
                     &AppLibraryModel::countsChanged);
    QObject::connect(source_.get(), &QAbstractItemModel::rowsRemoved, this,
                     &AppLibraryModel::countsChanged);
    QObject::connect(source_.get(), &QAbstractItemModel::modelReset, this,
                     &AppLibraryModel::countsChanged);
}

AppLibraryModel::~AppLibraryModel() {
    const QSignalBlocker blocker(this);
    QObject::disconnect(this, &QAbstractItemModel::rowsInserted, this,
                        &AppLibraryModel::countsChanged);
    QObject::disconnect(this, &QAbstractItemModel::rowsRemoved, this,
                        &AppLibraryModel::countsChanged);
    QObject::disconnect(this, &QAbstractItemModel::modelReset, this,
                        &AppLibraryModel::countsChanged);
    if (source_) { QObject::disconnect(source_.get(), nullptr, this, nullptr); }
    setSourceModel(nullptr);
    source_.reset();
}

int AppLibraryModel::totalCount() const noexcept { return source_ ? source_->totalCount() : 0; }

QString AppLibraryModel::pcId() const { return source_ ? source_->pcId() : QString(); }

void AppLibraryModel::setPcId(const QString& pcId) { source_->setPcId(pcId); }

void AppLibraryModel::setSearchQuery(const QString& query) {
    if (searchQuery_ == query) { return; }
    beginFilterChange();
    searchQuery_ = query;
    endFilterChange(Direction::Rows);
    emit filterChanged();
}

void AppLibraryModel::setSourceFilter(const QString& source) {
    const QString normalized = source.trimmed().toLower();
    const QString next = normalized.isEmpty() ? QStringLiteral("all") : normalized;
    if (sourceFilter_ == next) { return; }
    beginFilterChange();
    sourceFilter_ = next;
    endFilterChange(Direction::Rows);
    emit filterChanged();
}

void AppLibraryModel::setSortBy(const QString& sortKey) {
    const QString normalized = sortKey.trimmed().toLower();
    const QString next = normalized.isEmpty() ? QStringLiteral("recent") : normalized;
    if (sortBy_ == next) { return; }
    sortBy_ = next;
    invalidate();
    emit filterChanged();
}

void AppLibraryModel::setFavoritesOnly(bool enabled) {
    if (favoritesOnly_ == enabled) { return; }
    beginFilterChange();
    favoritesOnly_ = enabled;
    endFilterChange(Direction::Rows);
    emit filterChanged();
}

void AppLibraryModel::setLaunchersOnly(bool enabled) {
    if (launchersOnly_ == enabled) { return; }
    beginFilterChange();
    launchersOnly_ = enabled;
    if (enabled) { gamesOnly_ = false; }
    endFilterChange(Direction::Rows);
    emit filterChanged();
}

void AppLibraryModel::setGamesOnly(bool enabled) {
    if (gamesOnly_ == enabled) { return; }
    beginFilterChange();
    gamesOnly_ = enabled;
    if (enabled) { launchersOnly_ = false; }
    endFilterChange(Direction::Rows);
    emit filterChanged();
}

void AppLibraryModel::setApps(const QString& pcId, const QList<models::ScreenAppDto>& apps) {
    source_->setApps(pcId, apps);
}

void AppLibraryModel::updateLiveStates(const QString& activeAppId, bool /*activeStarting*/,
                                       const QString& closingId, const QString& stillRunningId) {
    source_->updateLiveStates(activeAppId, closingId, stillRunningId);
}

void AppLibraryModel::notifyArtReady(const QString& appId) { source_->notifyArtReady(appId); }

void AppLibraryModel::setFavorite(const QString& appId, bool favorite) {
    source_->setFavorite(appId, favorite);
}

void AppLibraryModel::setCustomSettingsAppIds(const QSet<QString>& appIds) {
    source_->setCustomSettingsAppIds(appIds);
}

QVariantMap AppLibraryModel::get(int row) const {
    if (!source_) { return {}; }
    const QModelIndex proxyIdx = index(row, 0);
    if (!proxyIdx.isValid()) { return {}; }
    return source_->mapAt(mapToSource(proxyIdx).row());
}

bool AppLibraryModel::filterAcceptsRow(int sourceRow, const QModelIndex& /*sourceParent*/) const {
    const auto& entry = source_->entryAt(sourceRow);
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
        if (!source_->hasCustomSettings(entry.dto.id)) { return false; }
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

bool AppLibraryModel::lessThan(const QModelIndex& sourceLeft,
                               const QModelIndex& sourceRight) const {
    const auto& a = source_->entryAt(sourceLeft.row()).dto;
    const auto& b = source_->entryAt(sourceRight.row()).dto;
    if (sortBy_ == QLatin1String("alpha") || sortBy_ == QLatin1String("az") ||
        sortBy_ == QLatin1String("name")) {
        const int cmp =
            QString::compare(effectiveSortKey(a), effectiveSortKey(b), Qt::CaseInsensitive);
        return cmp != 0 ? (cmp < 0) : (sourceLeft.row() < sourceRight.row());
    }
    if (sortBy_ == QLatin1String("playtime") || sortBy_ == QLatin1String("most_played")) {
        if (a.playtimeMinutes != b.playtimeMinutes) {
            return a.playtimeMinutes > b.playtimeMinutes;
        }
        const int cmp =
            QString::compare(effectiveSortKey(a), effectiveSortKey(b), Qt::CaseInsensitive);
        return cmp != 0 ? (cmp < 0) : (sourceLeft.row() < sourceRight.row());
    }
    // Default / "recent" / "recently_played": running first, then favorites,
    // then lastPlayed desc, then playtime desc, then A-Z.
    if (a.running != b.running) { return a.running; }
    if (a.favorite != b.favorite) { return a.favorite; }
    if (a.lastPlayedEpochSec != b.lastPlayedEpochSec) {
        return a.lastPlayedEpochSec > b.lastPlayedEpochSec;
    }
    if (a.playtimeMinutes != b.playtimeMinutes) { return a.playtimeMinutes > b.playtimeMinutes; }
    const int cmp = QString::compare(effectiveSortKey(a), effectiveSortKey(b), Qt::CaseInsensitive);
    return cmp != 0 ? (cmp < 0) : (sourceLeft.row() < sourceRight.row());
}

void AppLibraryModel::notifyArtRows(const QList<int>& sourceRows, const QList<int>& roles) {
    if (!source_) { return; }
    // Emit art-only role changes straight on proxy indices so dynamicSortFilter
    // never re-evaluates filterAcceptsRow()/lessThan() for artwork refreshes.
    for (const int srcRow : sourceRows) {
        const QModelIndex proxyIdx = mapFromSource(source_->index(srcRow, 0));
        if (proxyIdx.isValid()) { emit dataChanged(proxyIdx, proxyIdx, roles); }
    }
}

} // namespace dish::qml
