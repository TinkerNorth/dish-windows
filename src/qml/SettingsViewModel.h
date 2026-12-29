// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.settings`) for appearance, startup, background/tray,
// keep-awake, HUD/clipboard/layout preferences, device name, donate URLs, and
// bundled third-party licenses. Lives in dish_app_qml (no QtQml dependency).

#pragma once

#include "architecture/Observable.h"
#include "core/reducer/KeepAwake.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/KeepAwakePreferenceStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/UiPreferenceStore.h"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <functional>

namespace dish::composer {
class BackgroundCoordinator;
} // namespace dish::composer

namespace dish::input {
class GamepadNavBridge;
} // namespace dish::input

namespace dish::source {
class StartupGateway;
} // namespace dish::source

namespace dish::qml {

struct SettingsViewModelPorts {
    source::ThemePreferenceStore* themeStore = nullptr;
    source::CrashReportingStore* crashStore = nullptr;
    source::BackgroundPreferenceStore* backgroundStore = nullptr;
    composer::BackgroundCoordinator* background = nullptr;
    source::StartupGateway* startupGateway = nullptr;
    source::KeepAwakePreferenceStore* keepAwakeStore = nullptr;
    source::UiPreferenceStore* uiPrefs = nullptr;
    input::GamepadNavBridge* gamepadNav = nullptr;
    std::function<QString()> defaultDeviceName;
    std::function<void(const QString&)> applyDeviceName;
    std::function<void()> onLayoutPreferenceUpdated;
    std::function<void()> onVirtualMouseSwapUpdated;
    std::function<void()> onTelemetryHudChanged;
};

class SettingsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool crashReportingEnabled READ crashReportingEnabled WRITE setCrashReportingEnabled
                   NOTIFY crashReportingChanged)
    Q_PROPERTY(bool runInBackground READ runInBackground WRITE setRunInBackground NOTIFY
                   runInBackgroundChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool startWithWindows READ startWithWindows WRITE setStartWithWindows NOTIFY
                   startWithWindowsChanged)
    Q_PROPERTY(
        bool startWithWindowsBlocked READ startWithWindowsBlocked NOTIFY startWithWindowsChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(
        int keepAwakeMode READ keepAwakeMode WRITE setKeepAwakeMode NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(int keepAwakeTimeoutMinutes READ keepAwakeTimeoutMinutes WRITE
                   setKeepAwakeTimeoutMinutes NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(bool keepDisplayAwake READ keepDisplayAwake WRITE setKeepDisplayAwake NOTIFY
                   keepAwakePrefsChanged)
    Q_PROPERTY(bool playTelemetryHudEnabled READ playTelemetryHudEnabled WRITE
                   setPlayTelemetryHudEnabled NOTIFY playTelemetryHudEnabledChanged)
    Q_PROPERTY(QString telemetryHudMode READ telemetryHudMode WRITE setTelemetryHudMode NOTIFY
                   telemetryHudModeChanged)
    Q_PROPERTY(QString clipboardSyncMode READ clipboardSyncMode WRITE setClipboardSyncMode NOTIFY
                   clipboardSyncModeChanged)
    Q_PROPERTY(bool virtualMouseSwapSticks READ virtualMouseSwapSticks WRITE
                   setVirtualMouseSwapSticks NOTIFY virtualMouseSwapSticksChanged)
    Q_PROPERTY(QString layoutPreference READ layoutPreference WRITE setLayoutPreference NOTIFY
                   layoutPreferenceChanged)
    Q_PROPERTY(QString donateSponsorsUrl READ donateSponsorsUrl CONSTANT)
    Q_PROPERTY(QString donateKofiUrl READ donateKofiUrl CONSTANT)
    Q_PROPERTY(QString donateBmacUrl READ donateBmacUrl CONSTANT)

  public:
    using ThemeAppliedSink = std::function<void(bool dark)>;

    explicit SettingsViewModel(SettingsViewModelPorts ports, QObject* parent = nullptr);
    ~SettingsViewModel() override;

    void setThemeAppliedSink(ThemeAppliedSink sink) { themeAppliedSink_ = std::move(sink); }

    int themeMode() const;
    Q_INVOKABLE void setThemeMode(int mode);
    bool crashReportingEnabled() const;
    Q_INVOKABLE void setCrashReportingEnabled(bool enabled);
    bool runInBackground() const;
    Q_INVOKABLE void setRunInBackground(bool enabled);
    bool trayAvailable() const;
    bool startWithWindows() const { return startWithWindows_; }
    bool startWithWindowsBlocked() const { return startWithWindowsBlocked_; }
    Q_INVOKABLE void setStartWithWindows(bool enabled);
    Q_INVOKABLE void refreshStartWithWindows();
    QString deviceName() const;
    Q_INVOKABLE void setDeviceName(const QString& name);
    int keepAwakeMode() const;
    Q_INVOKABLE void setKeepAwakeMode(int mode);
    int keepAwakeTimeoutMinutes() const;
    Q_INVOKABLE void setKeepAwakeTimeoutMinutes(int minutes);
    bool keepDisplayAwake() const;
    Q_INVOKABLE void setKeepDisplayAwake(bool enabled);
    bool playTelemetryHudEnabled() const;
    Q_INVOKABLE void setPlayTelemetryHudEnabled(bool enabled);
    QString telemetryHudMode() const;
    Q_INVOKABLE void setTelemetryHudMode(const QString& mode);
    QString clipboardSyncMode() const;
    Q_INVOKABLE void setClipboardSyncMode(const QString& mode);
    bool virtualMouseSwapSticks() const noexcept { return virtualMouseSwapSticks_; }
    Q_INVOKABLE void setVirtualMouseSwapSticks(bool swapped);
    QString layoutPreference() const;
    Q_INVOKABLE void setLayoutPreference(const QString& pref);
    QString donateSponsorsUrl() const;
    QString donateKofiUrl() const;
    QString donateBmacUrl() const;
    Q_INVOKABLE QVariantList licenses() const;

  signals:
    void themeModeChanged();
    void crashReportingChanged();
    void runInBackgroundChanged();
    void trayAvailableChanged();
    void startWithWindowsChanged();
    void deviceNameChanged();
    void keepAwakePrefsChanged();
    void playTelemetryHudEnabledChanged();
    void telemetryHudModeChanged();
    void clipboardSyncModeChanged();
    void virtualMouseSwapSticksChanged();
    void layoutPreferenceChanged();

  private:
    SettingsViewModelPorts ports_;
    ThemeAppliedSink themeAppliedSink_;
    bool startWithWindows_ = false;
    bool startWithWindowsBlocked_ = false;
    bool virtualMouseSwapSticks_ = false;

    arch::Observable<source::ThemeMode>::Subscription themeSub_;
    arch::Observable<bool>::Subscription crashSub_;
    arch::Observable<source::BackgroundPreferences>::Subscription backgroundSub_;
    arch::Observable<reducer::KeepAwakePreferences>::Subscription keepAwakePrefsSub_;
};

} // namespace dish::qml
