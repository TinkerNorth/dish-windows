// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Regression tests for:
//   - All 12 canonical 64-bit unsigned ASCII-lowercase FNV-1a golden vectors
//   - The 34 fallback monogram golden vectors all five Dish clients carry
//   - AppLibraryModel surgical dataChanged (zero model resets on live/favorite/art)
//   - Canonical 11-stop bitrate ladder + legacy preservation + soundStrategy
//   - HostDeduplication invalid MAC rejection (all-zeros, broadcast, malformed)
//   - AutoProbe Punktfunk :47990 + IPv6 fe80::/fc00::/fd00:: LAN classification
//   - DishDeepLink dish://pair-relay + SessionInputMode D-99 stick mapping

#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Util/FallbackMonogram.h"
#include "core/library/FallbackArt.h"
#include "core/net/AutoProbe.h"
#include "source/net/DeepLinkCodec.h"
#include "source/net/HostAddressParser.h"
#include "core/reducer/HostDeduplication.h"
#include "core/screen/SessionInputMode.h"
#include "core/screen/StreamQuickSettings.h"
#include "qml/AppLibraryModel.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLocale>
#include <QString>
#include <QStringView>
#include <QThread>

#include <array>
#include <cstdint>
#include <string_view>

TEST_CASE("FNV-1a 64-bit ASCII-lowercase hash matches all 12 cross-repo golden vectors",
          "[library][fnv1a][vectors]") {
    struct GoldenVector {
        std::string_view input;
        std::uint64_t hash;
        int paletteIndex;
    };
    const std::array<GoldenVector, 12> vectors{{
        {"", 0xCBF29CE484222325ULL, 5},
        {"gog:1207658924", 0x2A6EE0DF6C7A2C00ULL, 0},
        {"steam:1245620", 0xDA4A749B03C56EC1ULL, 1},
        {"STEAM:1245620", 0xDA4A749B03C56EC1ULL, 1},
        {"ubisoft:5059", 0xC0DB1C8A839462B2ULL, 2},
        {"desktop", 0xE177654E8AEB6B13ULL, 3},
        {"steam:367520", 0x3616057905AEDAE4ULL, 4},
        {"steam:1145360", 0xF17B41CA03D5C1A5ULL, 5},
        {"playnite:00000000-0000-0000-0000-000000000001", 0x96826A60CBF7B43EULL, 6},
        {"steam:1091500", 0xCC2076BA6F0BF68FULL, 7},
        {"app:\xC3\x9C"
         "ber-Spiel",
         0xE53344991DC47318ULL, 0},
        {"app:\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0",
         0x526490D0A52B1D5FULL, 7},
    }};

    for (const auto& v : vectors) {
        CHECK(dish::library::fnv1a64AppId(v.input) == v.hash);
        CHECK(dish::library::fallbackPaletteIndex(v.input) == v.paletteIndex);
    }
}

TEST_CASE("Fallback monogram matches the 34 golden vectors, on a Turkish PC too",
          "[library][monogram][vectors]") {
    struct GoldenVector {
        QStringView title;
        QStringView monogram;
    };
    constexpr std::array<GoldenVector, 34> vectors{{
        {u"The Witcher 3", u"W3"},
        {u"Half-Life 2", u"H2"},
        {u"A Plague Tale", u"PT"},
        {u"Cyberpunk", u"CY"},
        {u"Hades", u"HA"},
        {u"Portal", u"PO"},
        {u"The Matrix", u"MA"},
        {u"X", u"X"},
        {u"Cyberpunk 2077", u"C2"},
        {u"The", u"TH"},
        {u"An Untitled Game", u"UG"},
        {u"An Elder Scrolls Legend", u"ES"},
        {u"Hades II", u"HI"},
        {u"Balatro", u"BA"},
        {u"NieR:Automata", u"NI"},
        {u"Fate/stay night", u"FN"},
        {u"Half_Life", u"HA"},
        {u"Red Dead Redemption 2", u"RD"},
        {u"portal 2", u"P2"},
        {u"the witcher", u"WI"},
        {u"  Hades  ", u"HA"},
        {u"a b", u"B"},
        {u"", u"?"},
        {u"   ", u"?"},
        {u"Über", u"ÜB"},
        {u"日本語", u"日本"},
        {u"Final\u00A0Fantasy", u"FF"},
        {u"日本\u3000語", u"日語"},
        {u"Half\tLife", u"HL"},
        {u"e\u0301clair", u"E\u0301C"},
        {u"\U0001F600 Game", u"\U0001F600G"},
        {u"ßeta", u"SS"},
        {u"inside", u"IN"},
        {u"über", u"ÜB"},
    }};

    const QLocale before;
    for (const QLocale& device : {QLocale::c(), QLocale(QLocale::Turkish)}) {
        QLocale::setDefault(device);
        for (const auto& v : vectors) {
            INFO(device.name().toStdString() << ": " << v.title.toUtf8().toStdString());
            CHECK(dish::library::fallbackMonogram(v.title.toString()).toStdString() ==
                  v.monogram.toUtf8().toStdString());
        }
    }
    QLocale::setDefault(before);
}

