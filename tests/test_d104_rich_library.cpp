// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unit tests for D-104 Offline Rich Game Library & Box-Art Cards:
//   - Additive ScreenAppDto & ScreenLibraryDto JSON parsing (with backward compat)
//   - Moonlight /applist XML parsing preserving <IsHdrSupported>
//   - Pure C++ GameLibraryFilter sorting, filtering, search, pinned 16:9 strip,
//     source chips, typographic fallback accent, and formatting helpers
//   - Pure C++ CardContextMenu::deriveLibraryAppContextMenu
//   - Thread-safe AppArtworkCache bounded memory eviction, ETag disk cache,
//     magic-byte rejection of corrupt payloads, scaled decoding, and concurrency.

#include "Models/Models.h"
#include "Network/MoonlightHttpClient.h"
#include "core/library/GameLibraryFilter.h"
#include "core/reducer/CardContextMenu.h"
#include "qml/PlayViewMaps.h"
#include "source/library/AppArtworkCache.h"

#include <catch2/catch_test_macros.hpp>

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <atomic>
#include <thread>
#include <vector>

namespace {

using namespace dish;

QByteArray makeTestPng(int width, int height, QColor color) {
    QImage img(width, height, QImage::Format_RGBA8888);
    img.fill(color);
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

} // namespace

TEST_CASE("D-104 ScreenLibraryDto and ScreenAppDto parse rich metadata and legacy fields cleanly",
          "[d104][models]") {
    const QByteArray payload = R"json({
        "schemaVersion": 1,
        "scanning": false,
        "apps": [
            {
                "id": "steam:1091500",
                "name": "Cyberpunk 2077",
                "sortTitle": "Cyberpunk 2077",
                "kind": "game",
                "source": "steam",
                "category": "game",
                "steamAppId": 1091500,
                "installed": true,
                "running": false,
                "closable": true,
                "lastPlayed": "2026-12-20T18:30:00Z",
                "playtimeMinutes": 2480,
                "sizeOnDiskBytes": 74565402624,
                "releaseYear": 2020,
                "genres": ["RPG", "Action"],
                "favorite": true,
                "hidden": false,
                "hdrSupported": true,
                "sessionModeHint": "game",
                "art": {
                    "cover": { "available": true, "etag": "cov-1", "aspect": "2:3" },
                    "hero": { "available": true, "etag": "hero-1", "aspect": "16:9" },
                    "logo": { "available": true, "etag": "logo-1", "aspect": "free" },
                    "icon": { "available": false }
                }
            },
            {
                "id": "legacy-app",
                "name": "Legacy Game",
                "hasArt": true,
                "artEtag": "legacy-etag"
            }
        ]
    })json";

    const QJsonObject root = QJsonDocument::fromJson(payload).object();
    const models::ScreenLibraryDto lib = models::ScreenLibraryDto::fromJson(root);
    CHECK(lib.schemaVersion == 1);
    CHECK_FALSE(lib.scanning);
    REQUIRE(lib.apps.size() == 2);

    const models::ScreenAppDto& cp = lib.apps.at(0);
    CHECK(cp.id == QLatin1String("steam:1091500"));
    CHECK(cp.name == QLatin1String("Cyberpunk 2077"));
    CHECK(cp.source == QLatin1String("steam"));
    CHECK(cp.installed);
    CHECK(cp.favorite);
    CHECK(cp.hdrSupported);
    CHECK(cp.lastPlayedEpochSec > 1'700'000'000LL);
    CHECK(cp.playtimeMinutes == 2480);
    CHECK(cp.sizeOnDiskBytes == 74565402624LL);
    CHECK(cp.releaseYear == 2020);
    REQUIRE(cp.genres.size() == 2);
    CHECK(cp.genres.at(0) == QLatin1String("RPG"));
    CHECK(cp.art.cover.available);
    CHECK(cp.art.cover.etag == QLatin1String("cov-1"));
    CHECK(cp.art.hero.available);
    CHECK(cp.art.logo.available);
    CHECK_FALSE(cp.art.icon.available);
    CHECK(cp.hasArt);
    CHECK(cp.artEtag == QLatin1String("cov-1"));

    // Backward compatibility: legacy `hasArt` + `artEtag` populates `art.cover`.
    const models::ScreenAppDto& legacy = lib.apps.at(1);
    CHECK(legacy.hasArt);
    CHECK(legacy.art.cover.available);
    CHECK(legacy.art.cover.etag == QLatin1String("legacy-etag"));
}

