// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the 3-tier StreamQuickSettings stores (Global -> Per-PC -> Per-Game ->
// Live ephemeral overrides) and enforces strict compile-time Video vs Audio
// domain isolation via AudioVideoSettingsReducer.

#pragma once

#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantMap>

namespace dish::composer {

struct LiveSettingsApplyResult {
    dish::screen::ResolvedStreamSettings previous{};
    dish::screen::ResolvedStreamSettings resolved{};
    dish::screen::LiveApplyPath path = dish::screen::LiveApplyPath::None;
};

class AudioVideoSettingsController : public QObject {
    Q_OBJECT

  public:
    explicit AudioVideoSettingsController(QObject* parent = nullptr);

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

    QVariantMap globalSettings(const dish::screen::HostStreamCapabilities& defaultCaps) const;
    void saveGlobalSettings(const QVariantMap& values);
    void resetGlobalSettings();

    QVariantMap perPcSettings(const QString& pcId,
                              const dish::screen::HostStreamCapabilities& hostCaps) const;
    void savePerPcSettings(const QString& pcId, const QVariantMap& values);
    void resetPerPcSettings(const QString& pcId);

    QVariantMap perGameSettings(const QString& pcId, const QString& appId,
                                const dish::screen::HostStreamCapabilities& hostCaps) const;
    void savePerGameSettings(const QString& pcId, const QString& appId, const QVariantMap& values);
    void resetPerGameSettings(const QString& pcId, const QString& appId);

    QVariantMap liveSettings(const QString& pcId, const QString& appId,
                             const dish::screen::HostStreamCapabilities& hostCaps,
                             bool isMoonlight) const;

    LiveSettingsApplyResult applyLivePatch(const QString& pcId, const QString& appId,
                                           const QVariantMap& values,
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

    static dish::screen::StreamSettingsOverrides overridesFromVariantMap(const QVariantMap& values);
    static QVariantMap overridesToVariantMap(const dish::screen::StreamSettingsOverrides& o);
    static QVariantMap resolvedToVariantMap(const dish::screen::ResolvedStreamSettings& r);
    static void attachHostCapsToVariantMap(QVariantMap& out,
                                           const dish::screen::HostStreamCapabilities& c);

  private:
    source::GlobalStreamSettingsStore globalStore_;
    source::PerPcStreamSettingsStore perPcStore_;
    source::PerGameStreamSettingsStore perGameStore_;
    dish::screen::DisplayProbeInfo cachedDisplayProbe_{};
    dish::screen::StreamSettingsOverrides liveOverrides_{};
    dish::screen::ResolvedStreamSettings activeLiveResolved_{};
    bool hasActiveLiveResolved_ = false;
};

} // namespace dish::composer
