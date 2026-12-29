// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/AppLibraryCoordinator.h"

#include <catch2/catch_test_macros.hpp>

#include <QHash>

#include <memory>

using dish::composer::AppLibraryCoordinator;
using dish::models::ScreenAppDto;
using dish::models::ScreenLibraryDto;
using dish::net::MoonlightApp;
using dish::repository::IOfflineAppLibraryStore;

namespace {

class FakeOfflineLibraryStore final : public IOfflineAppLibraryStore {
  public:
    void saveLibraryMetadata(const QString& pcId, const QList<ScreenAppDto>& apps) override {
        saved.insert(pcId, apps);
    }
    QList<ScreenAppDto> loadLibraryMetadata(const QString& pcId) const override {
        return saved.value(pcId);
    }
    void purgeConnection(const QString& pcId) override { saved.remove(pcId); }

    QHash<QString, QList<ScreenAppDto>> saved;
};

} // namespace

TEST_CASE("AppLibraryCoordinator persists offline metadata, toggles favorites, and purges PCs",
          "[composer][library]") {
    dish::test::ensureApp();
    auto store = std::make_shared<FakeOfflineLibraryStore>();

    AppLibraryCoordinator coord;
    coord.setOfflineStore(store);
    coord.setActivePcId(QStringLiteral("pc-1"));
    CHECK(coord.activePcId() == QStringLiteral("pc-1"));

    CHECK_FALSE(coord.isFetchInFlight(QStringLiteral("pc-1")));
    coord.setFetchInFlight(QStringLiteral("pc-1"), true);
    CHECK(coord.isFetchInFlight(QStringLiteral("pc-1")));

    // Storing live Satellite library writes through to IOfflineAppLibraryStore and emits signal.
    int libChanges = 0;
    int favChanges = 0;
    bool lastFavState = false;
    QObject::connect(&coord, &AppLibraryCoordinator::libraryChanged, &coord,
                     [&](const QString&) { ++libChanges; });
    QObject::connect(&coord, &AppLibraryCoordinator::favoriteChanged, &coord,
                     [&](const QString&, const QString&, bool fav) {
                         ++favChanges;
                         lastFavState = fav;
                     });

    ScreenLibraryDto lib;
    lib.etag = QStringLiteral("v1");
    ScreenAppDto app;
    app.id = QStringLiteral("hades");
    app.name = QStringLiteral("Hades");
    app.favorite = false;
    lib.apps.append(app);

    coord.storeSatelliteLibrary(QStringLiteral("pc-1"), lib);
    CHECK(libChanges == 1);
    CHECK(coord.hasSatelliteLibrary(QStringLiteral("pc-1")));
    CHECK(store->saved.contains(QStringLiteral("pc-1")));

    // Toggling favorite updates in-memory + offline store and emits favoriteChanged.
    CHECK(coord.toggleFavorite(QStringLiteral("pc-1"), QStringLiteral("hades")));
    CHECK(favChanges == 1);
    CHECK(lastFavState);
    CHECK(coord.satelliteLibrary(QStringLiteral("pc-1")).apps.front().favorite);
    CHECK(store->saved.value(QStringLiteral("pc-1")).front().favorite);

    // Fresh coordinator hydrates cleanly from offline fallback when live cache is missing.
    AppLibraryCoordinator cold;
    cold.setOfflineStore(store);
    CHECK_FALSE(cold.hasSatelliteLibrary(QStringLiteral("pc-1")));
    cold.loadOfflineFallbackIfMissing(QStringLiteral("pc-1"));
    REQUIRE(cold.hasSatelliteLibrary(QStringLiteral("pc-1")));
    CHECK(cold.satelliteLibrary(QStringLiteral("pc-1")).apps.front().favorite);

    // Moonlight apps & purgeConnection clear both Satellite + Moonlight + offline store.
    coord.storeMoonlightApps(QStringLiteral("pc-1"),
                             {MoonlightApp{QStringLiteral("10"), QStringLiteral("Steam"), false}});
    CHECK(coord.moonlightApps(QStringLiteral("pc-1")).size() == 1);

    coord.purgeConnection(QStringLiteral("pc-1"));
    CHECK_FALSE(coord.hasSatelliteLibrary(QStringLiteral("pc-1")));
    CHECK(coord.moonlightApps(QStringLiteral("pc-1")).isEmpty());
    CHECK_FALSE(store->saved.contains(QStringLiteral("pc-1")));
}