TEST_CASE("P1 Moonlight /applist parser preserves <IsHdrSupported>", "[p1][d104][moonlight]") {
    const QByteArray xml =
        "<root status_code=\"200\">"
        "<App><ID>101</ID><AppTitle>Desktop</AppTitle><IsHdrSupported>0</IsHdrSupported></App>"
        "<App><ID>202</ID><AppTitle>Elden Ring</AppTitle><IsHdrSupported>1</IsHdrSupported></App>"
        "<App><ID>303</ID><AppTitle>Balatro</AppTitle></App>"
        "</root>";

    const QList<net::MoonlightApp> apps = net::parseMoonlightAppList(xml);
    REQUIRE(apps.size() == 3);
    CHECK(apps[0].id == QLatin1String("101"));
    CHECK_FALSE(apps[0].hdrSupported);
    CHECK(apps[1].id == QLatin1String("202"));
    CHECK(apps[1].title == QLatin1String("Elden Ring"));
    CHECK(apps[1].hdrSupported);
    CHECK(apps[2].id == QLatin1String("303"));
    CHECK_FALSE(apps[2].hdrSupported);
}

TEST_CASE("D-104 GameLibraryFilter sorts, filters, separates pinned top strip, and formats cleanly",
          "[d104][library]") {
    std::vector<library::LibraryAppEntry> apps;

    library::LibraryAppEntry desktop;
    desktop.id = "desktop";
    desktop.name = "Desktop";
    desktop.kind = "desktop";
    desktop.category = "desktop";
    desktop.source = "system";
    apps.push_back(desktop);

    library::LibraryAppEntry bigPicture;
    bigPicture.id = "steam-bp";
    bigPicture.name = "Steam Big Picture";
    bigPicture.kind = "steamBigPicture";
    bigPicture.category = "launcher";
    bigPicture.source = "steam";
    apps.push_back(bigPicture);

    library::LibraryAppEntry gRunning;
    gRunning.id = "g1";
    gRunning.name = "Zelda Clone";
    gRunning.source = "gog";
    gRunning.category = "game";
    gRunning.running = true;
    gRunning.playtimeMinutes = 40;
    apps.push_back(gRunning);

    library::LibraryAppEntry gRecent;
    gRecent.id = "g2";
    gRecent.name = "Cyberpunk 2077";
    gRecent.source = "steam";
    gRecent.category = "game";
    gRecent.lastPlayedEpochSec = 1'760'000'000LL;
    gRecent.playtimeMinutes = 300;
    gRecent.hasCustomSettings = true;
    gRecent.genres = {"RPG", "Sci-Fi"};
    apps.push_back(gRecent);

    library::LibraryAppEntry gMostPlayed;
    gMostPlayed.id = "g3";
    gMostPlayed.name = "Factorio";
    gMostPlayed.source = "steam";
    gMostPlayed.category = "game";
    gMostPlayed.lastPlayedEpochSec = 1'750'000'000LL;
    gMostPlayed.playtimeMinutes = 12000;
    apps.push_back(gMostPlayed);

    library::LibraryAppEntry gHidden;
    gHidden.id = "g4";
    gHidden.name = "Hidden Tool";
    gHidden.source = "custom";
    gHidden.category = "game";
    gHidden.hidden = true;
    apps.push_back(gHidden);

    // Default sort: Running -> Recently played -> Most played -> Name A-Z; hidden omitted.
    const auto defView =
        library::filterAndSortLibrary(apps, "", "all", library::LibrarySortMode::Default);
    REQUIRE(defView.pinnedTop.size() == 2U);
    CHECK(defView.pinnedTop[0].id == "desktop");
    CHECK(defView.pinnedTop[1].id == "steam-bp");
    REQUIRE(defView.posters.size() == 3U);
    CHECK(defView.posters[0].id == "g1"); // running
    CHECK(defView.posters[1].id == "g2"); // most recent
    CHECK(defView.posters[2].id == "g3"); // older

    // Most played sort puts Factorio first.
    const auto mpView =
        library::filterAndSortLibrary(apps, "", "all", library::LibrarySortMode::MostPlayed);
    REQUIRE(mpView.posters.size() == 3U);
    CHECK(mpView.posters[0].id == "g3");

    // Name sort orders A-Z.
    const auto nameView =
        library::filterAndSortLibrary(apps, "", "all", library::LibrarySortMode::Name);
    REQUIRE(nameView.posters.size() == 3U);
    CHECK(nameView.posters[0].id == "g2"); // Cyberpunk 2077
    CHECK(nameView.posters[1].id == "g3"); // Factorio
    CHECK(nameView.posters[2].id == "g1"); // Zelda Clone

    // Filter chip "custom_settings" keeps only customized games.
    const auto customView = library::filterAndSortLibrary(apps, "", "custom_settings",
                                                          library::LibrarySortMode::Default);
    CHECK(customView.pinnedTop.empty());
    REQUIRE(customView.posters.size() == 1U);
    CHECK(customView.posters[0].id == "g2");

    // Search matches genres & title case-insensitively.
    const auto searchView =
        library::filterAndSortLibrary(apps, "sci-fi", "all", library::LibrarySortMode::Default);
    REQUIRE(searchView.posters.size() == 1U);
    CHECK(searchView.posters[0].id == "g2");

    // Source chips exclude "system" and hidden apps.
    const auto sources = library::collectAvailableSourceChips(apps);
    CHECK(sources == std::vector<std::string>{"gog", "steam"});

    // Deterministic fallback accent index + localized format helpers.
    const int acc1 = library::deterministicFallbackAccentIndex("steam:1091500");
    CHECK(acc1 == 7);
    CHECK(library::deterministicFallbackAccentIndex("steam:1091500") == acc1);
    CHECK(dish::qml::formatPlaytimeMinutes(0U).isEmpty());
    CHECK(dish::qml::formatPlaytimeMinutes(45U).contains(QStringLiteral("45")));
    CHECK_FALSE(dish::qml::formatPlaytimeMinutes(60U).isEmpty());
    CHECK_FALSE(dish::qml::formatPlaytimeMinutes(150U).isEmpty());
    CHECK(dish::qml::formatPlaytimeMinutes(6000U).contains(QStringLiteral("100")));
    CHECK(dish::qml::formatInstallSizeBytes(0ULL).isEmpty());
    CHECK_FALSE(dish::qml::formatInstallSizeBytes(1ULL).isEmpty());
    CHECK_FALSE(dish::qml::formatInstallSizeBytes(512ULL * 1024ULL * 1024ULL).isEmpty());
    CHECK_FALSE(dish::qml::formatInstallSizeBytes(74ULL * 1024ULL * 1024ULL * 1024ULL).isEmpty());
}

