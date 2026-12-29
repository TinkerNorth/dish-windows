// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/SettingsViewModel.h"

#include "Input/GamepadNavBridge.h"
#include "UI/Theme.h"
#include "UI/licenses/LicenseManifest.h"
#include "composer/BackgroundCoordinator.h"
#include "qml/AppSettingsMaps.h"
#include "source/system/StartupRegistration.h"

#include <QGuiApplication>
#include <QStyleHints>

#include <utility>

namespace dish::qml {

SettingsViewModel::SettingsViewModel(SettingsViewModelPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)) {
    if (ports_.themeStore != nullptr) {
        themeSub_ = ports_.themeStore->state().subscribe(
            [this](const source::ThemeMode&) { emit themeModeChanged(); }, false);
    }
    if (ports_.crashStore != nullptr) {
        crashSub_ = ports_.crashStore->state().subscribe(
            [this](bool) { emit crashReportingChanged(); }, false);
    }
    if (ports_.backgroundStore != nullptr) {
        backgroundSub_ = ports_.backgroundStore->state().subscribe(
            [this](const source::BackgroundPreferences&) { emit runInBackgroundChanged(); }, false);
    }
    if (ports_.background != nullptr) {
        QObject::connect(ports_.background,
                         &composer::BackgroundCoordinator::trayAvailabilityChanged, this,
                         [this](bool) { emit trayAvailableChanged(); });
    }
    if (ports_.keepAwakeStore != nullptr) {
        keepAwakePrefsSub_ = ports_.keepAwakeStore->state().subscribe(
            [this](const reducer::KeepAwakePreferences&) { emit keepAwakePrefsChanged(); }, false);
    }
    if (ports_.gamepadNav != nullptr) {
        QObject::connect(ports_.gamepadNav, &input::GamepadNavBridge::layoutPreferenceChanged, this,
                         &SettingsViewModel::layoutPreferenceChanged);
    }
    if (ports_.uiPrefs != nullptr && !ports_.uiPrefs->deviceName().isEmpty() &&
        ports_.applyDeviceName) {
        ports_.applyDeviceName(ports_.uiPrefs->deviceName());
    }
    refreshStartWithWindows();

    if (auto* hints = QGuiApplication::styleHints()) {
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (ports_.themeStore == nullptr ||
                ports_.themeStore->mode() != source::ThemeMode::System) {
                return;
            }
            ui::setActiveAppearance(ui::detectSystemAppearance());
            if (themeAppliedSink_) {
                themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark);
            }
            emit themeModeChanged();
        });
    }
}

SettingsViewModel::~SettingsViewModel() {
    themeAppliedSink_ = {};
    themeSub_ = {};
    crashSub_ = {};
    backgroundSub_ = {};
    keepAwakePrefsSub_ = {};
}

int SettingsViewModel::themeMode() const {
    return ports_.themeStore != nullptr ? themeModeToInt(ports_.themeStore->mode()) : 2;
}

void SettingsViewModel::setThemeMode(int mode) {
    if (ports_.themeStore == nullptr) { return; }
    ports_.themeStore->setMode(themeModeFromInt(mode));
    if (themeAppliedSink_) { themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark); }
}

bool SettingsViewModel::crashReportingEnabled() const {
    return ports_.crashStore != nullptr && ports_.crashStore->enabled();
}

void SettingsViewModel::setCrashReportingEnabled(bool enabled) {
    if (ports_.crashStore != nullptr) { ports_.crashStore->setEnabled(enabled); }
}

bool SettingsViewModel::runInBackground() const {
    return ports_.backgroundStore != nullptr && ports_.backgroundStore->runInBackground();
}

void SettingsViewModel::setRunInBackground(bool enabled) {
    if (ports_.backgroundStore != nullptr) { ports_.backgroundStore->setRunInBackground(enabled); }
}

bool SettingsViewModel::trayAvailable() const {
    return ports_.background != nullptr && ports_.background->trayAvailable();
}

void SettingsViewModel::setStartWithWindows(bool enabled) {
    if (ports_.startupGateway != nullptr) { ports_.startupGateway->setEnabled(enabled); }
    refreshStartWithWindows();
}

void SettingsViewModel::refreshStartWithWindows() {
    bool nextEnabled = false;
    bool nextBlocked = false;
    if (ports_.startupGateway != nullptr) {
        const auto st = ports_.startupGateway->status();
        nextEnabled = st == source::StartupStatus::Enabled;
        nextBlocked = st == source::StartupStatus::BlockedByWindows;
    }
    if (nextEnabled == startWithWindows_ && nextBlocked == startWithWindowsBlocked_) { return; }
    startWithWindows_ = nextEnabled;
    startWithWindowsBlocked_ = nextBlocked;
    emit startWithWindowsChanged();
}

QString SettingsViewModel::deviceName() const {
    if (ports_.uiPrefs != nullptr) {
        const QString stored = ports_.uiPrefs->deviceName();
        if (!stored.isEmpty()) { return stored; }
    }
    return ports_.defaultDeviceName ? ports_.defaultDeviceName() : QString();
}