TEST_CASE("AppLibraryModel emits surgical dataChanged without resetting on live state & favorites",
          "[library][model]") {
    dish::test::ensureApp();
    int resetCount = 0;
    int layoutChangedCount = 0;
    int dataChangedCount = 0;
    int countsChangedCount = 0;
    dish::qml::AppLibraryModel model;
    model.setGamesOnly(true);

    QList<dish::models::ScreenAppDto> apps;
    dish::models::ScreenAppDto desk;
    desk.id = QStringLiteral("desktop");
    desk.kind = QStringLiteral("desktop");
    desk.category = QStringLiteral("desktop");
    desk.name = QStringLiteral("Desktop");
    apps.append(desk);

    dish::models::ScreenAppDto cp;
    cp.id = QStringLiteral("steam:1091500");
    cp.kind = QStringLiteral("game");
    cp.category = QStringLiteral("game");
    cp.source = QStringLiteral("steam");
    cp.name = QStringLiteral("Cyberpunk 2077");
    cp.installed = true;
    apps.append(cp);

    dish::models::ScreenAppDto bal;
    bal.id = QStringLiteral("gog:balatro");
    bal.kind = QStringLiteral("game");
    bal.category = QStringLiteral("game");
    bal.source = QStringLiteral("gog");
    bal.name = QStringLiteral("Balatro");
    bal.installed = true;
    apps.append(bal);

    model.setApps(QStringLiteral("pc-1"), apps);
    REQUIRE(model.rowCount() == 2);

    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resetCount; });
    QObject::connect(&model, &QAbstractItemModel::layoutChanged, [&] { ++layoutChangedCount; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++dataChangedCount; });
    QObject::connect(&model, &dish::qml::AppLibraryModel::countsChanged,
                     [&] { ++countsChangedCount; });

    // Live state update must NOT reset the model.
    model.updateLiveStates(QStringLiteral("steam:1091500"), false, QString(), QString());
    CHECK(resetCount == 0);
    CHECK(dataChangedCount == 1);
    CHECK(model.get(0).value(QStringLiteral("appId")).toString() ==
          QStringLiteral("steam:1091500"));

    // Toggling favorite emits surgical dataChanged when not filtered by favorites.
    model.setFavorite(QStringLiteral("gog:balatro"), true);
    CHECK(resetCount == 0);
    CHECK(dataChangedCount == 2);

    // Coalesced artwork notification emits surgical dataChanged with ZERO sort/layout churn.
    const int layoutsBeforeArt = layoutChangedCount;
    model.notifyArtReady(QStringLiteral("steam:1091500"));
    QElapsedTimer t;
    t.start();
    while (dataChangedCount < 3 && t.elapsed() < 500) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(5);
    }
    CHECK(resetCount == 0);
    CHECK(dataChangedCount == 3);
    CHECK(layoutChangedCount == layoutsBeforeArt);

    // Filter & sort changes narrow and reorder without ever resetting the model, and emit
    // countsChanged whenever visible row count moves.
    const int countsBeforeFilter = countsChangedCount;
    model.setFavoritesOnly(true);
    CHECK(resetCount == 0);
    CHECK(countsChangedCount > countsBeforeFilter);
    REQUIRE(model.rowCount() == 1);
    CHECK(model.totalCount() == 3);
    CHECK(model.data(model.index(0, 0), dish::qml::AppLibraryModel::AppIdRole).toString() ==
          QStringLiteral("gog:balatro"));
    CHECK(model.get(0).value(QStringLiteral("id")).toString() == QStringLiteral("gog:balatro"));

    model.setFavoritesOnly(false);
    model.setSearchQuery(QStringLiteral("cyber"));
    CHECK(resetCount == 0);
    REQUIRE(model.rowCount() == 1);
    CHECK(model.get(0).value(QStringLiteral("appId")).toString() ==
          QStringLiteral("steam:1091500"));

    model.setSearchQuery(QString());
    model.setSortBy(QStringLiteral("alpha"));
    CHECK(resetCount == 0);
    REQUIRE(model.rowCount() == 2);
    CHECK(model.get(0).value(QStringLiteral("appId")).toString() == QStringLiteral("gog:balatro"));
    CHECK(model.get(1).value(QStringLiteral("appId")).toString() ==
          QStringLiteral("steam:1091500"));
}

