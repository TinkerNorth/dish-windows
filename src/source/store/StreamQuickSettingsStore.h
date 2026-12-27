// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Persisted per-PC progressive-disclosure 6-control Stream Quick Settings
// store (D-101). Every PC defaults to Auto on all 6 controls until customized.

#pragma once

#include "core/screen/StreamQuickSettings.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QString>

#include <memory>

namespace dish::source {

class StreamQuickSettingsStore {
  public:
    static constexpr const char* kKeyPrefix = "stream_quick_settings/";

    StreamQuickSettingsStore() : StreamQuickSettingsStore(std::make_unique<QSettings>()) {}
    explicit StreamQuickSettingsStore(std::unique_ptr<QSettings> settings)
        : settings_(std::move(settings)) {}

    ::dish::screen::StreamQuickSettings settingsFor(const QString& pcId) const {
        ::dish::screen::StreamQuickSettings s{};
        if (pcId.isEmpty() || !settings_) { return s; }
        const QByteArray raw = settings_->value(QLatin1String(kKeyPrefix) + pcId).toByteArray();
        if (raw.isEmpty()) { return s; }
        const QJsonObject obj = QJsonDocument::fromJson(raw).object();
        s.maxWidth = obj.value(QStringLiteral("maxWidth")).toInt(0);
        s.maxHeight = obj.value(QStringLiteral("maxHeight")).toInt(0);
        s.maxFps = obj.value(QStringLiteral("maxFps")).toInt(0);
        s.maxBitrateKbps = obj.value(QStringLiteral("maxBitrateKbps")).toInt(0);
        s.hdr = obj.value(QStringLiteral("hdr")).toString(QStringLiteral("auto")).toStdString();
        s.pacingMode =
            obj.value(QStringLiteral("pacingMode")).toString(QStringLiteral("auto")).toStdString();
        s.codec = obj.value(QStringLiteral("codec")).toString(QStringLiteral("auto")).toStdString();
        s.audioChannels = obj.value(QStringLiteral("audioChannels")).toInt(0);
        s.clampInPlace();
        return s;
    }

    void saveSettings(const QString& pcId, ::dish::screen::StreamQuickSettings s) {
        if (pcId.isEmpty() || !settings_) { return; }
        s.clampInPlace();
        if (s.isAllAuto()) {
            settings_->remove(QLatin1String(kKeyPrefix) + pcId);
            settings_->sync();
            return;
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("maxWidth"), s.maxWidth);
        obj.insert(QStringLiteral("maxHeight"), s.maxHeight);
        obj.insert(QStringLiteral("maxFps"), s.maxFps);
        obj.insert(QStringLiteral("maxBitrateKbps"), s.maxBitrateKbps);
        obj.insert(QStringLiteral("hdr"), QString::fromStdString(s.hdr));
        obj.insert(QStringLiteral("pacingMode"), QString::fromStdString(s.pacingMode));
        obj.insert(QStringLiteral("codec"), QString::fromStdString(s.codec));
        obj.insert(QStringLiteral("audioChannels"), s.audioChannels);
        settings_->setValue(QLatin1String(kKeyPrefix) + pcId,
                            QJsonDocument(obj).toJson(QJsonDocument::Compact));
        settings_->sync();
    }

    void resetSettings(const QString& pcId) {
        if (pcId.isEmpty() || !settings_) { return; }
        settings_->remove(QLatin1String(kKeyPrefix) + pcId);
        settings_->sync();
    }

  private:
    std::unique_ptr<QSettings> settings_;
};

} // namespace dish::source