void SettingsViewModel::setDeviceName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed == deviceName()) { return; }
    if (ports_.uiPrefs != nullptr) { ports_.uiPrefs->setDeviceName(trimmed); }
    if (!trimmed.isEmpty() && ports_.applyDeviceName) { ports_.applyDeviceName(trimmed); }
    emit deviceNameChanged();
}

int SettingsViewModel::keepAwakeMode() const {
    return ports_.keepAwakeStore != nullptr ? keepAwakeModeToInt(ports_.keepAwakeStore->mode()) : 0;
}

void SettingsViewModel::setKeepAwakeMode(int mode) {
    if (ports_.keepAwakeStore != nullptr) {
        ports_.keepAwakeStore->setMode(keepAwakeModeFromInt(mode));
    }
}

int SettingsViewModel::keepAwakeTimeoutMinutes() const {
    return ports_.keepAwakeStore != nullptr ? ports_.keepAwakeStore->idleTimeoutMinutes() : 15;
}

void SettingsViewModel::setKeepAwakeTimeoutMinutes(int minutes) {
    if (ports_.keepAwakeStore != nullptr) { ports_.keepAwakeStore->setIdleTimeoutMinutes(minutes); }
}

bool SettingsViewModel::keepDisplayAwake() const {
    return ports_.keepAwakeStore != nullptr && ports_.keepAwakeStore->keepDisplayAwake();
}

void SettingsViewModel::setKeepDisplayAwake(bool enabled) {
    if (ports_.keepAwakeStore != nullptr) { ports_.keepAwakeStore->setKeepDisplayAwake(enabled); }
}

bool SettingsViewModel::playTelemetryHudEnabled() const {
    return ports_.uiPrefs != nullptr && ports_.uiPrefs->playTelemetryHudEnabled();
}

void SettingsViewModel::setPlayTelemetryHudEnabled(bool enabled) {
    setTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
}

QString SettingsViewModel::telemetryHudMode() const {
    return ports_.uiPrefs != nullptr ? ports_.uiPrefs->telemetryHudMode() : QStringLiteral("off");
}

void SettingsViewModel::setTelemetryHudMode(const QString& mode) {
    if (ports_.uiPrefs == nullptr) { return; }
    const QString prev = ports_.uiPrefs->telemetryHudMode();
    const bool prevEnabled = ports_.uiPrefs->playTelemetryHudEnabled();
    ports_.uiPrefs->setTelemetryHudMode(mode);
    if (ports_.uiPrefs->telemetryHudMode() != prev) { emit telemetryHudModeChanged(); }
    if (ports_.uiPrefs->playTelemetryHudEnabled() != prevEnabled) {
        emit playTelemetryHudEnabledChanged();
    }
    if (ports_.onTelemetryHudChanged) { ports_.onTelemetryHudChanged(); }
}

QString SettingsViewModel::clipboardSyncMode() const {
    return ports_.uiPrefs != nullptr ? ports_.uiPrefs->clipboardSyncMode() : QStringLiteral("off");
}

void SettingsViewModel::setClipboardSyncMode(const QString& mode) {
    if (ports_.uiPrefs == nullptr) { return; }
    const QString prev = ports_.uiPrefs->clipboardSyncMode();
    ports_.uiPrefs->setClipboardSyncMode(mode);
    if (ports_.uiPrefs->clipboardSyncMode() != prev) { emit clipboardSyncModeChanged(); }
}

void SettingsViewModel::setVirtualMouseSwapSticks(bool swapped) {
    if (virtualMouseSwapSticks_ == swapped) { return; }
    virtualMouseSwapSticks_ = swapped;
    if (ports_.onVirtualMouseSwapUpdated) { ports_.onVirtualMouseSwapUpdated(); }
    emit virtualMouseSwapSticksChanged();
}

QString SettingsViewModel::layoutPreference() const {
    return ports_.uiPrefs != nullptr ? ports_.uiPrefs->layoutPreference() : QStringLiteral("auto");
}

void SettingsViewModel::setLayoutPreference(const QString& pref) {
    if (ports_.uiPrefs == nullptr) { return; }
    const QString prev = ports_.uiPrefs->layoutPreference();
    ports_.uiPrefs->setLayoutPreference(pref);
    if (ports_.gamepadNav != nullptr) {
        ports_.gamepadNav->setLayoutPreference(ports_.uiPrefs->layoutPreference());
    }
    if (ports_.onLayoutPreferenceUpdated) { ports_.onLayoutPreferenceUpdated(); }
    if (ports_.uiPrefs->layoutPreference() != prev) { emit layoutPreferenceChanged(); }
}

QString SettingsViewModel::donateSponsorsUrl() const {
    return QStringLiteral("https://github.com/sponsors/TinkerNorth");
}

QString SettingsViewModel::donateKofiUrl() const {
    return QStringLiteral("https://ko-fi.com/tinkernorth");
}

QString SettingsViewModel::donateBmacUrl() const {
    return QStringLiteral("https://buymeacoffee.com/tinkernorth");
}

QVariantList SettingsViewModel::licenses() const {
    return licenseRows(ui::loadBundledLicenseManifest());
}

} // namespace dish::qml
