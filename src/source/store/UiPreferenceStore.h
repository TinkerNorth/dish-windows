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
struct UiPreferences {
    bool railCollapsed = false;
    double uiScale = 1.0;
    QString deviceName;

    bool operator==(const UiPreferences& o) const {
        return railCollapsed == o.railCollapsed && std::abs(uiScale - o.uiScale) < 0.001 &&
               deviceName == o.deviceName;
    }
    bool operator!=(const UiPreferences& o) const { return !(*this == o); }
};

class UiPreferenceStore : public arch::StateSource<UiPreferences> {
  public:
    static constexpr const char* kKeyRailCollapsed = "ui_rail_collapsed";
    static constexpr const char* kKeyUiScale = "ui_scale";
    static constexpr const char* kKeyDeviceName = "device_name";
    static constexpr double kMinUiScale = 1.0;
    static constexpr double kMaxUiScale = 1.5;

    UiPreferenceStore() : UiPreferenceStore(std::make_unique<QSettings>()) {}

    explicit UiPreferenceStore(std::unique_ptr<QSettings> settings)
        : arch::StateSource<UiPreferences>(readInitial(*settings)), settings_(std::move(settings)) {
    }

    bool railCollapsed() const { return state().value().railCollapsed; }
    double uiScale() const { return state().value().uiScale; }
    QString deviceName() const { return state().value().deviceName; }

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

  private:
    static UiPreferences readInitial(QSettings& settings) {
        UiPreferences initial;
        initial.railCollapsed = settings.value(QLatin1String(kKeyRailCollapsed), false).toBool();
        initial.uiScale = std::clamp(settings.value(QLatin1String(kKeyUiScale), 1.0).toDouble(),
                                     kMinUiScale, kMaxUiScale);
        initial.deviceName = settings.value(QLatin1String(kKeyDeviceName)).toString().trimmed();
        return initial;
    }

    std::unique_ptr<QSettings> settings_;
};

} // namespace dish::source
