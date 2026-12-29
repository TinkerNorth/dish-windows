// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.streamSettings`) over
// composer::AudioVideoSettingsController. Lives in dish_app_qml (no QtQml
// dependency); ForeignTypes.h exposes it to QML.

#pragma once

#include "core/screen/StreamQuickSettings.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

namespace dish::composer {
class AudioVideoSettingsController;
struct LiveSettingsApplyResult;
} // namespace dish::composer

namespace dish::net {
struct MoonlightStreamOptions;
} // namespace dish::net

namespace dish::qml {

struct StreamSettingsPorts {
    std::function<void*()> targetPlayWindow;
    std::function<bool(const QString&)> isMoonlightHost;
    std::function<dish::screen::HostStreamCapabilities(const QString&)> hostCapabilitiesFor;
    std::function<net::MoonlightStreamOptions(const QString&,
                                              const dish::screen::ResolvedStreamSettings&)>
        buildMoonlightStreamOptions;
    std::function<QString(const QString&)> activeAppIdForPc;
    std::function<bool()> playWindowOpen;
    std::function<bool(const QString&)> isMoonlightPlayActiveFor;
    std::function<QString()> moonlightPlayAppId;
    std::function<void(const QString&, const QString&, const net::MoonlightStreamOptions&)>
        reconfigureMoonlightMedia;
    std::function<void(const QString&, const dish::screen::ResolvedStreamSettings&,
                       dish::screen::LiveApplyPath)>
        applySatelliteLiveQuickSettings;
    std::function<void(const QString&, const QString&)> setSatelliteReconfigureNotice;
    std::function<void(const QString&)> setSessionInputMode;
    std::function<void()> notifyScreenStateChanged;
    std::function<void(const QString&)> notifyAppLibraryChanged;
};

class StreamSettingsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString autoDisplaySummary READ autoDisplaySummary NOTIFY displayProbeChanged)
    Q_PROPERTY(
        QVariantMap globalStreamSettings READ globalStreamSettings NOTIFY streamSettingsChanged)

  public:
    StreamSettingsViewModel(composer::AudioVideoSettingsController* controller,
                            StreamSettingsPorts ports, QObject* parent = nullptr);
    ~StreamSettingsViewModel() override = default;

    QString autoDisplaySummary() const;
    Q_INVOKABLE void refreshDisplayProbe();
    QVariantMap globalStreamSettings() const;
    Q_INVOKABLE void saveGlobalStreamSettings(const QVariantMap& values);
    Q_INVOKABLE void resetGlobalStreamSettings();
    Q_INVOKABLE QVariantMap perPcStreamSettings(const QString& pcId) const;
    Q_INVOKABLE void savePerPcStreamSettings(const QString& pcId, const QVariantMap& values);
    Q_INVOKABLE void resetPerPcStreamSettings(const QString& pcId);
    Q_INVOKABLE QVariantMap perGameStreamSettings(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void savePerGameStreamSettings(const QString& pcId, const QString& appId,
                                               const QVariantMap& values);
    Q_INVOKABLE void resetPerGameStreamSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE QVariantMap liveStreamSettings(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void applyLiveStreamSettings(const QString& pcId, const QString& appId,
                                             const QVariantMap& values);
    Q_INVOKABLE void resetLiveVideoSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE void resetLiveAudioSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveSettingsToGame(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveSettingsToPc(const QString& pcId);
    Q_INVOKABLE void promoteLiveVideoSettingsToGame(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveVideoSettingsToPc(const QString& pcId);
    Q_INVOKABLE void promoteLiveAudioSettingsToGame(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveAudioSettingsToPc(const QString& pcId);
    Q_INVOKABLE QVariantMap streamQuickSettings(const QString& pcId) const;
    Q_INVOKABLE void saveStreamQuickSettings(const QString& pcId, const QVariantMap& values);
    Q_INVOKABLE void resetStreamQuickSettings(const QString& pcId);

  signals:
    void displayProbeChanged();
    void streamSettingsChanged();
    void streamQuickSettingsChanged(const QString& pcId);

  private:
    dish::screen::HostStreamCapabilities hostCapsFor(const QString& pcId) const;
    void dispatchLiveSettingsResult(const QString& pcId, const QString& appId,
                                    const composer::LiveSettingsApplyResult& res);

    composer::AudioVideoSettingsController* controller_ = nullptr;
    StreamSettingsPorts ports_;
};

} // namespace dish::qml
