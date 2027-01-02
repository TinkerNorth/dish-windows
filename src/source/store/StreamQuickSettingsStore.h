// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Sparse 3-tier persisted Stream Settings stores (D-103):
//   - GlobalStreamSettingsStore   (stream_settings/global)
//   - PerPcStreamSettingsStore    (stream_settings/pc/<pcId>, migrates legacy D-101)
//   - PerGameStreamSettingsStore  (stream_settings/game/<encPcId>/<encAppId>)
// Every knob defaults to Auto until customized; sparse storage guarantees an
// untouched tier inherits cleanly from its parent tier.

#pragma once

#include "core/screen/StreamQuickSettings.h"
#include "repository/QSettingsJsonRows.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSettings>
#include <QString>
#include <QUrl>

#include <memory>

namespace dish::source {

namespace detail {

inline QJsonObject streamOverridesToJson(const ::dish::screen::StreamSettingsOverrides& o) {
    QJsonObject obj;
    if (o.resolution.has_value()) {
        obj.insert(QStringLiteral("resolution"), QString::fromStdString(*o.resolution));
    }
    if (o.refreshRateHz.has_value()) {
        obj.insert(QStringLiteral("refreshRateHz"), *o.refreshRateHz);
    }
    if (o.hdr.has_value()) { obj.insert(QStringLiteral("hdr"), QString::fromStdString(*o.hdr)); }
    if (o.maxBitrateKbps.has_value()) {
        obj.insert(QStringLiteral("maxBitrateKbps"), *o.maxBitrateKbps);
    }
    if (o.pacingMode.has_value()) {
        obj.insert(QStringLiteral("pacingMode"), QString::fromStdString(*o.pacingMode));
    }
    if (o.codec.has_value()) {
        obj.insert(QStringLiteral("codec"), QString::fromStdString(*o.codec));
    }
    if (o.chroma.has_value()) {
        obj.insert(QStringLiteral("chroma"), QString::fromStdString(*o.chroma));
    }
    if (o.audioChannels.has_value()) {
        obj.insert(QStringLiteral("audioChannels"), *o.audioChannels);
    }
    if (o.soundStrategy.has_value()) {
        obj.insert(QStringLiteral("soundStrategy"), QString::fromStdString(*o.soundStrategy));
    }
    if (o.displayStrategy.has_value()) {
        obj.insert(QStringLiteral("displayStrategy"), QString::fromStdString(*o.displayStrategy));
    }
    if (o.sessionMode.has_value()) {
        obj.insert(QStringLiteral("sessionMode"), QString::fromStdString(*o.sessionMode));
    }
    return obj;
}

inline ::dish::screen::StreamSettingsOverrides streamOverridesFromJson(const QJsonObject& obj) {
    ::dish::screen::StreamSettingsOverrides o;
    if (const auto v = obj.value(QStringLiteral("resolution")); v.isString()) {
        o.resolution = v.toString().toStdString();
    } else if (obj.contains(QStringLiteral("maxWidth")) ||
               obj.contains(QStringLiteral("maxHeight"))) {
        const int mw = obj.value(QStringLiteral("maxWidth")).toInt(0);
        const int mh = obj.value(QStringLiteral("maxHeight")).toInt(0);
        if (mw > 0 || mh > 0) {
            o.resolution = ::dish::screen::resolutionTokenFromDimensions(mw, mh);
        }
    }
    if (const auto v = obj.value(QStringLiteral("refreshRateHz")); v.isDouble()) {
        o.refreshRateHz = v.toInt();
    } else if (const auto legacy = obj.value(QStringLiteral("maxFps"));
               legacy.isDouble() && legacy.toInt() > 0) {
        o.refreshRateHz = legacy.toInt();
    }
    if (const auto v = obj.value(QStringLiteral("hdr")); v.isString()) {
        o.hdr = v.toString().toStdString();
    }
    if (const auto v = obj.value(QStringLiteral("maxBitrateKbps")); v.isDouble()) {
        o.maxBitrateKbps = v.toInt();
    }
    if (const auto v = obj.value(QStringLiteral("pacingMode")); v.isString()) {
        o.pacingMode = v.toString().toStdString();
    }
    if (const auto v = obj.value(QStringLiteral("codec")); v.isString()) {
        o.codec = v.toString().toStdString();
    }
    if (const auto v = obj.value(QStringLiteral("chroma")); v.isString()) {
        o.chroma = v.toString().toStdString();
    }
    if (const auto v = obj.value(QStringLiteral("audioChannels")); v.isDouble()) {
        o.audioChannels = v.toInt();
    }
    if (const auto v = obj.value(QStringLiteral("soundStrategy")); v.isString()) {
        o.soundStrategy = v.toString().toStdString();
    }
    if (const auto v = obj.value(QStringLiteral("displayStrategy")); v.isString()) {
        o.displayStrategy = v.toString().toStdString();
    }
    if (const auto v = obj.value(QStringLiteral("sessionMode")); v.isString()) {
        o.sessionMode = v.toString().toStdString();
    }
    o.sanitizeInPlace();
    return o;
}

inline QString encodeSettingsSegment(const QString& raw) {
    return QString::fromUtf8(QUrl::toPercentEncoding(raw));
}

} // namespace detail

// Tier 1: Global stream defaults (defaults to Auto on all 10 knobs).
class GlobalStreamSettingsStore {
  public:
    static constexpr const char* kKey = "stream_settings/global";

