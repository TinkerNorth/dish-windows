// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// UiPreferenceStore — small persisted desktop UI-shell preferences (rail
// collapsed pin, optional UI scale multiplier, and custom device name),
// republished reactively so the shell re-renders on a flip.

#pragma once

#include "architecture/StateSource.h"

#include <QSettings>
#include <QString>

#include <algorithm>
#include <cmath>
#include <memory>

namespace dish::source {

// ==-comparable so distinct-until-changed suppresses no-op re-emits.
struct WindowGeometry {
    bool valid = false;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool maximized = false;

    bool operator==(const WindowGeometry&) const = default;
};

struct UiPreferences {
    bool railCollapsed = false;
    double uiScale = 1.0;
    QString deviceName;
    bool playTelemetryHudEnabled = false;
    QString telemetryHudMode = QStringLiteral("off");  // "off" | "compact" | "full"
    QString layoutPreference = QStringLiteral("auto"); // "auto" | "desktop" | "handheld"
    QString clipboardSyncMode = QStringLiteral("off"); // "off" | "manual" | "auto"
    WindowGeometry windowGeometry;
    WindowGeometry playWindowGeometry;

    bool operator==(const UiPreferences& o) const {
        return railCollapsed == o.railCollapsed && std::abs(uiScale - o.uiScale) < 0.001 &&
               deviceName == o.deviceName && playTelemetryHudEnabled == o.playTelemetryHudEnabled &&
               telemetryHudMode == o.telemetryHudMode && layoutPreference == o.layoutPreference &&
               clipboardSyncMode == o.clipboardSyncMode && windowGeometry == o.windowGeometry &&
               playWindowGeometry == o.playWindowGeometry;
    }
    bool operator!=(const UiPreferences& o) const { return !(*this == o); }
};

class UiPreferenceStore : public arch::StateSource<UiPreferences> {
  public:
    static constexpr const char* kKeyRailCollapsed = "ui_rail_collapsed";
    static constexpr const char* kKeyUiScale = "ui_scale";
    static constexpr const char* kKeyDeviceName = "device_name";
    static constexpr const char* kKeyPlayTelemetryHudEnabled = "play_telemetry_hud_enabled";
    static constexpr const char* kKeyTelemetryHudMode = "play_telemetry_hud_mode";
    static constexpr const char* kKeyLayoutPreference = "ui_layout_preference";
    static constexpr const char* kKeyClipboardSyncMode = "play_clipboard_sync_mode";
    static constexpr const char* kKeyWindowX = "ui_window_x";
    static constexpr const char* kKeyWindowY = "ui_window_y";
    static constexpr const char* kKeyWindowWidth = "ui_window_width";
    static constexpr const char* kKeyWindowHeight = "ui_window_height";
    static constexpr const char* kKeyWindowMaximized = "ui_window_maximized";
    static constexpr const char* kKeyPlayWindowX = "ui_play_window_x";
    static constexpr const char* kKeyPlayWindowY = "ui_play_window_y";
    static constexpr const char* kKeyPlayWindowWidth = "ui_play_window_width";
    static constexpr const char* kKeyPlayWindowHeight = "ui_play_window_height";
    static constexpr double kMinUiScale = 1.0;
    static constexpr double kMaxUiScale = 1.5;

    UiPreferenceStore() : UiPreferenceStore(std::make_unique<QSettings>()) {}

    explicit UiPreferenceStore(std::unique_ptr<QSettings> settings)
        : arch::StateSource<UiPreferences>(readInitial(*settings)), settings_(std::move(settings)) {
    }

    bool railCollapsed() const { return state().value().railCollapsed; }
    double uiScale() const { return state().value().uiScale; }
    QString deviceName() const { return state().value().deviceName; }
    bool playTelemetryHudEnabled() const { return state().value().playTelemetryHudEnabled; }
    QString telemetryHudMode() const { return state().value().telemetryHudMode; }
    QString layoutPreference() const { return state().value().layoutPreference; }
    QString clipboardSyncMode() const { return state().value().clipboardSyncMode; }
    WindowGeometry windowGeometry() const { return state().value().windowGeometry; }
    WindowGeometry playWindowGeometry() const { return state().value().playWindowGeometry; }

