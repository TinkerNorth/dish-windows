// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cross-client hardening (X-15): corrupt or unreadable JSON in QSettings must
// never silently reset to empty and overwrite the stored blob on the next write,
// and in-memory StateSource caches must stay consistent with disk when writes
// are refused.

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "QSettingsFixture.h"
#include "repository/DeadzoneRepository.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/QSettingsJsonRows.h"
#include "repository/RememberedSatelliteRepository.h"
#include "repository/RememberedScreenGrantRepository.h"
#include "repository/SettingsKeys.h"
#include "repository/SlotToggleRepository.h"
#include "repository/TouchpadModeRepository.h"
#include "repository/TrackpadPickRepository.h"
#include "source/store/JoystickRemapStore.h"
#include "source/store/SlotToggleStore.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/TouchpadModeStore.h"
#include "source/store/TrackpadPickStore.h"
#include "source/store/UsbPathPreferenceStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QSettings>
#include <QString>

using namespace dish::repository;
using namespace dish::source;
using dish::test::makeSharedSettings;

namespace {

const QByteArray kCorruptBlob = QByteArrayLiteral("{corrupt_json_do_not_overwrite");

} // namespace

TEST_CASE("QSettingsJsonRows distinguishes Missing, Ok, and Corrupt states (X-15)",
          "[repository][json-rows][x15]") {
    const auto settings = makeSharedSettings();

    CHECK(loadJsonArray(*settings, QStringLiteral("absent")).status == JsonLoadStatus::Missing);
    CHECK(loadJsonObject(*settings, QStringLiteral("absent")).status == JsonLoadStatus::Missing);

    settings->setValue(QStringLiteral("bad_arr"), kCorruptBlob);
    CHECK(loadJsonArray(*settings, QStringLiteral("bad_arr")).isCorrupt());

    settings->setValue(QStringLiteral("wrong_obj"), QByteArrayLiteral("{\"other\":1}"));
    CHECK(loadJsonArray(*settings, QStringLiteral("wrong_obj")).isCorrupt());
    CHECK(loadJsonObject(*settings, QStringLiteral("wrong_obj")).status == JsonLoadStatus::Ok);

    settings->setValue(QStringLiteral("arr_as_obj"), QByteArrayLiteral("[1,2,3]"));
    CHECK(loadJsonArray(*settings, QStringLiteral("arr_as_obj")).status == JsonLoadStatus::Ok);
    CHECK(loadJsonObject(*settings, QStringLiteral("arr_as_obj")).isCorrupt());
}

TEST_CASE("Corrupt satellite and screen-grant repositories refuse destructive writes (X-15)",
          "[repository][x15]") {
    const auto settings = makeSharedSettings();
    const QString satKey = QLatin1String(keys::kSatelliteListKey);
    const QString grantKey = QLatin1String(keys::kScreenGrantsKey);
    settings->setValue(satKey, kCorruptBlob);
    settings->setValue(grantKey, kCorruptBlob);

    RememberedSatelliteRepository satRepo(settings);
    CHECK(satRepo.isCorrupt());
    CHECK(satRepo.all().empty());
    dish::models::RememberedWifi row;
    row.id = QStringLiteral("mid:pc1");
    row.ip = QStringLiteral("10.0.0.5");
    satRepo.put(row.id, row);
    satRepo.remove(row.id);
    CHECK(settings->value(satKey).toByteArray() == kCorruptBlob);
    CHECK(satRepo.all().empty());

    RememberedScreenGrantRepository grantRepo(settings);
    CHECK(grantRepo.isCorrupt());
    CHECK(grantRepo.all().empty());
    grantRepo.put(QStringLiteral("mid:pc1"),
                  dish::models::RememberedScreenGrant{QStringLiteral("mid:pc1"), true, {}});
    grantRepo.move(QStringLiteral("mid:pc1"), QStringLiteral("mid:pc2"));
    grantRepo.remove(QStringLiteral("mid:pc1"));
    CHECK(settings->value(grantKey).toByteArray() == kCorruptBlob);
}

TEST_CASE("Corrupt MoonlightHostRepository preserves hosts and bindings blobs on write (X-15)",
          "[repository][moonlight][x15]") {
    const auto settings = makeSharedSettings();
    const QString hostKey = QLatin1String(keys::kMoonlightHostListKey);
    const QString bindKey = QLatin1String(keys::kMoonlightBindingListKey);
    settings->setValue(hostKey, QString::fromUtf8(kCorruptBlob));
    settings->setValue(bindKey, QString::fromUtf8(kCorruptBlob));

    MoonlightHostRepository repo(settings);
    CHECK(repo.hostsCorrupt());
    CHECK(repo.bindingsCorrupt());
    CHECK(repo.hosts().isEmpty());
    CHECK(repo.bindings().isEmpty());

    dish::models::MoonlightHost host;
    host.ip = QStringLiteral("192.0.2.10");
    host.name = QStringLiteral("Desk");
    repo.rememberHost(host);
    repo.forgetHost(host.id());
    CHECK(settings->value(hostKey).toByteArray() == kCorruptBlob);

    dish::models::MoonlightBinding b;
    b.slotId = QStringLiteral("sdl:0");
    b.hostId = host.id();
    repo.dropPadNumbers();
    repo.rememberBinding(b);
    repo.forgetBinding(b.slotId);
    repo.forgetBindingsForHost(host.id());
    CHECK(settings->value(bindKey).toByteArray() == kCorruptBlob);
}

