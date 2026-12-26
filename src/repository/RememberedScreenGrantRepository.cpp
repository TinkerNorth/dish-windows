// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/RememberedScreenGrantRepository.h"

#include "repository/SettingsKeys.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <utility>

namespace dish::repository {

namespace {

constexpr const char* kSchemaKey = "k";
constexpr const char* kSchemaVal = "v";

} // namespace

RememberedScreenGrantRepository::RememberedScreenGrantRepository(
    std::shared_ptr<QSettings> settings)
    : settings_(settings
                    ? std::move(settings)
                    : std::make_shared<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish"))) {
}

QMap<QString, models::RememberedScreenGrant> RememberedScreenGrantRepository::readEntries() const {
    const auto raw = settings_->value(QLatin1String(keys::kScreenGrantsKey)).toByteArray();
    if (raw.isEmpty()) { return {}; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) { return {}; }

    QMap<QString, models::RememberedScreenGrant> entries;
    for (const auto& e : doc.object().value(QLatin1String("entries")).toArray()) {
        if (!e.isObject()) { continue; }
        const auto eo = e.toObject();
        const QString key = eo.value(QLatin1String(kSchemaKey)).toString();
        const auto row =
            models::RememberedScreenGrant::fromJson(eo.value(QLatin1String(kSchemaVal)).toObject());
        if (!key.isEmpty()) { entries.insert(key, row); }
    }
    return entries;
}

void RememberedScreenGrantRepository::writeEntries(
    const QMap<QString, models::RememberedScreenGrant>& entries) {
    QJsonArray arr;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        arr.append(QJsonObject{{kSchemaKey, it.key()}, {kSchemaVal, it.value().toJson()}});
    }
    const auto doc = QJsonDocument(QJsonObject{{"entries", arr}});
    settings_->setValue(QLatin1String(keys::kScreenGrantsKey), doc.toJson(QJsonDocument::Compact));
}

std::optional<models::RememberedScreenGrant>
RememberedScreenGrantRepository::get(const QString& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    const auto it = entries.constFind(id);
    if (it == entries.constEnd()) { return std::nullopt; }
    return *it;
}

std::vector<models::RememberedScreenGrant> RememberedScreenGrantRepository::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    std::vector<models::RememberedScreenGrant> out;
    out.reserve(static_cast<std::size_t>(entries.size()));
    for (const auto& v : entries) { out.push_back(v); }
    return out;
}

void RememberedScreenGrantRepository::put(const QString& id,
                                          const models::RememberedScreenGrant& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    entries.insert(id, value);
    writeEntries(entries);
}

void RememberedScreenGrantRepository::remove(const QString& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (entries.remove(id) > 0) { writeEntries(entries); }
}

void RememberedScreenGrantRepository::move(const QString& fromId, const QString& toId) {
    if (fromId == toId) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    const auto it = entries.constFind(fromId);
    if (it == entries.constEnd()) { return; }
    if (!entries.contains(toId)) {
        models::RememberedScreenGrant moved = *it;
        moved.id = toId;
        entries.insert(toId, moved);
    }
    entries.remove(fromId);
    writeEntries(entries);
}

void RememberedScreenGrantRepository::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_->remove(QLatin1String(keys::kScreenGrantsKey));
}

} // namespace dish::repository