    void setRailCollapsed(bool collapsed) {
        UiPreferences next = state().value();
        if (next.railCollapsed == collapsed) { return; }
        next.railCollapsed = collapsed;
        settings_->setValue(QLatin1String(kKeyRailCollapsed), collapsed);
        settings_->sync();
        setState(next);
    }

    void setUiScale(double scale) {
        const double clamped = std::clamp(scale, kMinUiScale, kMaxUiScale);
        UiPreferences next = state().value();
        if (std::abs(next.uiScale - clamped) < 0.001) { return; }
        next.uiScale = clamped;
        settings_->setValue(QLatin1String(kKeyUiScale), clamped);
        settings_->sync();
        setState(next);
    }

    void setDeviceName(const QString& name) {
        const QString trimmed = name.trimmed();
        UiPreferences next = state().value();
        if (next.deviceName == trimmed) { return; }
        next.deviceName = trimmed;
        settings_->setValue(QLatin1String(kKeyDeviceName), trimmed);
        settings_->sync();
        setState(next);
    }

    void setPlayTelemetryHudEnabled(bool enabled) {
        setTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
    }

    void setTelemetryHudMode(const QString& mode) {
        const QString norm = (mode == QLatin1String("compact") || mode == QLatin1String("full"))
                                 ? mode
                                 : QStringLiteral("off");
        UiPreferences next = state().value();
        const bool enabled = norm != QLatin1String("off");
        if (next.telemetryHudMode == norm && next.playTelemetryHudEnabled == enabled) { return; }
        next.telemetryHudMode = norm;
        next.playTelemetryHudEnabled = enabled;
        settings_->setValue(QLatin1String(kKeyTelemetryHudMode), norm);
        settings_->setValue(QLatin1String(kKeyPlayTelemetryHudEnabled), enabled);
        settings_->sync();
        setState(next);
    }

    void setLayoutPreference(const QString& pref) {
        const QString norm = (pref == QLatin1String("desktop") || pref == QLatin1String("handheld"))
                                 ? pref
                                 : QStringLiteral("auto");
        UiPreferences next = state().value();
        if (next.layoutPreference == norm) { return; }
        next.layoutPreference = norm;
        settings_->setValue(QLatin1String(kKeyLayoutPreference), norm);
        settings_->sync();
        setState(next);
    }

    void setClipboardSyncMode(const QString& mode) {
        const QString norm = (mode == QLatin1String("manual") || mode == QLatin1String("auto"))
                                 ? mode
                                 : QStringLiteral("off");
        UiPreferences next = state().value();
        if (next.clipboardSyncMode == norm) { return; }
        next.clipboardSyncMode = norm;
        settings_->setValue(QLatin1String(kKeyClipboardSyncMode), norm);
        settings_->sync();
        setState(next);
    }

    void setWindowGeometry(const WindowGeometry& geometry) {
        if (!geometry.valid || geometry.width <= 0 || geometry.height <= 0) { return; }
        UiPreferences next = state().value();
        if (next.windowGeometry == geometry) { return; }
        next.windowGeometry = geometry;
        settings_->setValue(QLatin1String(kKeyWindowX), geometry.x);
        settings_->setValue(QLatin1String(kKeyWindowY), geometry.y);
        settings_->setValue(QLatin1String(kKeyWindowWidth), geometry.width);
        settings_->setValue(QLatin1String(kKeyWindowHeight), geometry.height);
        settings_->setValue(QLatin1String(kKeyWindowMaximized), geometry.maximized);
        settings_->sync();
        setState(next);
    }