TEST_CASE("D-104 deriveLibraryAppContextMenu respects running, stillRunning, and Desktop rules",
          "[d104][menu]") {
    // Idle game: Play + Game settings.
    reducer::LibraryAppMenuState idle{};
    const auto mIdle = reducer::deriveLibraryAppContextMenu(idle);
    REQUIRE(mIdle.size() == 2U);
    CHECK(mIdle[0].action == reducer::LibraryAppContextAction::Play);
    CHECK(mIdle[1].action == reducer::LibraryAppContextAction::GameSettings);

    // Running closable game adds destructive Close app in group 2.
    reducer::LibraryAppMenuState running{};
    running.running = true;
    running.closable = true;
    const auto mRun = reducer::deriveLibraryAppContextMenu(running);
    REQUIRE(mRun.size() == 3U);
    CHECK(mRun[2].action == reducer::LibraryAppContextAction::CloseApp);
    CHECK(mRun[2].destructive);

    // Still-running game escalates to Force close.
    reducer::LibraryAppMenuState stuck{};
    stuck.running = true;
    stuck.stillRunning = true;
    const auto mStuck = reducer::deriveLibraryAppContextMenu(stuck);
    REQUIRE(mStuck.size() == 3U);
    CHECK(mStuck[2].action == reducer::LibraryAppContextAction::ForceClose);
    CHECK(mStuck[2].destructive);

    // Desktop is never closable even if running.
    reducer::LibraryAppMenuState desktop{};
    desktop.running = true;
    desktop.closable = true;
    desktop.isDesktop = true;
    const auto mDesk = reducer::deriveLibraryAppContextMenu(desktop);
    REQUIRE(mDesk.size() == 2U);
}

