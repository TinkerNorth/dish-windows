// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Typed, virtualized QAbstractListModel for D-104 Game Library grids and
// launcher rails. Replaces QVariantList/Repeater rebuilds with surgical
// dataChanged() updates, 32 ms coalesced artwork invalidation, instant
// search/source/favorites/sort filtering, and canonical FNV-1a 64-bit fallback
// palette + monogram metadata. Lives in dish_core (zero Qt Quick link).

#pragma once

#include "Models/Models.h"

#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <vector>

namespace dish::qml {

class AppLibraryModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countsChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countsChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(QString sourceFilter READ sourceFilter WRITE setSourceFilter NOTIFY filterChanged)
    Q_PROPERTY(QString sortBy READ sortBy WRITE setSortBy NOTIFY filterChanged)
    Q_PROPERTY(bool favoritesOnly READ favoritesOnly WRITE setFavoritesOnly NOTIFY filterChanged)
    Q_PROPERTY(bool launchersOnly READ launchersOnly WRITE setLaunchersOnly NOTIFY filterChanged)
    Q_PROPERTY(bool gamesOnly READ gamesOnly WRITE setGamesOnly NOTIFY filterChanged)

  public:
    enum Roles : std::uint16_t {
        AppIdRole = Qt::UserRole + 1,
        NameRole,
        KindRole,
        SourceRole,
        CategoryRole,
        RunningRole,
        ClosingRole,
        CloseStateRole,
        ClosableRole,
        FavoriteRole,
        InstalledRole,
        HasArtRole,
        ArtUrlRole,
        HeroUrlRole,
        LogoUrlRole,
        ArtAspectRole,
        ArtRevisionRole,
        FallbackIndexRole,
        MonogramRole,
        PlaytimeMinutesRole,
        LastPlayedEpochSecRole,
        SizeOnDiskBytesRole,
        ReleaseYearRole,
        HdrSupportedRole,
        PcIdRole,
        HasCustomSettingsRole,
    };

    explicit AppLibraryModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int totalCount() const noexcept { return static_cast<int>(allApps_.size()); }

    QString searchQuery() const { return searchQuery_; }
    void setSearchQuery(const QString& query);

    QString sourceFilter() const { return sourceFilter_; }
    void setSourceFilter(const QString& source);

    QString sortBy() const { return sortBy_; }
    void setSortBy(const QString& sort);

    bool favoritesOnly() const noexcept { return favoritesOnly_; }
    void setFavoritesOnly(bool enabled);

    bool launchersOnly() const noexcept { return launchersOnly_; }
    void setLaunchersOnly(bool enabled);

    bool gamesOnly() const noexcept { return gamesOnly_; }
    void setGamesOnly(bool enabled);

    QString pcId() const { return pcId_; }
    void setPcId(const QString& pcId);

    // Replaces the backing catalog (skips reset when entries are unchanged).
    void setApps(const QString& pcId, const QList<models::ScreenAppDto>& apps);

    // Surgically patches running/closing/closeState roles across visible rows
    // with zero beginResetModel() churn.
    void updateLiveStates(const QString& activeAppId, bool activeStarting, const QString& closingId,
                          const QString& stillRunningId);

    // Marks an app's artwork ready and emits coalesced (32 ms) dataChanged for
    // ArtRevisionRole / ArtUrlRole / HasArtRole strictly on affected rows.
    void notifyArtReady(const QString& appId);

    // Updates the favorite flag on a single app with surgical dataChanged (or
    // filter re-evaluation when favoritesOnly is active).
    void setFavorite(const QString& appId, bool favorite);

    // Updates which app IDs currently have per-game stream settings overrides.
    void setCustomSettingsAppIds(const QSet<QString>& appIds);

    Q_INVOKABLE QVariantMap get(int row) const;

  signals:
    void countsChanged();
    void filterChanged();

  private:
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

    static QString buildArtUrl(const QString& pcId, const QString& appId, const QString& variant,
                               const QString& etag, int rev);
    static Entry makeEntry(const QString& pcId, const models::ScreenAppDto& dto, int artRevision);
    bool passesFilter(const Entry& entry) const;
    void rebuildVisible();
    void flushPendingArt();

    QString pcId_;
    QString searchQuery_;
    QString sourceFilter_ = QStringLiteral("all");
    QString sortBy_ = QStringLiteral("recent");
    bool favoritesOnly_ = false;
    bool launchersOnly_ = false;
    bool gamesOnly_ = false;

    std::vector<Entry> allApps_;
    std::vector<std::size_t> visibleIndices_;
    QSet<QString> customSettingsAppIds_;
    QHash<QString, int> artRevisions_;
    QSet<QString> pendingArtAppIds_;
    QTimer artCoalesceTimer_;
};

} // namespace dish::qml