TEST_CASE("Corrupt JSON stores keep disk and in-memory StateSource consistent (X-15)",
          "[repository][store][x15]") {
    const auto settings = makeSharedSettings();

    // SlotToggleRepository + SlotToggleStore & QtSlotToggleStore
    const QString toggleKey = QLatin1String(keys::kMotionPreferencesKey);
    settings->setValue(toggleKey, kCorruptBlob);
    SlotToggleRepository toggleRepo(toggleKey, settings);
    SlotToggleStore toggleStore(&toggleRepo, /*defaultEnabled=*/true);
    QtSlotToggleStore qtToggleStore(&toggleRepo, /*defaultEnabled=*/true);
    toggleStore.setEnabled("sdl:0", false);
    qtToggleStore.setEnabled(QStringLiteral("sdl:1"), false);
    CHECK(settings->value(toggleKey).toByteArray() == kCorruptBlob);
    CHECK(toggleStore.isEnabled("sdl:0"));
    CHECK(qtToggleStore.isEnabled(QStringLiteral("sdl:1")));

    // TouchpadModeRepository + TouchpadModeStore
    const QString tpKey = QLatin1String(kTouchpadModeListKey);
    settings->setValue(tpKey, kCorruptBlob);
    TouchpadModeRepository tpRepo(settings);
    TouchpadModeStore tpStore(&tpRepo);
    tpStore.setMode("mid:pc1", "mouse");
    tpStore.clearMode("mid:pc1");
    CHECK(settings->value(tpKey).toByteArray() == kCorruptBlob);
    CHECK_FALSE(tpStore.modeFor("mid:pc1").has_value());

    // TrackpadPickRepository + TrackpadPickStore
    const QString pickKey = QLatin1String(kTrackpadPickListKey);
    settings->setValue(pickKey, kCorruptBlob);
    TrackpadPickRepository pickRepo(settings);
    TrackpadPickStore pickStore(&pickRepo);
    pickStore.setPick("sdl:0", "mouse");
    CHECK(settings->value(pickKey).toByteArray() == kCorruptBlob);
    CHECK_FALSE(pickStore.pickFor("sdl:0").has_value());

    // JoystickRemapRepository + JoystickRemapStore
    const QString remapKey = QLatin1String(JoystickRemapRepository::kRemapsKey);
    settings->setValue(remapKey, kCorruptBlob);
    JoystickRemapRepository remapRepo(settings);
    JoystickRemapStore remapStore(&remapRepo);
    dish::input::JoystickRemap r{};
    r.buttons[0] = 5;
    remapStore.setRemap(0x045E, 0x028E, r);
    CHECK(settings->value(remapKey).toByteArray() == kCorruptBlob);
    CHECK_FALSE(remapStore.remapFor(0x045E, 0x028E).has_value());

    // UsbPathPreferenceRepository + UsbPathPreferenceStore
    const QString pathKey = QLatin1String(UsbPathPreferenceRepository::kChoicesKey);
    settings->setValue(pathKey, kCorruptBlob);
    UsbPathPreferenceRepository pathRepo(settings);
    UsbPathPreferenceStore pathStore(&pathRepo);
    pathStore.setChoice(0x045E, 0x028E, dish::reducer::PathChoice::Direct);
    CHECK(settings->value(pathKey).toByteArray() == kCorruptBlob);
    CHECK_FALSE(pathStore.choiceFor(0x045E, 0x028E).has_value());

    // DeadzoneRepository
    const QString dzKey = QStringLiteral("deadzone:pad-1");
    settings->setValue(dzKey, kCorruptBlob);
    DeadzoneRepository dzRepo(settings);
    dzRepo.setDeadzones(QStringLiteral("pad-1"), {1200, 10});
    dzRepo.remove(QStringLiteral("pad-1"));
    CHECK(settings->value(dzKey).toByteArray() == kCorruptBlob);

    // StreamQuickSettingsStore family
    const QString globalKey = QLatin1String(GlobalStreamSettingsStore::kKey);
    const QString pcKey = QStringLiteral("stream_settings/pc/mid%3Apc1");
    const QString gameKey = QStringLiteral("stream_settings/game/mid%3Apc1/steam%3A10");
    const QString legacyKey = QStringLiteral("stream_quick_settings/mid:pc1");
    settings->setValue(globalKey, kCorruptBlob);
    settings->setValue(pcKey, kCorruptBlob);
    settings->setValue(gameKey, kCorruptBlob);
    settings->setValue(legacyKey, kCorruptBlob);

    dish::screen::StreamSettingsOverrides ov;
    ov.maxBitrateKbps = 40000;

    GlobalStreamSettingsStore globalStore(settings);
    globalStore.save(ov);
    CHECK(settings->value(globalKey).toByteArray() == kCorruptBlob);

    PerPcStreamSettingsStore perPcStore(settings);
    perPcStore.saveOverrides(QStringLiteral("mid:pc1"), ov);
    perPcStore.migratePcId(QStringLiteral("mid:pc1"), QStringLiteral("mid:pc2"));
    CHECK(settings->value(pcKey).toByteArray() == kCorruptBlob);

    PerGameStreamSettingsStore perGameStore(settings);
    perGameStore.saveOverrides(QStringLiteral("mid:pc1"), QStringLiteral("steam:10"), ov);
    CHECK(settings->value(gameKey).toByteArray() == kCorruptBlob);

    StreamQuickSettingsStore quickStore(settings);
    dish::screen::StreamQuickSettings qs{};
    qs.maxBitrateKbps = 35000;
    quickStore.saveSettings(QStringLiteral("mid:pc1"), qs);
    quickStore.migratePcId(QStringLiteral("mid:pc1"), QStringLiteral("mid:pc2"));
    CHECK(settings->value(legacyKey).toByteArray() == kCorruptBlob);
}

