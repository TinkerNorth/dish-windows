// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/AudioVideoSettingsController.h"
#include "qml/StreamSettingsMaps.h"

#include <catch2/catch_test_macros.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <memory>

using dish::composer::AudioVideoSettingsController;
using dish::screen::DisplayProbeInfo;
using dish::screen::HostStreamCapabilities;
using dish::screen::LiveApplyPath;
using dish::screen::StreamSettingsOverrides;
using dish::source::GlobalStreamSettingsStore;
using dish::source::PerGameStreamSettingsStore;
using dish::source::PerPcStreamSettingsStore;

TEST_CASE("AudioVideoSettingsController enforces 3-tier cascade, video/audio domain isolation, "
          "promotion, and QML map projection",
          "[composer][settings][d103]") {
    dish::test::ensureApp();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto makeIni = [&](const char* name) {
        return std::make_shared<QSettings>(dir.filePath(QString::fromLatin1(name)),
                                           QSettings::IniFormat);
    };

    DisplayProbeInfo fakeDisplay{3440, 1440, 14400, 144, true, true, 6};
    AudioVideoSettingsController ctrl(GlobalStreamSettingsStore(makeIni("global.ini")),
                                      PerPcStreamSettingsStore(makeIni("perpc.ini")),
                                      PerGameStreamSettingsStore(makeIni("pergame.ini")),
                                      [&](void*) { return fakeDisplay; });

    HostStreamCapabilities hostCaps{};
    hostCaps.supportsHdr = true;
    hostCaps.supportsChroma444 = true;
    hostCaps.supportsAv1 = true;
    hostCaps.maxAudioChannels = 8;

    // 1. Display probe refresh detects change.
    CHECK(ctrl.autoDisplaySummary().contains(QStringLiteral("3440")));
    CHECK_FALSE(ctrl.refreshDisplayProbe(nullptr));
    fakeDisplay.refreshHz = 240;
    fakeDisplay.refreshRateX100 = 24000;
    CHECK(ctrl.refreshDisplayProbe(nullptr));

    // 2. Save global, per-PC, and per-game overrides -> check cascade and promotion.
    StreamSettingsOverrides globalOv;
    globalOv.pacingMode = "balanced";
    ctrl.saveGlobalSettings(globalOv);

    StreamSettingsOverrides pcOv;
    pcOv.codec = "av1";
    ctrl.savePerPcSettings(QStringLiteral("pc-1"), pcOv);

    StreamSettingsOverrides gameOv;
    gameOv.refreshRateHz = 120;
    ctrl.savePerGameSettings(QStringLiteral("pc-1"), QStringLiteral("game-a"), gameOv);
    CHECK(ctrl.customizedAppIdsForPc(QStringLiteral("pc-1")).contains(QStringLiteral("game-a")));

    const auto gameSnap =
        ctrl.perGameSettings(QStringLiteral("pc-1"), QStringLiteral("game-a"), hostCaps);
    CHECK(gameSnap.resolved.pacingMode == "balanced");
    CHECK(gameSnap.resolved.codec == "av1");
    CHECK(gameSnap.resolved.effectiveFps == 120);
    CHECK(gameSnap.hasVideoOverrides);
    CHECK_FALSE(gameSnap.hasAudioOverrides);

    // 3. Apply live patch with both video & audio overrides; reset ONLY video -> audio survives!
    StreamSettingsOverrides livePatch;
    livePatch.resolution = "1080p";
    livePatch.audioChannels = 2;
    const auto applied = ctrl.applyLivePatch(QStringLiteral("pc-1"), QStringLiteral("game-a"),
                                             livePatch, false, fakeDisplay, hostCaps);
    CHECK(applied.resolved.effectiveWidth == 1920);
    CHECK(applied.resolved.effectiveAudioChannels == 2);
    CHECK(applied.path != LiveApplyPath::None);

    const auto afterVidReset = ctrl.resetLiveVideoSettings(
        QStringLiteral("pc-1"), QStringLiteral("game-a"), fakeDisplay, hostCaps);
    CHECK(afterVidReset.resolved.effectiveWidth == 3440);
    CHECK(afterVidReset.resolved.effectiveAudioChannels == 2);

    // Promote ONLY live audio to per-PC -> clears live audio, persists on per-PC!
    CHECK(ctrl.promoteLiveAudioToPc(QStringLiteral("pc-1")));
    const auto liveAfterPromote =
        ctrl.liveSettings(QStringLiteral("pc-1"), QStringLiteral("game-a"), hostCaps, false);
    CHECK_FALSE(liveAfterPromote.hasAudioOverrides);
    const auto pcAfterPromote = ctrl.perPcSettings(QStringLiteral("pc-1"), hostCaps);
    CHECK(pcAfterPromote.hasAudioOverrides);
    CHECK(pcAfterPromote.resolved.effectiveAudioChannels == 2);

    // 4. QML projection round-trips cleanly via StreamSettingsMaps (zero QVariant in composer).
    const QVariantMap vmMap = dish::qml::perPcSettingsToVariantMap(pcAfterPromote);
    CHECK(vmMap.value(QStringLiteral("codec")).toString() == QStringLiteral("av1"));
    CHECK(vmMap.value(QStringLiteral("effectiveAudioChannels")).toInt() == 2);
    const auto parsedBack = dish::qml::overridesFromVariantMap(vmMap);
    CHECK(parsedBack.codec == std::optional<std::string>("av1"));

    // 5. migratePcId moves per-PC and per-Game stores cleanly.
    ctrl.migratePcId(QStringLiteral("pc-1"), QStringLiteral("pc-renamed"));
    CHECK(ctrl.customizedAppIdsForPc(QStringLiteral("pc-renamed"))
              .contains(QStringLiteral("game-a")));
}
