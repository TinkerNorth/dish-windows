// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.play`) for Play-surface window state, Satellite &
// Moonlight play lifecycle, cast destination, multi-stream v8 roster/display
// commands, desktop remote input, overlay stack (`App.play.overlay`), and the
// isolated 2 Hz telemetry leaf (`App.play.telemetry`).

#pragma once

#include "Models/MoonlightHost.h"
#include "Network/MoonlightHttpClient.h"
#include "Network/MoonlightManager.h"
#include "composer/ConnectionsComposer.h"
#include "composer/DesktopRemoteInputCoordinator.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/screen/SessionInputMode.h"
#include "core/screen/StreamQuickSettings.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayUiController.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace dish::composer {
class AppLibraryCoordinator;
class AudioVideoSettingsController;
class MediaPipelineSupervisor;
class MultiStreamController;
class ScreenSessionRegistry;
} // namespace dish::composer

namespace dish::net {
class MoonlightControlChannel;
class MoonlightSession;
class SatelliteClient;
class WifiConnection;
struct MoonlightStreamOptions;
} // namespace dish::net

namespace dish::source {
class UiPreferenceStore;
} // namespace dish::source

namespace dish::qml {

struct PlayViewModelPorts {
    composer::MultiStreamController* multiStream = nullptr;
    composer::ScreenSessionRegistry* screenRegistry = nullptr;
    composer::MediaPipelineSupervisor* mediaSupervisor = nullptr;
    composer::AudioVideoSettingsController* avSettings = nullptr;
    composer::AppLibraryCoordinator* library = nullptr;
    source::UiPreferenceStore* uiPrefs = nullptr;
    net::MoonlightManager* moonlight = nullptr;
    std::function<bool()> hasModelActiveScreenOrSound;
    std::function<std::vector<composer::ConnectionRow>()> satelliteRows;
    std::function<const net::WifiConnection*(const QString&)> wifiConnection;
    std::function<bool(const QString&)> hasPersistedSatellitePairing;
    std::function<std::shared_ptr<net::SatelliteClient>(const QString&)> satelliteClient;
    std::function<bool(const QString&)> isMoonlightHost;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
    std::function<int(const QString&)> hostBoundSlotCount;
    std::function<int(const QString&)> hostSlotCapacityFor;
    std::function<QString(const QString&)> macAddressForPc;
    std::function<bool(const QString&)> canWakePc;
    std::function<QString(const QString&)> wakePhaseForPc;
    std::function<QVariantList(const QString&)> allAppsForPc;
    std::function<void(const QString&, bool)> syncLibraryLiveStates;
    std::function<dish::screen::HostStreamCapabilities(const QString&)> hostCapabilitiesFor;
    std::function<net::MoonlightStreamOptions(const QString&,
                                              const dish::screen::ResolvedStreamSettings&)>
        buildMoonlightStreamOptions;
    std::function<void(const QString&)> releaseAutoBoundControllers;
    std::function<void()> undoAutoBoundControllers;
    std::function<void()> syncInputOwnership;
    std::function<void(const QString&, const QString&, const QString&, std::function<void()>)>
        postActionToast;
};

class PlayViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::PlayUiController* overlay READ overlay CONSTANT)
    Q_PROPERTY(dish::qml::PlayTelemetryModel* telemetry READ telemetry CONSTANT)
    Q_PROPERTY(bool playWindowOpen READ playWindowOpen NOTIFY screenStateChanged)
    Q_PROPERTY(QVariantMap playWindowState READ playWindowState NOTIFY screenStateChanged)
    Q_PROPERTY(bool hasActiveScreenOrSound READ hasActiveScreenOrSound NOTIFY screenStateChanged)
    Q_PROPERTY(QString sessionInputMode READ sessionInputMode NOTIFY sessionInputModeChanged)
    Q_PROPERTY(
        bool pointerLocked READ pointerLocked WRITE setPointerLocked NOTIFY pointerLockedChanged)
    Q_PROPERTY(bool playChromeInteractive READ playChromeInteractive WRITE setPlayChromeInteractive
                   NOTIFY playChromeInteractiveChanged)

  public:
    explicit PlayViewModel(PlayViewModelPorts ports, QObject* parent = nullptr);
    ~PlayViewModel() override;

    PlayUiController* overlay() { return &overlay_; }
    PlayTelemetryModel* telemetry() { return &telemetry_; }

    bool playWindowOpen() const;
    QVariantMap playWindowState() const;
    bool hasActiveScreenOrSound() const;
    QString sessionInputMode() const;
    void setSessionInputMode(const QString& mode);
    bool pointerLocked() const { return pointerLocked_; }
    void setPointerLocked(bool locked);
    bool playChromeInteractive() const noexcept { return playChromeInteractive_; }
    void setPlayChromeInteractive(bool interactive);

    bool isMoonlightPlayActiveFor(const QString& pcId) const {
        return moonlightPlayOpen_ && moonlightPlayHostId_ == pcId;
    }
    QString moonlightPlayAppId() const { return moonlightPlayAppId_; }
    void setMoonlightSwitchingSettings(bool switching) { moonlightSwitchingSettings_ = switching; }
    void forgetDestination(const QString& pcId) { playDestinations_.remove(pcId); }
    QString activeAppIdForPc(const QString& pcId) const;
    QString activeFramePacingMode() const;
    void notifyScreenStateChanged() { emit screenStateChanged(); }
    void notifyNonLatencyChanged() { emit screenStateChanged(); }

    Q_INVOKABLE void toggleSessionInputMode();
    Q_INVOKABLE QVariantList playCards() const;
    Q_INVOKABLE QVariantMap pcScreenDetail(const QString& pcId) const;
    Q_INVOKABLE void playScreenApp(const QString& pcId, const QString& appId);
    Q_INVOKABLE void showScreenHere(const QString& pcId);
    Q_INVOKABLE void showScreenOnCast(const QString& pcId, const QString& targetId);
    Q_INVOKABLE void stopScreenPicture(const QString& pcId);
    Q_INVOKABLE void closePlayWindow();
    Q_INVOKABLE void setScreenSoundHere(const QString& pcId, bool on);
    Q_INVOKABLE void setScreenSoundWithScreen(const QString& pcId);
    Q_INVOKABLE void setScreenSoundOff(const QString& pcId);
    Q_INVOKABLE void setScreenSoundLocalMuted(const QString& pcId, bool muted);
    Q_INVOKABLE void closeScreenApp(const QString& pcId, const QString& appId, bool force = false);
    Q_INVOKABLE void dismissStillRunningBanner(const QString& pcId);
    Q_INVOKABLE void cancelPendingScreenPlay(const QString& pcId = QString());
    Q_INVOKABLE void setScreenTargetPickerOpen(const QString& pcId, bool open);
    Q_INVOKABLE void setPlayWindowState(bool visible, bool minimized);
    Q_INVOKABLE QVariantMap playDestinationFor(const QString& pcId) const;
    Q_INVOKABLE void setPlayDestination(const QString& pcId, const QString& kind,
                                        const QString& targetId = QString(),
                                        const QString& label = QString());
    Q_INVOKABLE QVariantList dedupedCastTargetsFor(const QString& pcId) const;
    Q_INVOKABLE void setTvOverlayMode(const QString& pcId, const QString& mode);
    Q_INVOKABLE void moveScreenToDestination(const QString& pcId, const QString& kind,
                                             const QString& targetId = QString());
    Q_INVOKABLE QVariantMap multiStreamInfoFor(const QString& pcId) const;
    Q_INVOKABLE QVariantMap requestPlayOrJoin(const QString& pcId,
                                              const QString& appId = QString());
    Q_INVOKABLE void refreshDisplays(const QString& pcId);
    Q_INVOKABLE void refreshRoster(const QString& pcId);
    Q_INVOKABLE void joinSharedStream(const QString& pcId,
                                      const QString& targetStreamId = QString(),
                                      const QString& appId = QString());
    Q_INVOKABLE void startVirtualDisplayStream(const QString& pcId,
                                               const QString& appId = QString());
    Q_INVOKABLE void startPhysicalDisplayStream(const QString& pcId, const QString& displayId,
                                                const QString& appId = QString());
    Q_INVOKABLE void takeoverStreamAdmin(const QString& pcId, const QString& appId = QString());
    Q_INVOKABLE void leaveOwnStream(const QString& pcId);
    Q_INVOKABLE void setScreenAudioRouteV8(const QString& pcId, const QString& v8Route,
                                           const QString& audioSource = QString());
    Q_INVOKABLE void setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                          const QString& inputPolicy);
    Q_INVOKABLE void setRosterPanicMute(const QString& pcId, bool paused);
    Q_INVOKABLE void removeViewerFromStream(const QString& pcId, const QString& streamId);
    Q_INVOKABLE void sendSpecialKey(const QString& token);
    Q_INVOKABLE void sendVirtualKeyboardText(const QString& text);
    Q_INVOKABLE void sendDesktopPointerAbs(double normX, double normY, int buttons, int wheelV,
                                           int wheelH, bool hasMove, bool hasButtons,
                                           bool hasScroll);
    Q_INVOKABLE void syncClipboardNow();
    Q_INVOKABLE QString resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                                bool isFullScreen) const;

  signals:
    void screenStateChanged();
    void sessionInputModeChanged();
    void pointerLockedChanged();
    void playChromeInteractiveChanged();
    void playDestinationChanged(const QString& pcId);
    void raisePlayWindowRequested();
    void virtualKeyboardToggleRequested();
    void releaseDesktopInputRequested();
    void multiStreamError(const QString& pcId, const QString& code, const QString& message,
                          const QString& fallbackAttachDisplayId);

  private:
    bool isMoonlight(const QString& pcId) const;
    void endMoonlightPlaySession(bool disconnectHost, bool clearLiveAv);
    dish::screen::ResolvedStreamSettings
    resolveStreamSettingsFor(const QString& pcId, const QString& appId,
                             const dish::screen::DisplayProbeInfo& display,
                             bool includeLiveOverrides) const;

    struct PlayDestinationChoice {
        QString kind = QStringLiteral("this_device");
        QString targetId;
        QString label;
    };

    PlayViewModelPorts ports_;
    PlayUiController overlay_;
    PlayTelemetryModel telemetry_;
    composer::DesktopRemoteInputCoordinator remoteInput_;
    bool moonlightSwitchingSettings_ = false;
    dish::screen::SessionInputMode sessionInputMode_ = dish::screen::SessionInputMode::Game;
    bool pointerLocked_ = false;
    bool moonlightPlayOpen_ = false;
    QString moonlightPlayHostId_;
    QString moonlightPlayAppId_;
    QString moonlightPlayAppName_;
    bool moonlightSoundMuted_ = false;
    bool playChromeInteractive_ = false;
    QHash<QString, PlayDestinationChoice> playDestinations_;
};

} // namespace dish::qml
