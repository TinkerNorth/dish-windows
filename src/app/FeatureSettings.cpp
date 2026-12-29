// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/FeatureSettings.h"

#include <QCoreApplication>
#include <QVariant>

#include <cstdint>
#include <optional>

namespace dish {

namespace {

// Persisted verbatim, and shared with the other Dish clients: do not rename.
constexpr const char* kLightbarModeKey = "feature_lightbar_mode";
constexpr const char* kMotionForwardingKey = "feature_motion_enabled";
constexpr const char* kRumbleForwardingKey = "feature_rumble_enabled";
constexpr const char* kTouchpadForwardingKey = "feature_touchpad_enabled";
constexpr const char* kPumpSpinKey = "input/pumpSpin";
constexpr const char* kPumpPeriodUsKey = "input/pumpPeriodUs";
constexpr const char* kLightbarFollowGame = "followGame";
constexpr const char* kLightbarOff = "off";

} // namespace

QString lightbarModeToKey(LightbarMode mode) {
    switch (mode) {
    case LightbarMode::Off:
        return QString::fromLatin1(kLightbarOff);
    case LightbarMode::FollowGame:
        break;
    }
    return QString::fromLatin1(kLightbarFollowGame);
}

LightbarMode lightbarModeFromKey(const QString& key) {
    // Only the exact "off" token disables the light bar; an empty or unknown
    // value from a first launch or a newer config falls back to the default.
    if (key == QLatin1String(kLightbarOff)) { return LightbarMode::Off; }
    return LightbarMode::FollowGame;
}

QString lightbarModeLabel(LightbarMode mode) {
    // Routed through translate() so lupdate picks the labels up under the
    // "FeatureSettings" context.
    switch (mode) {
    case LightbarMode::Off:
        return QCoreApplication::translate("FeatureSettings", "Off");
    case LightbarMode::FollowGame:
        break;
    }
    return QCoreApplication::translate("FeatureSettings", "Follow game");
}

FeatureSettings::FeatureSettings(QObject* parent)
    : FeatureSettings(std::make_unique<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish")),
                      parent) {}

FeatureSettings::FeatureSettings(std::unique_ptr<QSettings> settings, QObject* parent)
    : QObject(parent), settings_(std::move(settings)) {
    load();
}

FeatureSettings::~FeatureSettings() = default;

void FeatureSettings::load() {
    const auto raw = settings_->value(QLatin1String(kLightbarModeKey)).toString();
    lightbarMode_ = lightbarModeFromKey(raw);
    lightbarFollowGame_.store(lightbarMode_ == LightbarMode::FollowGame, std::memory_order_relaxed);
    motionForwarding_ = settings_->value(QLatin1String(kMotionForwardingKey), true).toBool();
    motionForwardingAtomic_.store(motionForwarding_, std::memory_order_relaxed);
    rumbleForwarding_ = settings_->value(QLatin1String(kRumbleForwardingKey), true).toBool();
    rumbleForwardingAtomic_.store(rumbleForwarding_, std::memory_order_relaxed);
    touchpadForwarding_ = settings_->value(QLatin1String(kTouchpadForwardingKey), true).toBool();
    touchpadForwardingAtomic_.store(touchpadForwarding_, std::memory_order_relaxed);
    const QVariant periodUs = settings_->value(QLatin1String(kPumpPeriodUsKey));
    bool periodOk = false;
    const qlonglong period = periodUs.toLongLong(&periodOk);
    pumpPolicy_ = input::pump::policyFromSettings(
        settings_->value(QLatin1String(kPumpSpinKey), false).toBool(),
        periodOk ? std::optional<std::int64_t>(period) : std::nullopt);
}

void FeatureSettings::setLightbarMode(LightbarMode mode) {
    if (mode == lightbarMode_) { return; }
    lightbarMode_ = mode;
    lightbarFollowGame_.store(mode == LightbarMode::FollowGame, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kLightbarModeKey), lightbarModeToKey(mode));
    emit changed();
}

void FeatureSettings::setMotionForwardingEnabled(bool enabled) {
    if (enabled == motionForwarding_) { return; }
    motionForwarding_ = enabled;
    motionForwardingAtomic_.store(enabled, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kMotionForwardingKey), enabled);
    emit changed();
}

void FeatureSettings::setRumbleForwardingEnabled(bool enabled) {
    if (enabled == rumbleForwarding_) { return; }
    rumbleForwarding_ = enabled;
    rumbleForwardingAtomic_.store(enabled, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kRumbleForwardingKey), enabled);
    emit changed();
}

void FeatureSettings::setTouchpadForwardingEnabled(bool enabled) {
    if (enabled == touchpadForwarding_) { return; }
    touchpadForwarding_ = enabled;
    touchpadForwardingAtomic_.store(enabled, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kTouchpadForwardingKey), enabled);
    emit changed();
}

} // namespace dish