    void setPlayWindowGeometry(const WindowGeometry& geometry) {
        if (!geometry.valid || geometry.width <= 0 || geometry.height <= 0) { return; }
        WindowGeometry normalized = geometry;
        normalized.maximized = false;
        UiPreferences next = state().value();
        if (next.playWindowGeometry == normalized) { return; }
        next.playWindowGeometry = normalized;
        settings_->setValue(QLatin1String(kKeyPlayWindowX), normalized.x);
        settings_->setValue(QLatin1String(kKeyPlayWindowY), normalized.y);
        settings_->setValue(QLatin1String(kKeyPlayWindowWidth), normalized.width);
        settings_->setValue(QLatin1String(kKeyPlayWindowHeight), normalized.height);
        settings_->sync();
        setState(next);
    }

  private:
    static UiPreferences readInitial(QSettings& settings) {
        UiPreferences initial;
        initial.railCollapsed = settings.value(QLatin1String(kKeyRailCollapsed), false).toBool();
        initial.uiScale = std::clamp(settings.value(QLatin1String(kKeyUiScale), 1.0).toDouble(),
                                     kMinUiScale, kMaxUiScale);
        initial.deviceName = settings.value(QLatin1String(kKeyDeviceName)).toString().trimmed();
        initial.playTelemetryHudEnabled =
            settings.value(QLatin1String(kKeyPlayTelemetryHudEnabled), false).toBool();
        const QString storedHud = settings.value(QLatin1String(kKeyTelemetryHudMode)).toString();
        if (storedHud == QLatin1String("compact") || storedHud == QLatin1String("full") ||
            storedHud == QLatin1String("off")) {
            initial.telemetryHudMode = storedHud;
            initial.playTelemetryHudEnabled = (storedHud != QLatin1String("off"));
        } else {
            initial.telemetryHudMode =
                initial.playTelemetryHudEnabled ? QStringLiteral("full") : QStringLiteral("off");
        }
        const QString storedLayout =
            settings.value(QLatin1String(kKeyLayoutPreference), QStringLiteral("auto")).toString();
        initial.layoutPreference =
            (storedLayout == QLatin1String("desktop") || storedLayout == QLatin1String("handheld"))
                ? storedLayout
                : QStringLiteral("auto");
        const QString storedClip =
            settings.value(QLatin1String(kKeyClipboardSyncMode), QStringLiteral("off")).toString();
        initial.clipboardSyncMode =
            (storedClip == QLatin1String("manual") || storedClip == QLatin1String("auto"))
                ? storedClip
                : QStringLiteral("off");
        const QVariant rawW = settings.value(QLatin1String(kKeyWindowWidth));
        const QVariant rawH = settings.value(QLatin1String(kKeyWindowHeight));
        if (rawW.isValid() && rawH.isValid()) {
            const int w = rawW.toInt();
            const int h = rawH.toInt();
            if (w > 0 && h > 0) {
                initial.windowGeometry.valid = true;
                initial.windowGeometry.x = settings.value(QLatin1String(kKeyWindowX), 0).toInt();
                initial.windowGeometry.y = settings.value(QLatin1String(kKeyWindowY), 0).toInt();
                initial.windowGeometry.width = w;
                initial.windowGeometry.height = h;
                initial.windowGeometry.maximized =
                    settings.value(QLatin1String(kKeyWindowMaximized), false).toBool();
            }
        }
        const QVariant rawPlayW = settings.value(QLatin1String(kKeyPlayWindowWidth));
        const QVariant rawPlayH = settings.value(QLatin1String(kKeyPlayWindowHeight));
        if (rawPlayW.isValid() && rawPlayH.isValid()) {
            const int w = rawPlayW.toInt();
            const int h = rawPlayH.toInt();
            if (w > 0 && h > 0) {
                initial.playWindowGeometry.valid = true;
                initial.playWindowGeometry.x =
                    settings.value(QLatin1String(kKeyPlayWindowX), 0).toInt();
                initial.playWindowGeometry.y =
                    settings.value(QLatin1String(kKeyPlayWindowY), 0).toInt();
                initial.playWindowGeometry.width = w;
                initial.playWindowGeometry.height = h;
                initial.playWindowGeometry.maximized = false;
            }
        }
        return initial;
    }

    std::unique_ptr<QSettings> settings_;
};

} // namespace dish::source