    GlobalStreamSettingsStore() : GlobalStreamSettingsStore(std::make_shared<QSettings>()) {}
    explicit GlobalStreamSettingsStore(std::shared_ptr<QSettings> settings)
        : settings_(std::move(settings)) {}

    ::dish::screen::StreamSettingsOverrides load() const {
        if (!settings_) { return {}; }
        const auto loaded = repository::loadJsonObject(*settings_, QLatin1String(kKey));
        if (loaded.status != repository::JsonLoadStatus::Ok) { return {}; }
        auto o = detail::streamOverridesFromJson(loaded.object);
        o.stripRedundantAutoInPlace();
        return o;
    }

    void save(const ::dish::screen::StreamSettingsOverrides& raw) {
        if (!settings_) { return; }
        if (repository::loadJsonObject(*settings_, QLatin1String(kKey)).isCorrupt()) { return; }
        auto o = raw;
        o.stripRedundantAutoInPlace();
        if (o.isEmpty()) {
            settings_->remove(QLatin1String(kKey));
            settings_->sync();
            return;
        }
        settings_->setValue(
            QLatin1String(kKey),
            QJsonDocument(detail::streamOverridesToJson(o)).toJson(QJsonDocument::Compact));
        settings_->sync();
    }

    void reset() {
        if (!settings_) { return; }
        settings_->remove(QLatin1String(kKey));
        settings_->sync();
    }

  private:
    std::shared_ptr<QSettings> settings_;
};

// Tier 2: Sparse per-PC stream overrides (migrates legacy D-101 stream_quick_settings/).
class PerPcStreamSettingsStore {
  public:
    static constexpr const char* kKeyPrefix = "stream_settings/pc/";
    static constexpr const char* kLegacyKeyPrefix = "stream_quick_settings/";

    PerPcStreamSettingsStore() : PerPcStreamSettingsStore(std::make_shared<QSettings>()) {}
    explicit PerPcStreamSettingsStore(std::shared_ptr<QSettings> settings)
        : settings_(std::move(settings)) {}

    ::dish::screen::StreamSettingsOverrides overridesFor(const QString& pcId) const {
        if (pcId.isEmpty() || !settings_) { return {}; }
        const QString key = QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(pcId);
        const auto primary = repository::loadJsonObject(*settings_, key);
        if (primary.status == repository::JsonLoadStatus::Ok) {
            return detail::streamOverridesFromJson(primary.object);
        }
        if (primary.isCorrupt()) { return {}; }
        // Fallback migration from D-101 legacy key.
        const auto legacy =
            repository::loadJsonObject(*settings_, QLatin1String(kLegacyKeyPrefix) + pcId);
        if (legacy.status != repository::JsonLoadStatus::Ok) { return {}; }
        auto o = detail::streamOverridesFromJson(legacy.object);
        o.stripRedundantAutoInPlace();
        return o;
    }

