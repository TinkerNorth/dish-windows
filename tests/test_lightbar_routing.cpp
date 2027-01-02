// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/LightbarRouting.h"

#include "Network/SatelliteClient.h"
#include "QSettingsFixture.h"
#include "repository/SettingsKeys.h"
#include "repository/SlotToggleRepository.h"
#include "source/store/SlotToggleStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

using dish::LightbarColor;
using dish::lightbarColorFromLightbarMessage;
using dish::repository::SlotToggleRepository;
using dish::source::LightbarEnabledStore;
using dish::test::makeSharedSettings;
using LightbarMessage = dish::net::SatelliteClient::LightbarMessage;

namespace {

LightbarMessage makeLightbar(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    LightbarMessage lm;
    lm.controllerIndex = 0;
    lm.r = r;
    lm.g = g;
    lm.b = b;
    return lm;
}

} // namespace

TEST_CASE("MSG_LIGHTBAR colour is applied when the light bar follows the game",
          "[lightbar][routing]") {
    const auto color =
        lightbarColorFromLightbarMessage(makeLightbar(0x12, 0x34, 0x56), /*followGame=*/true);
    REQUIRE(color.has_value());
    REQUIRE(*color == LightbarColor{0x12, 0x34, 0x56});
}

TEST_CASE("MSG_LIGHTBAR colour is suppressed when the light bar is Off", "[lightbar][routing]") {
    const auto color =
        lightbarColorFromLightbarMessage(makeLightbar(0xFF, 0xFF, 0xFF), /*followGame=*/false);
    REQUIRE_FALSE(color.has_value());
}

TEST_CASE("routing carries the full 0..255 channel range", "[lightbar][routing]") {
    SECTION("all zero") {
        const auto c = lightbarColorFromLightbarMessage(makeLightbar(0, 0, 0), true);
        REQUIRE(c.has_value());
        REQUIRE(*c == LightbarColor{0, 0, 0});
    }
    SECTION("all max") {
        const auto c = lightbarColorFromLightbarMessage(makeLightbar(0xFF, 0xFF, 0xFF), true);
        REQUIRE(c.has_value());
        REQUIRE(*c == LightbarColor{0xFF, 0xFF, 0xFF});
    }
}

TEST_CASE("per-controller light bar preference combines with global follow-game switch",
          "[lightbar][routing]") {
    const auto lm = makeLightbar(0x10, 0x20, 0x30);
    CHECK(lightbarColorFromLightbarMessage(lm, true, true) == LightbarColor{0x10, 0x20, 0x30});
    CHECK_FALSE(lightbarColorFromLightbarMessage(lm, false, true).has_value());
    CHECK_FALSE(lightbarColorFromLightbarMessage(lm, true, false).has_value());
    CHECK_FALSE(lightbarColorFromLightbarMessage(lm, false, false).has_value());
}

TEST_CASE("LightbarEnabledStore defaults to Follow game, persists per slot, and forgets cleanly",
          "[lightbar][store]") {
    const auto settings = makeSharedSettings();
    const QString slotId = QStringLiteral("usb:054c:0ce6");
    const QString key = QLatin1String(dish::repository::keys::kLightbarPreferencesKey);
    {
        SlotToggleRepository repo(key, settings);
        LightbarEnabledStore store(&repo);
        CHECK(LightbarEnabledStore::kDefaultEnabled);
        CHECK(store.isEnabled(slotId));
        CHECK_FALSE(repo.get(slotId).has_value());

        store.setEnabled(slotId, false);
        CHECK_FALSE(store.isEnabled(slotId));
        REQUIRE(repo.get(slotId).has_value());
        CHECK_FALSE(repo.get(slotId)->enabled);
    }
    // Survives restart over the same QSettings backend.
    {
        SlotToggleRepository repo(key, settings);
        LightbarEnabledStore store(&repo);
        CHECK_FALSE(store.isEnabled(slotId));
        REQUIRE(repo.get(slotId).has_value());

        store.forget(slotId);
        CHECK(store.isEnabled(slotId));
        CHECK_FALSE(repo.get(slotId).has_value());
    }
}