TEST_CASE(
    "D-104 AppArtworkCache validates magic bytes, downsamples, persists ETags, and is thread-safe",
    "[d104][art][cache]") {
    QTemporaryDir tmpDir;
    REQUIRE(tmpDir.isValid());

    // Reject HTML / JSON error pages and truncated bytes before touching disk.
    CHECK_FALSE(
        source::library::AppArtworkCache::hasValidImageMagic(QByteArray("<html>404</html>")));
    CHECK_FALSE(
        source::library::AppArtworkCache::hasValidImageMagic(QByteArray("{\"error\":true}")));
    CHECK_FALSE(source::library::AppArtworkCache::hasValidImageMagic(QByteArray("abc")));

    const QByteArray pngBytes = makeTestPng(600, 900, QColor(40, 120, 200));
    REQUIRE(source::library::AppArtworkCache::hasValidImageMagic(pngBytes));

    source::library::AppArtworkCache cache(tmpDir.path(), 512 * 1024, 1024 * 1024);

    // Storing garbage fails and leaves disk ETag empty.
    CHECK_FALSE(cache
                    .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("app1"),
                                     QStringLiteral("cover"), QByteArray("<html>nope</html>"),
                                     QStringLiteral("bad-etag"), QSize(200, 300))
                    .has_value());
    CHECK(cache.diskEtag(QStringLiteral("pc1"), QStringLiteral("app1"), QStringLiteral("cover"))
              .isEmpty());

    // Storing valid 600x900 PNG scales down to fit requestedSize 200x300 cleanly.
    const auto stored = cache.storeImageBytes(QStringLiteral("pc1"), QStringLiteral("app1"),
                                              QStringLiteral("cover"), pngBytes,
                                              QStringLiteral("etag-v1"), QSize(200, 300));
    REQUIRE(stored.has_value());
    CHECK(stored->width() <= 200);
    CHECK(stored->height() <= 300);

    // Memory hit returns both image and ETag immediately without touching disk
    // (verified by deleting all .etag files on disk and still observing the cached ETag).
    const auto memHit = cache.lookupMemory(QStringLiteral("pc1"), QStringLiteral("app1"),
                                           QStringLiteral("cover"), QSize(200, 300));
    REQUIRE(memHit.has_value());
    CHECK(memHit->size() == stored->size());
    {
        QDirIterator it(tmpDir.path(), QStringList{QStringLiteral("*.etag")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) { QFile::remove(it.next()); }
    }
    const auto memEntry = cache.lookupMemoryEntry(QStringLiteral("pc1"), QStringLiteral("app1"),
                                                  QStringLiteral("cover"), QSize(200, 300));
    REQUIRE(memEntry.has_value());
    CHECK(memEntry->etag == QLatin1String("etag-v1"));

    // Payload > 4 MiB cap (kMaxArtFileBytes) is rejected before decode and before write.
    QByteArray oversizedPng = pngBytes;
    oversizedPng.append(
        QByteArray(static_cast<int>(source::library::AppArtworkCache::kMaxArtFileBytes) + 1, '\0'));
    CHECK(source::library::AppArtworkCache::decodeScaledImage(oversizedPng, QSize(200, 300))
              .isNull());
    CHECK_FALSE(cache
                    .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("huge"),
                                     QStringLiteral("cover"), oversizedPng, QStringLiteral("e-big"),
                                     QSize(200, 300))
                    .has_value());
    CHECK(cache.diskEtag(QStringLiteral("pc1"), QStringLiteral("huge"), QStringLiteral("cover"))
              .isEmpty());

    // Oversized .bin file placed on disk is rejected and evicted by lookupDisk() before read.
    cache.clearAll();
    const auto smallStored = cache.storeImageBytes(QStringLiteral("pc1"), QStringLiteral("tamper"),
                                                   QStringLiteral("cover"), pngBytes,
                                                   QStringLiteral("e-tamper"), QSize(120, 180));
    REQUIRE(smallStored.has_value());
    cache.clearMemory();
    {
        QStringList bins;
        QDirIterator it(tmpDir.path(), QStringList{QStringLiteral("*.bin")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) { bins.append(it.next()); }
        REQUIRE(bins.size() == 1);
        QFile f(bins.first());
        REQUIRE(f.open(QIODevice::ReadWrite));
        REQUIRE(f.resize(source::library::AppArtworkCache::kMaxArtFileBytes + 64));
    }
    CHECK_FALSE(cache
                    .lookupDisk(QStringLiteral("pc1"), QStringLiteral("tamper"),
                                QStringLiteral("cover"), QSize(120, 180))
                    .has_value());
    CHECK(cache.diskEtag(QStringLiteral("pc1"), QStringLiteral("tamper"), QStringLiteral("cover"))
              .isEmpty());

    // Canonical length-prefixed hashKey prevents delimiter collisions for IDs containing '|'.
    const QByteArray redPng = makeTestPng(80, 120, QColor(220, 20, 20));
    const QByteArray greenPng = makeTestPng(80, 120, QColor(20, 220, 20));
    REQUIRE(cache
                .storeImageBytes(QStringLiteral("a|b"), QStringLiteral("c"),
                                 QStringLiteral("cover"), redPng, QStringLiteral("etag-ab-c"),
                                 QSize(80, 120))
                .has_value());
    REQUIRE(cache
                .storeImageBytes(QStringLiteral("a"), QStringLiteral("b|c"),
                                 QStringLiteral("cover"), greenPng, QStringLiteral("etag-a-bc"),
                                 QSize(80, 120))
                .has_value());
    const auto hitAbC = cache.lookupMemoryEntry(QStringLiteral("a|b"), QStringLiteral("c"),
                                                QStringLiteral("cover"), QSize(80, 120));
    const auto hitABc = cache.lookupMemoryEntry(QStringLiteral("a"), QStringLiteral("b|c"),
                                                QStringLiteral("cover"), QSize(80, 120));
    REQUIRE(hitAbC.has_value());
    REQUIRE(hitABc.has_value());
    CHECK(hitAbC->etag == QLatin1String("etag-ab-c"));
    CHECK(hitABc->etag == QLatin1String("etag-a-bc"));

    // Re-store pc1/app1 so the disk-hit check below exercises a clean file.
    REQUIRE(cache
                .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("app1"),
                                 QStringLiteral("cover"), pngBytes, QStringLiteral("etag-v1"),
                                 QSize(200, 300))
                .has_value());

    // Clear memory -> disk hit still recovers image + persisted ETag!
    cache.clearMemory();
    CHECK_FALSE(cache
                    .lookupMemory(QStringLiteral("pc1"), QStringLiteral("app1"),
                                  QStringLiteral("cover"), QSize(200, 300))
                    .has_value());
    CHECK(cache.diskEtag(QStringLiteral("pc1"), QStringLiteral("app1"), QStringLiteral("cover")) ==
          QLatin1String("etag-v1"));
    const auto diskHit = cache.lookupDisk(QStringLiteral("pc1"), QStringLiteral("app1"),
                                          QStringLiteral("cover"), QSize(160, 240));
    REQUIRE(diskHit.has_value());
    CHECK(diskHit->etag == QLatin1String("etag-v1"));
    CHECK(diskHit->image.width() <= 160);
    CHECK(diskHit->image.height() <= 240);

    // Multi-threaded concurrent read/write stress test (zero races or crashes).
    std::atomic<int> successes{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&, t] {
            for (int i = 0; i < 12; ++i) {
                const QString appId = QStringLiteral("app_%1_%2").arg(t).arg(i % 4);
                const auto res =
                    cache.storeImageBytes(QStringLiteral("pc1"), appId, QStringLiteral("cover"),
                                          pngBytes, QStringLiteral("e%1").arg(i), QSize(120, 180));
                if (res.has_value() && !res->isNull()) {
                    successes.fetch_add(1, std::memory_order_relaxed);
                }
                static_cast<void>(cache.lookupDisk(QStringLiteral("pc1"), appId,
                                                   QStringLiteral("cover"), QSize(120, 180)));
            }
        });
    }
    for (auto& w : workers) { w.join(); }
    CHECK(successes.load(std::memory_order_relaxed) == 48);
}

