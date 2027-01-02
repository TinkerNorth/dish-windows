// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/RememberedScreenGrantRepository.h"

#include "repository/QSettingsJsonRows.h"
#include "repository/SettingsKeys.h"

#include <QJsonArray>
#include <QJsonObject>

#include <utility>

namespace dish::repository {

namespace {

constexpr const char* kSchemaKey = "k";
constexpr const char* kSchemaVal = "v";

} // namespace

RememberedScreenGrantRepository::RememberedScreenGrantRepository(
    std::shared_ptr<QSettings> settings, std::shared_ptr<InstallIdentity> identity)
    : settings_(settings
                    ? std::move(settings)
                    : std::make_shared<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish"))),
      identity_(std::move(identity)) {}

std::optional<QMap<QString, models::RememberedScreenGrant>>
RememberedScreenGrantRepository::readEntries() const {
    const auto loaded = loadJsonArray(*settings_, QLatin1String(keys::kScreenGrantsKey));
    if (loaded.isCorrupt()) { return std::nullopt; }
    QMap<QString, models::RememberedScreenGrant> entries;
    for (const auto& e : loaded.array) {
        if (!e.isObject()) { continue; }
        const auto eo = e.toObject();
        const QString key = eo.value(QLatin1String(kSchemaKey)).toString();
        const auto row =
            models::RememberedScreenGrant::fromJson(eo.value(QLatin1String(kSchemaVal)).toObject());
        if (!key.isEmpty()) { entries.insert(key, row); }
    }
    return entries;
}

bool RememberedScreenGrantRepository::isCorrupt() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loadJsonArray(*settings_, QLatin1String(keys::kScreenGrantsKey)).isCorrupt();
}

void RememberedScreenGrantRepository::writeEntries(
    const QMap<QString, models::RememberedScreenGrant>& entries) {
    QJsonArray arr;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        arr.append(QJsonObject{{kSchemaKey, it.key()}, {kSchemaVal, it.value().toJson()}});
    }
    writeJsonArray(*settings_, QLatin1String(keys::kScreenGrantsKey), arr, /*wrapEntries=*/true);
}

std::optional<models::RememberedScreenGrant>
RememberedScreenGrantRepository::get(const QString& id) const {
    if (identity_ != nullptr && identity_->isMixedStanding()) { return std::nullopt; }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    if (!entries.has_value()) { return std::nullopt; }
    const auto it = entries->constFind(id);
    if (it == entries->constEnd()) { return std::nullopt; }
    return *it;
}

std::vector<models::RememberedScreenGrant> RememberedScreenGrantRepository::all() const {
    if (identity_ != nullptr && identity_->isMixedStanding()) { return {}; }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    if (!entries.has_value()) { return {}; }
    std::vector<models::RememberedScreenGrant> out;
    out.reserve(static_cast<std::size_t>(entries->size()));
    for (const auto& v : *entries) { out.push_back(v); }
    return out;
}

void RememberedScreenGrantRepository::put(const QString& id,
                                          const models::RememberedScreenGrant& value) {
    if (identity_ != nullptr && identity_->isMixedStanding()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) { return; } // preserve corrupt JSON blob on disk (X-15)
    entries->insert(id, value);
    writeEntries(*entries);
}

void RememberedScreenGrantRepository::remove(const QString& id) {
    if (identity_ != nullptr && identity_->isMixedStanding()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) { return; } // preserve corrupt JSON blob on disk (X-15)
    if (entries->remove(id) > 0) { writeEntries(*entries); }
}

void RememberedScreenGrantRepository::move(const QString& fromId, const QString& toId) {
    if (fromId == toId) { return; }
    if (identity_ != nullptr && identity_->isMixedStanding()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) { return; } // preserve corrupt JSON blob on disk (X-15)
    const auto it = entries->constFind(fromId);
    if (it == entries->constEnd()) { return; }
    if (!entries->contains(toId)) {
        models::RememberedScreenGrant moved = *it;
        moved.id = toId;
        entries->insert(toId, moved);
    }
    entries->remove(fromId);
    writeEntries(*entries);
}

void RememberedScreenGrantRepository::clear() {
    if (identity_ != nullptr && identity_->isMixedStanding()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    settings_->remove(QLatin1String(keys::kScreenGrantsKey));
}

} // namespace dish::repository