TEST_CASE("AppLibraryModel teardown emits zero reset or count signals", "[library][model]") {
    dish::test::ensureApp();
    int aboutToBeResetCount = 0;
    int resetCount = 0;
    int countsChangedCount = 0;
    int destroyedCount = 0;
    {
        dish::qml::AppLibraryModel model;
        dish::models::ScreenAppDto game;
        game.id = QStringLiteral("steam:1091500");
        game.kind = QStringLiteral("game");
        game.category = QStringLiteral("game");
        game.source = QStringLiteral("steam");
        game.name = QStringLiteral("Cyberpunk 2077");
        game.installed = true;
        model.setApps(QStringLiteral("pc-1"), {game});
        REQUIRE(model.rowCount() == 1);
        REQUIRE(model.totalCount() == 1);
        REQUIRE(model.pcId() == QStringLiteral("pc-1"));

        QObject::connect(&model, &QAbstractItemModel::modelAboutToBeReset, [&] {
            ++aboutToBeResetCount;
            (void)model.totalCount();
            (void)model.pcId();
        });
        QObject::connect(&model, &QAbstractItemModel::modelReset, [&] {
            ++resetCount;
            (void)model.totalCount();
            (void)model.pcId();
        });
        QObject::connect(&model, &dish::qml::AppLibraryModel::countsChanged, [&] {
            ++countsChangedCount;
            (void)model.totalCount();
            (void)model.pcId();
        });
        QObject::connect(&model, &QObject::destroyed, [&] { ++destroyedCount; });
        model.notifyArtReady(QStringLiteral("steam:1091500"));
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    CHECK(aboutToBeResetCount == 0);
    CHECK(resetCount == 0);
    CHECK(countsChangedCount == 0);
    CHECK(destroyedCount == 1);
}

TEST_CASE("Canonical 11-stop bitrate ladder, soundStrategy, HostDeduplication, and AutoProbe",
          "[settings][net][dedup]") {
    const std::array<int, 11> expectedStops{0,     5000,   10000,  20000,  35000, 50000,
                                            80000, 100000, 150000, 200000, 250000};
    CHECK(dish::screen::kCanonicalBitrateLadderKbps == expectedStops);
    CHECK(dish::screen::isCanonicalBitrateKbps(35000));
    CHECK(dish::screen::isCanonicalBitrateKbps(250000));
    CHECK_FALSE(dish::screen::isCanonicalBitrateKbps(15000));

    // Legacy custom bitrate preserved on sanitizeInPlace; > 250000 clamped to 250000.
    dish::screen::StreamSettingsOverrides legacy{};
    legacy.maxBitrateKbps = 15000;
    legacy.sanitizeInPlace();
    REQUIRE(legacy.maxBitrateKbps.has_value());
    CHECK(*legacy.maxBitrateKbps == 15000);
    dish::screen::StreamSettingsOverrides highCap{};
    highCap.maxBitrateKbps = 300000;
    highCap.sanitizeInPlace();
    REQUIRE(highCap.maxBitrateKbps.has_value());
    CHECK(*highCap.maxBitrateKbps == 250000);

    // soundStrategy cascade across Global -> Per-PC -> Per-Game -> Live.
    dish::screen::StreamSettingsOverrides g{};
    g.soundStrategy = "virtual_sink";
    dish::screen::StreamSettingsOverrides pc{};
    pc.soundStrategy = "loopback_shared";
    const auto resolved = dish::screen::resolveStreamSettings(
        g, pc, {}, {}, dish::screen::DisplayProbeInfo{}, dish::screen::HostStreamCapabilities{});
    CHECK(resolved.soundStrategy == "loopback_shared");

    // HostDeduplication rejects all-zero, broadcast, and malformed MACs.
    CHECK(dish::reducer::normalizeMacAddress("00:00:00:00:00:00").empty());
    CHECK(dish::reducer::normalizeMacAddress("FF:FF:FF:FF:FF:FF").empty());
    CHECK(dish::reducer::normalizeMacAddress("not-a-mac").empty());
    CHECK(dish::reducer::normalizeMacAddress("AA-BB-CC-DD-EE-FF") == "aabbccddeeff");

    // AutoProbe Punktfunk default port 47990 and IPv6 ULA/link-local LAN classification.
    CHECK(dish::net::kPunktfunkDefaultPort == 47990);
    CHECK(dish::net::isPrivateHostLiteral("fe80::1"));
    CHECK(dish::net::isPrivateHostLiteral("fd12:3456:789a::1"));
    CHECK(dish::net::isPrivateHostLiteral("fc00::1"));
    CHECK_FALSE(dish::net::isPrivateHostLiteral("2001:4860:4860::8888"));
    const auto ipv6Parsed = dish::net::parseAddressTarget("[fe80::1]:9443");
    CHECK(ipv6Parsed.valid);
    CHECK(ipv6Parsed.isLan);

    // dish://pair-relay deep link parsing (supports both pin/pc and legacy code/name).
    const auto relay =
        dish::net::parseDishDeepLink("dish://pair-relay?code=4821&host=192.168.1.50&name=GamingPC");
    REQUIRE(relay.has_value());
    CHECK(relay->target == dish::net::DeepLinkTarget::PairRelay);
    CHECK(relay->code == "4821");
    CHECK(relay->host == "192.168.1.50");
    CHECK(relay->name == "GamingPC");

    const auto tvRelay = dish::net::parseDishDeepLink(
        "dish://pair-relay?v=1&host=192.168.1.50&pc=LivingRoomPC&pin=938214&protocol=satellite");
    REQUIRE(tvRelay.has_value());
    CHECK(tvRelay->target == dish::net::DeepLinkTarget::PairRelay);
    CHECK(tvRelay->code == "938214");
    CHECK(tvRelay->host == "192.168.1.50");
    CHECK(tvRelay->name == "LivingRoomPC");

    // D-99 Virtual Mouse sticks: Right = cursor, Left = scroll (and swapSticks swaps them).
    dish::screen::ControllerVirtualMouse vm;
    vm.reset(32768U, 32768U);
    dish::screen::VirtualMouseInput stdIn{};
    stdIn.rsX = 30000;
    stdIn.lsY = 30000;
    const auto stdStep = vm.step(stdIn, 0.050, 1000U);
    CHECK(stdStep.emitPointerAbs);
    CHECK(stdStep.pointerAbs.normX > 32768U);
    CHECK(stdStep.pointerAbs.wheelV != 0);

    vm.reset(32768U, 32768U);
    dish::screen::VirtualMouseInput swapIn{};
    swapIn.lsX = 30000;
    swapIn.rsY = 30000;
    swapIn.swapSticks = true;
    const auto swappedStep = vm.step(swapIn, 0.050, 2000U);
    CHECK(swappedStep.emitPointerAbs);
    CHECK(swappedStep.pointerAbs.normX > 32768U);
    CHECK(swappedStep.pointerAbs.wheelV != 0);
}