    bool hasOverrides(const QString& pcId) const { return !overridesFor(pcId).isEmpty(); }

    void saveOverrides(const QString& pcId, const ::dish::screen::StreamSettingsOverrides& raw) {
        if (pcId.isEmpty() || !settings_) { return; }
        const QString key = QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(pcId);
        const QString legacyKey = QLatin1String(kLegacyKeyPrefix) + pcId;
        if (repository::loadJsonObject(*settings_, key).isCorrupt() ||
            repository::loadJsonObject(*settings_, legacyKey).isCorrupt()) {
            return; // preserve corrupt JSON blob on disk (X-15)
        }
        auto o = raw;
        o.sanitizeInPlace();
        settings_->remove(legacyKey);
        if (o.isEmpty()) {
            settings_->remove(key);
            settings_->sync();
            return;
        }
        settings_->setValue(
            key, QJsonDocument(detail::streamOverridesToJson(o)).toJson(QJsonDocument::Compact));
        settings_->sync();
    }

    void resetOverrides(const QString& pcId) {
        if (pcId.isEmpty() || !settings_) { return; }
        settings_->remove(QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(pcId));
        settings_->remove(QLatin1String(kLegacyKeyPrefix) + pcId);
        settings_->sync();
    }

    void migratePcId(const QString& fromPcId, const QString& toPcId) {
        if (fromPcId.isEmpty() || toPcId.isEmpty() || fromPcId == toPcId || !settings_) { return; }
        const QString fromKey = QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(fromPcId);
        const QString fromLegacy = QLatin1String(kLegacyKeyPrefix) + fromPcId;
        const QString toKey = QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(toPcId);
        const QString toLegacy = QLatin1String(kLegacyKeyPrefix) + toPcId;
        if (repository::loadJsonObject(*settings_, fromKey).isCorrupt() ||
            repository::loadJsonObject(*settings_, fromLegacy).isCorrupt() ||
            repository::loadJsonObject(*settings_, toKey).isCorrupt() ||
            repository::loadJsonObject(*settings_, toLegacy).isCorrupt()) {
            return;
        }
        const auto existing = overridesFor(fromPcId);
        if (!existing.isEmpty() && !hasOverrides(toPcId)) { saveOverrides(toPcId, existing); }
        resetOverrides(fromPcId);
    }

  private:
    std::shared_ptr<QSettings> settings_;
};

// Tier 3: Sparse per-game stream overrides keyed by (pcId, appId).
class PerGameStreamSettingsStore {
  public:
    static constexpr const char* kKeyPrefix = "stream_settings/game/";

    PerGameStreamSettingsStore() : PerGameStreamSettingsStore(std::make_shared<QSettings>()) {}
    explicit PerGameStreamSettingsStore(std::shared_ptr<QSettings> settings)
        : settings_(std::move(settings)) {}

    ::dish::screen::StreamSettingsOverrides overridesFor(const QString& pcId,
                                                         const QString& appId) const {
        if (pcId.isEmpty() || appId.isEmpty() || !settings_) { return {}; }
        const auto loaded = repository::loadJsonObject(*settings_, keyFor(pcId, appId));
        if (loaded.status != repository::JsonLoadStatus::Ok) { return {}; }
        return detail::streamOverridesFromJson(loaded.object);
    }

    bool hasOverrides(const QString& pcId, const QString& appId) const {
        return !overridesFor(pcId, appId).isEmpty();
    }

    void saveOverrides(const QString& pcId, const QString& appId,
                       const ::dish::screen::StreamSettingsOverrides& raw) {
        if (pcId.isEmpty() || appId.isEmpty() || !settings_) { return; }
        const QString key = keyFor(pcId, appId);
        if (repository::loadJsonObject(*settings_, key).isCorrupt()) { return; }
        auto o = raw;
        o.sanitizeInPlace();
        if (o.isEmpty()) {
            settings_->remove(key);
            settings_->sync();
            return;
        }
        settings_->setValue(
            key, QJsonDocument(detail::streamOverridesToJson(o)).toJson(QJsonDocument::Compact));
        settings_->sync();
    }

