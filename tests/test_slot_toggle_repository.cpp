// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SlotToggleRepository backs all five per-slot boolean switches (motion,
// rumble, lightbar, mic, speaker) keyed apart in one shared QSettings store.
// get() on an unwritten slot answers nullopt so the store layer owns defaults.

#include "repository/QSettingsJsonRows.h"
#include "repository/SettingsKeys.h"
#include "repository/SlotToggleRepository.h"

#include "QSettingsFixture.h"
#include "RepositoryContract.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

using dish::repository::readJsonArray;
using dish::repository::SlotToggle;
using dish::repository::SlotToggleRepository;
using dish::repository::writeJsonArray;
using dish::test::makeSharedSettings;
namespace keys = dish::repository::keys;

TEST_CASE("SlotToggleRepository satisfies the repository contract", "[repository][slot-toggle]") {
    dish::test::runRepositoryContract<QString, SlotToggle>(
        [] {
            return std::make_unique<SlotToggleRepository>(
                QLatin1String(keys::kMotionPreferencesKey), makeSharedSettings());
        },
        [](int i) { return QStringLiteral("slot-%1").arg(i); },
        [](const QString& k) { return SlotToggle{k, (k.size() % 2) == 0}; });
}

TEST_CASE("toggles round-trip durably as compact JSON", "[slot-toggle]") {
    const auto settings = makeSharedSettings();
    const QString key = QLatin1String(keys::kRumblePreferencesKey);
    {
        SlotToggleRepository repo(key, settings);
        repo.put(SlotToggle{"sdl:1", true});
        repo.put(SlotToggle{"9", false});
    }
    const QByteArray raw = settings->value(key).toByteArray();
    REQUIRE_FALSE(raw.isEmpty());
    CHECK_FALSE(raw.contains('\n'));

    const SlotToggleRepository reopened(key, settings);
    REQUIRE(reopened.get("sdl:1").has_value());
    CHECK(reopened.get("sdl:1")->enabled);
    REQUIRE(reopened.get("9").has_value());
    CHECK_FALSE(reopened.get("9")->enabled);
    CHECK_FALSE(reopened.get("never-written").has_value());
}

TEST_CASE("corrupt JSON and malformed elements fall back safely", "[slot-toggle]") {
    const auto settings = makeSharedSettings();
    const QString key = QLatin1String(keys::kMotionPreferencesKey);

    settings->setValue(key, QByteArrayLiteral("{not valid json"));
    const SlotToggleRepository corrupt(key, settings);
    CHECK(corrupt.all().empty());
    CHECK_FALSE(corrupt.get("anything").has_value());

    settings->setValue(
        key, QByteArrayLiteral(R"([1,{"slot":"9","on":true},{"k":"7","slot":"7","on":false}])"));
    const SlotToggleRepository partial(key, settings);
    CHECK(partial.all().size() == 1);
    REQUIRE(partial.get("7").has_value());
    CHECK_FALSE(partial.get("7")->enabled);
}

TEST_CASE("distinct list keys stay isolated inside one shared QSettings store", "[slot-toggle]") {
    const auto settings = makeSharedSettings();
    SlotToggleRepository motion(QLatin1String(keys::kMotionPreferencesKey), settings);
    SlotToggleRepository rumble(QLatin1String(keys::kRumblePreferencesKey), settings);
    SlotToggleRepository lightbar(QLatin1String(keys::kLightbarPreferencesKey), settings);
    SlotToggleRepository mic(QLatin1String(keys::kMicPreferencesKey), settings);
    SlotToggleRepository speaker(QLatin1String(keys::kSpeakerPreferencesKey), settings);

    motion.put(SlotToggle{"9", false});
    lightbar.put(SlotToggle{"9", false});
    mic.put(SlotToggle{"9", true});
    CHECK_FALSE(rumble.get("9").has_value());
    CHECK_FALSE(speaker.get("9").has_value());

    rumble.put(SlotToggle{"9", true});
    speaker.put(SlotToggle{"9", false});
    rumble.clear();
    speaker.clear();

    REQUIRE(motion.get("9").has_value());
    CHECK_FALSE(motion.get("9")->enabled);
    REQUIRE(lightbar.get("9").has_value());
    CHECK_FALSE(lightbar.get("9")->enabled);
    REQUIRE(mic.get("9").has_value());
    CHECK(mic.get("9")->enabled);
    CHECK_FALSE(rumble.get("9").has_value());
    CHECK_FALSE(speaker.get("9").has_value());
}

TEST_CASE("remove and in-place replace keep other slots intact", "[slot-toggle]") {
    SlotToggleRepository repo(QLatin1String(keys::kMicPreferencesKey), makeSharedSettings());
    repo.put(SlotToggle{"sdl:1", true});
    repo.put(SlotToggle{"9", false});
    repo.put(SlotToggle{"sdl:1", false});
    repo.put(SlotToggle{"sdl:1", true});
    CHECK(repo.all().size() == 2);
    CHECK(repo.get("sdl:1")->enabled);

    repo.remove("9");
    CHECK(repo.all().size() == 1);
    CHECK(repo.get("sdl:1")->enabled);
    CHECK_FALSE(repo.get("9").has_value());
}

TEST_CASE("QSettingsJsonRows handles plain arrays, wrapped entries, and corrupt payloads",
          "[repository][json-rows]") {
    const auto settings = makeSharedSettings();
    const QJsonArray rows{QJsonObject{{"id", "a"}}};

    writeJsonArray(*settings, QStringLiteral("plain"), rows, /*wrapEntries=*/false);
    CHECK_FALSE(settings->value(QStringLiteral("plain")).toByteArray().contains('\n'));
    CHECK(readJsonArray(*settings, QStringLiteral("plain")) == rows);

    writeJsonArray(*settings, QStringLiteral("wrapped"), rows, /*wrapEntries=*/true);
    CHECK(settings->value(QStringLiteral("wrapped")).toByteArray().contains("\"entries\""));
    CHECK(readJsonArray(*settings, QStringLiteral("wrapped")) == rows);

    settings->setValue(QStringLiteral("bad"), QByteArrayLiteral("{broken"));
    CHECK(readJsonArray(*settings, QStringLiteral("bad")).isEmpty());

    settings->setValue(QStringLiteral("scalar"), QByteArrayLiteral("42"));
    CHECK(readJsonArray(*settings, QStringLiteral("scalar")).isEmpty());

    settings->setValue(QStringLiteral("obj"), QByteArrayLiteral("{\"other\":1}"));
    CHECK(readJsonArray(*settings, QStringLiteral("obj")).isEmpty());
}
