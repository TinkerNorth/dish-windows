// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the 3-tier StreamQuickSettings stores (Global -> Per-PC -> Per-Game ->
// Live ephemeral overrides) and enforces strict compile-time Video vs Audio
// domain isolation via AudioVideoSettingsReducer. Purely typed: zero QVariant*.

#pragma once

#include "composer/MultiStreamTypes.h"
#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

namespace dish::composer {

struct LiveSettingsApplyResult {
    dish::screen::ResolvedStreamSettings previous{};
    dish::screen::ResolvedStreamSettings resolved{};
    dish::screen::LiveApplyPath path = dish::screen::LiveApplyPath::None;
};

class AudioVideoSettingsController : public QObject {
    Q_OBJECT

  public:
    using DisplayProbeFn = std::function<dish::screen::DisplayProbeInfo(void* hwnd)>;

    explicit AudioVideoSettingsController(QObject* parent = nullptr);
    AudioVideoSettingsController(source::GlobalStreamSettingsStore globalStore,
                                 source::PerPcStreamSettingsStore perPcStore,
                                 source::PerGameStreamSettingsStore perGameStore,
                                 DisplayProbeFn displayProbe, QObject* parent = nullptr);

    const dish::screen::DisplayProbeInfo& cachedDisplayProbe() const noexcept {
        return cachedDisplayProbe_;
    }
    bool refreshDisplayProbe(void* hwnd);
    void setCachedDisplayProbe(const dish::screen::DisplayProbeInfo& probe) noexcept {
        cachedDisplayProbe_ = probe;
    }
    QString autoDisplaySummary() const;

    dish::screen::ResolvedStreamSettings resolveFor(
        const QString& pcId, const QString& appId, const dish::screen::DisplayProbeInfo& display,
        const dish::screen::HostStreamCapabilities& hostCaps, bool includeLiveOverrides) const;

    void beginSessionWithResolved(const dish::screen::ResolvedStreamSettings& resolved);
    void clearLiveSession();

    StreamSettingsTierSnapshot
    globalSettings(const dish::screen::HostStreamCapabilities& defaultCaps) const;
    void saveGlobalSettings(dish::screen::StreamSettingsOverrides overrides);
    void resetGlobalSettings();

    StreamSettingsTierSnapshot
    perPcSettings(const QString& pcId, const dish::screen::HostStreamCapabilities& hostCaps) const;
    void savePerPcSettings(const QString& pcId,
                           const dish::screen::StreamSettingsOverrides& overrides);
    void resetPerPcSettings(const QString& pcId);

    StreamSettingsTierSnapshot
    perGameSettings(const QString& pcId, const QString& appId,
                    const dish::screen::HostStreamCapabilities& hostCaps) const;
    void savePerGameSettings(const QString& pcId, const QString& appId,
                             const dish::screen::StreamSettingsOverrides& overrides);
    void resetPerGameSettings(const QString& pcId, const QString& appId);

    StreamSettingsTierSnapshot liveSettings(const QString& pcId, const QString& appId,
                                            const dish::screen::HostStreamCapabilities& hostCaps,
                                            bool isMoonlight) const;

    LiveSettingsApplyResult applyLivePatch(const QString& pcId, const QString& appId,
                                           const dish::screen::StreamSettingsOverrides& patch,
                                           bool clearAllWhenEmpty,
                                           const dish::screen::DisplayProbeInfo& display,
                                           const dish::screen::HostStreamCapabilities& hostCaps);

    LiveSettingsApplyResult
    resetLiveVideoSettings(const QString& pcId, const QString& appId,
                           const dish::screen::DisplayProbeInfo& display,
                           const dish::screen::HostStreamCapabilities& hostCaps);

    LiveSettingsApplyResult
    resetLiveAudioSettings(const QString& pcId, const QString& appId,
                           const dish::screen::DisplayProbeInfo& display,
                           const dish::screen::HostStreamCapabilities& hostCaps);

    bool promoteLiveAllToGame(const QString& pcId, const QString& appId);
    bool promoteLiveAllToPc(const QString& pcId);
    bool promoteLiveVideoToGame(const QString& pcId, const QString& appId);
    bool promoteLiveVideoToPc(const QString& pcId);
    bool promoteLiveAudioToGame(const QString& pcId, const QString& appId);
    bool promoteLiveAudioToPc(const QString& pcId);

    QSet<QString> customizedAppIdsForPc(const QString& pcId) const {
        return perGameStore_.customizedAppIdsForPc(pcId);
    }
    void migratePcId(const QString& oldPcId, const QString& newPcId) {
        perPcStore_.migratePcId(oldPcId, newPcId);
        perGameStore_.migratePcId(oldPcId, newPcId);
    }
    void forgetPc(const QString& pcId) {
        perPcStore_.resetOverrides(pcId);
        perGameStore_.clearAllForPc(pcId);
    }

  private:
    source::GlobalStreamSettingsStore globalStore_;
    source::PerPcStreamSettingsStore perPcStore_;
    source::PerGameStreamSettingsStore perGameStore_;
    DisplayProbeFn displayProbe_;
    dish::screen::DisplayProbeInfo cachedDisplayProbe_{};
    dish::screen::StreamSettingsOverrides liveOverrides_{};
    dish::screen::ResolvedStreamSettings activeLiveResolved_{};
    bool hasActiveLiveResolved_ = false;
};

} // namespace dish::composer