    void resetOverrides(const QString& pcId, const QString& appId) {
        if (pcId.isEmpty() || appId.isEmpty() || !settings_) { return; }
        settings_->remove(keyFor(pcId, appId));
        settings_->sync();
    }

    QSet<QString> customizedAppIdsForPc(const QString& pcId) const {
        QSet<QString> out;
        if (pcId.isEmpty() || !settings_) { return out; }
        const QString prefix =
            QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(pcId) + QLatin1Char('/');
        for (const QString& fullKey : settings_->allKeys()) {
            if (!fullKey.startsWith(prefix)) { continue; }
            const QString encApp = fullKey.mid(prefix.size());
            const QString appId = QUrl::fromPercentEncoding(encApp.toUtf8());
            if (!appId.isEmpty() && hasOverrides(pcId, appId)) { out.insert(appId); }
        }
        return out;
    }

    void clearAllForPc(const QString& pcId) {
        if (pcId.isEmpty() || !settings_) { return; }
        const QString prefix =
            QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(pcId) + QLatin1Char('/');
        for (const QString& fullKey : settings_->allKeys()) {
            if (fullKey.startsWith(prefix)) { settings_->remove(fullKey); }
        }
        settings_->sync();
    }

    void migratePcId(const QString& fromPcId, const QString& toPcId) {
        if (fromPcId.isEmpty() || toPcId.isEmpty() || fromPcId == toPcId || !settings_) { return; }
        const QString fromPrefix =
            QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(fromPcId) + QLatin1Char('/');
        bool mutated = false;
        for (const QString& fullKey : settings_->allKeys()) {
            if (!fullKey.startsWith(fromPrefix)) { continue; }
            const QString encApp = fullKey.mid(fromPrefix.size());
            const QString appId = QUrl::fromPercentEncoding(encApp.toUtf8());
            if (appId.isEmpty()) { continue; }
            const auto fromLoaded = repository::loadJsonObject(*settings_, fullKey);
            if (fromLoaded.isCorrupt()) { continue; }
            const QString toKey = keyFor(toPcId, appId);
            if (repository::loadJsonObject(*settings_, toKey).isCorrupt()) { continue; }
            if (fromLoaded.status == repository::JsonLoadStatus::Ok) {
                const auto existing = detail::streamOverridesFromJson(fromLoaded.object);
                if (!existing.isEmpty() && !hasOverrides(toPcId, appId)) {
                    saveOverrides(toPcId, appId, existing);
                }
            }
            settings_->remove(fullKey);
            mutated = true;
        }
        if (mutated) { settings_->sync(); }
    }

  private:
    static QString keyFor(const QString& pcId, const QString& appId) {
        return QLatin1String(kKeyPrefix) + detail::encodeSettingsSegment(pcId) + QLatin1Char('/') +
               detail::encodeSettingsSegment(appId);
    }

    std::shared_ptr<QSettings> settings_;
};

// Backward-compatible D-101 flat per-PC store wrapper (reads/writes D-103 fields).
class StreamQuickSettingsStore {
  public:
    static constexpr const char* kKeyPrefix = "stream_quick_settings/";

    StreamQuickSettingsStore() : StreamQuickSettingsStore(std::make_shared<QSettings>()) {}
    explicit StreamQuickSettingsStore(std::shared_ptr<QSettings> settings)
        : settings_(std::move(settings)) {}

