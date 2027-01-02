// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Typed, virtualized QSortFilterProxyModel for D-104 Game Library grids and
// launcher rails. Backs an internal diffed source model (ModelListDiff.h) with
// Qt's proxy filtering/sorting, 32 ms coalesced artwork invalidation guarded by
// dataChangeRelevanceFlags() so art updates never trigger sort/filter churn,
// and canonical FNV-1a 64-bit fallback palette + monogram metadata. Lives in
// dish_core (zero Qt Quick link).

#pragma once

#include "Models/Models.h"

#include <QList>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <memory>

namespace dish::qml {

class AppLibrarySourceModel;

class AppLibraryModel : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countsChanged)
    Q_PROPERTY(int count READ count NOTIFY countsChanged)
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
    ~AppLibraryModel() override;

    int totalCount() const noexcept;
    int count() const { return rowCount(); }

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

    QString pcId() const;
    void setPcId(const QString& pcId);

    void setApps(const QString& pcId, const QList<models::ScreenAppDto>& apps);
    void updateLiveStates(const QString& activeAppId, bool activeStarting, const QString& closingId,
                          const QString& stillRunningId);
    void notifyArtReady(const QString& appId);
    void setFavorite(const QString& appId, bool favorite);
    void setCustomSettingsAppIds(const QSet<QString>& appIds);

    Q_INVOKABLE QVariantMap get(int row) const;

  signals:
    void countsChanged();
    void filterChanged();

  protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    bool lessThan(const QModelIndex& sourceLeft, const QModelIndex& sourceRight) const override;
    Q_INVOKABLE QSortFilterProxyModel::DataChangeRelevanceFlags
    dataChangeRelevanceFlags(const QModelIndex& sourceTopLeft, const QModelIndex& sourceBottomRight,
                             const QList<int>& roles) const;

  private:
    std::unique_ptr<AppLibrarySourceModel> source_;
    QString searchQuery_;
    QString sourceFilter_ = QStringLiteral("all");
    QString sortBy_ = QStringLiteral("recent");
    bool favoritesOnly_ = false;
    bool launchersOnly_ = false;
    bool gamesOnly_ = false;
};

} // namespace dish::qml