TEST_CASE("StreamSettings migratePcId preserves corrupt per-game and legacy destination blobs "
          "(X-15, B4)",
          "[x15][store][stream-settings]") {
    auto settings = makeSharedSettings();
    const QString fromPc = QStringLiteral("mid:old");
    const QString toPc = QStringLiteral("mid:new");
    const QString encFrom = QString::fromLatin1(QUrl::toPercentEncoding(fromPc));
    const QString encTo = QString::fromLatin1(QUrl::toPercentEncoding(toPc));

    // 1. PerGameStreamSettingsStore: mixed valid + corrupt source keys and corrupt dest key.
    PerGameStreamSettingsStore gameStore(settings);
    dish::screen::StreamSettingsOverrides validOv{};
    validOv.maxBitrateKbps = 45000;
    gameStore.saveOverrides(fromPc, QStringLiteral("appValid"), validOv);
    gameStore.saveOverrides(fromPc, QStringLiteral("appBlockedByDest"), validOv);

    const QString corruptSrcKey =
        QStringLiteral("stream_settings/game/%1/appCorruptSrc").arg(encFrom);
    const QString corruptDestKey =
        QStringLiteral("stream_settings/game/%1/appBlockedByDest").arg(encTo);
    settings->setValue(corruptSrcKey, kCorruptBlob);
    settings->setValue(corruptDestKey, kCorruptBlob);
    settings->sync();

    gameStore.migratePcId(fromPc, toPc);

    // Valid unblocked app migrated cleanly and was removed from fromPc.
    CHECK(gameStore.overridesFor(toPc, QStringLiteral("appValid")).maxBitrateKbps == 45000);
    CHECK_FALSE(gameStore.hasOverrides(fromPc, QStringLiteral("appValid")));
    // Corrupt source blob was NOT wiped by migratePcId.
    CHECK(settings->value(corruptSrcKey).toByteArray() == kCorruptBlob);
    // Corrupt destination blob was preserved AND valid source was NOT deleted when dest blocked.
    CHECK(settings->value(corruptDestKey).toByteArray() == kCorruptBlob);
    CHECK(gameStore.overridesFor(fromPc, QStringLiteral("appBlockedByDest")).maxBitrateKbps ==
          45000);

    // 2. PerPcStreamSettingsStore: corrupt toLegacy blocks migration without deleting valid source.
    PerPcStreamSettingsStore pcStore(settings);
    dish::screen::StreamSettingsOverrides pcOv{};
    pcOv.maxBitrateKbps = 55000;
    pcStore.saveOverrides(fromPc, pcOv);

    const QString corruptToLegacy = QStringLiteral("stream_quick_settings/%1").arg(toPc);
    settings->setValue(corruptToLegacy, kCorruptBlob);
    settings->sync();

    pcStore.migratePcId(fromPc, toPc);

    CHECK(settings->value(corruptToLegacy).toByteArray() == kCorruptBlob);
    CHECK(pcStore.overridesFor(fromPc).maxBitrateKbps == 55000);
}