    ::dish::screen::StreamQuickSettings settingsFor(const QString& pcId) const {
        ::dish::screen::StreamQuickSettings s{};
        if (pcId.isEmpty() || !settings_) { return s; }
        const auto loaded =
            repository::loadJsonObject(*settings_, QLatin1String(kKeyPrefix) + pcId);
        if (loaded.status != repository::JsonLoadStatus::Ok) { return s; }
        const QJsonObject& obj = loaded.object;
        s.resolution =
            obj.value(QStringLiteral("resolution")).toString(QStringLiteral("auto")).toStdString();
        s.maxWidth = obj.value(QStringLiteral("maxWidth")).toInt(0);
        s.maxHeight = obj.value(QStringLiteral("maxHeight")).toInt(0);
        s.maxFps = obj.value(QStringLiteral("maxFps")).toInt(0);
        s.maxBitrateKbps = obj.value(QStringLiteral("maxBitrateKbps")).toInt(0);
        s.hdr = obj.value(QStringLiteral("hdr")).toString(QStringLiteral("auto")).toStdString();
        s.pacingMode =
            obj.value(QStringLiteral("pacingMode")).toString(QStringLiteral("auto")).toStdString();
        s.codec = obj.value(QStringLiteral("codec")).toString(QStringLiteral("auto")).toStdString();
        s.chroma =
            obj.value(QStringLiteral("chroma")).toString(QStringLiteral("auto")).toStdString();
        s.audioChannels = obj.value(QStringLiteral("audioChannels")).toInt(0);
        s.soundStrategy = obj.value(QStringLiteral("soundStrategy"))
                              .toString(QStringLiteral("auto"))
                              .toStdString();
        s.displayStrategy = obj.value(QStringLiteral("displayStrategy"))
                                .toString(QStringLiteral("auto"))
                                .toStdString();
        s.sessionMode =
            obj.value(QStringLiteral("sessionMode")).toString(QStringLiteral("auto")).toStdString();
        s.clampInPlace();
        return s;
    }

    void saveSettings(const QString& pcId, const ::dish::screen::StreamQuickSettings& raw) {
        if (pcId.isEmpty() || !settings_) { return; }
        const QString key = QLatin1String(kKeyPrefix) + pcId;
        if (repository::loadJsonObject(*settings_, key).isCorrupt()) { return; }
        auto s = raw;
        s.clampInPlace();
        if (s.isAllAuto()) {
            settings_->remove(key);
            settings_->sync();
            return;
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("resolution"), QString::fromStdString(s.resolution));
        obj.insert(QStringLiteral("maxWidth"), s.maxWidth);
        obj.insert(QStringLiteral("maxHeight"), s.maxHeight);
        obj.insert(QStringLiteral("maxFps"), s.maxFps);
        obj.insert(QStringLiteral("maxBitrateKbps"), s.maxBitrateKbps);
        obj.insert(QStringLiteral("hdr"), QString::fromStdString(s.hdr));
        obj.insert(QStringLiteral("pacingMode"), QString::fromStdString(s.pacingMode));
        obj.insert(QStringLiteral("codec"), QString::fromStdString(s.codec));
        obj.insert(QStringLiteral("chroma"), QString::fromStdString(s.chroma));
        obj.insert(QStringLiteral("audioChannels"), s.audioChannels);
        obj.insert(QStringLiteral("soundStrategy"), QString::fromStdString(s.soundStrategy));
        obj.insert(QStringLiteral("displayStrategy"), QString::fromStdString(s.displayStrategy));
        obj.insert(QStringLiteral("sessionMode"), QString::fromStdString(s.sessionMode));
        settings_->setValue(QLatin1String(kKeyPrefix) + pcId,
                            QJsonDocument(obj).toJson(QJsonDocument::Compact));
        settings_->sync();
    }

    void resetSettings(const QString& pcId) {
        if (pcId.isEmpty() || !settings_) { return; }
        settings_->remove(QLatin1String(kKeyPrefix) + pcId);
        settings_->sync();
    }

    void migratePcId(const QString& fromPcId, const QString& toPcId) {
        if (fromPcId.isEmpty() || toPcId.isEmpty() || fromPcId == toPcId || !settings_) { return; }
        const QString fromKey = QLatin1String(kKeyPrefix) + fromPcId;
        const QString toKey = QLatin1String(kKeyPrefix) + toPcId;
        if (repository::loadJsonObject(*settings_, fromKey).isCorrupt() ||
            repository::loadJsonObject(*settings_, toKey).isCorrupt()) {
            return;
        }
        const auto existing = settingsFor(fromPcId);
        if (!existing.isAllAuto() && settingsFor(toPcId).isAllAuto()) {
            saveSettings(toPcId, existing);
        }
        resetSettings(fromPcId);
    }

  private:
    std::shared_ptr<QSettings> settings_;
};

} // namespace dish::source