TEST_CASE("D-104 AppArtworkCache rejects truncated PNG and JPEG payloads without caching (X-13)",
          "[d104][art][x13]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    source::library::AppArtworkCache cache(tmp.path());

    // Build real PNG and JPEG payloads via QImage so Qt's decoder would otherwise decode a
    // truncated JPEG as a partial image if structural completeness weren't checked first.
    QImage sample(64, 96, QImage::Format_RGB32);
    sample.fill(QColor(24, 140, 210));
    QByteArray fullPng;
    {
        QBuffer b(&fullPng);
        REQUIRE(b.open(QIODevice::WriteOnly));
        REQUIRE(sample.save(&b, "PNG"));
    }
    QByteArray fullJpeg;
    {
        QBuffer b(&fullJpeg);
        REQUIRE(b.open(QIODevice::WriteOnly));
        REQUIRE(sample.save(&b, "JPG", 85));
    }

    const QByteArray partialPng = fullPng.left(fullPng.size() - 8);
    const QByteArray partialJpeg = fullJpeg.left(fullJpeg.size() - 2); // strips FF D9 EOI

    CHECK_FALSE(source::library::AppArtworkCache::hasValidImageMagic(partialPng));
    CHECK_FALSE(source::library::AppArtworkCache::hasValidImageMagic(partialJpeg));
    CHECK(source::library::AppArtworkCache::decodeScaledImage(partialPng, QSize(64, 96)).isNull());
    CHECK(source::library::AppArtworkCache::decodeScaledImage(partialJpeg, QSize(64, 96)).isNull());

    CHECK_FALSE(cache
                    .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("trunc-png"),
                                     QStringLiteral("cover"), partialPng, QStringLiteral("e-png"),
                                     QSize(64, 96))
                    .has_value());
    CHECK_FALSE(cache
                    .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("trunc-jpg"),
                                     QStringLiteral("cover"), partialJpeg, QStringLiteral("e-jpg"),
                                     QSize(64, 96))
                    .has_value());

    // Neither memory nor disk should contain any entry for the rejected partial images.
    CHECK_FALSE(cache
                    .lookupDisk(QStringLiteral("pc1"), QStringLiteral("trunc-png"),
                                QStringLiteral("cover"), QSize(64, 96))
                    .has_value());
    CHECK_FALSE(cache
                    .lookupDisk(QStringLiteral("pc1"), QStringLiteral("trunc-jpg"),
                                QStringLiteral("cover"), QSize(64, 96))
                    .has_value());
    CHECK(
        cache.diskEtag(QStringLiteral("pc1"), QStringLiteral("trunc-png"), QStringLiteral("cover"))
            .isEmpty());
    CHECK(
        cache.diskEtag(QStringLiteral("pc1"), QStringLiteral("trunc-jpg"), QStringLiteral("cover"))
            .isEmpty());

    // Complete PNG and JPEG still cache and reload cleanly.
    REQUIRE(cache
                .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("ok-png"),
                                 QStringLiteral("cover"), fullPng, QStringLiteral("e-ok-png"),
                                 QSize(64, 96))
                .has_value());
    REQUIRE(cache
                .storeImageBytes(QStringLiteral("pc1"), QStringLiteral("ok-jpg"),
                                 QStringLiteral("cover"), fullJpeg, QStringLiteral("e-ok-jpg"),
                                 QSize(64, 96))
                .has_value());
}
