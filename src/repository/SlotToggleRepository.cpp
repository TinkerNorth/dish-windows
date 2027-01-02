// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/SlotToggleRepository.h"

#include "repository/QSettingsJsonRows.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <utility>

namespace dish::repository {

namespace {

// Each element is {k:<storageKey>, slot:<value.slotId>, on:<bool>}. Keeping the
// storage key apart from value.slotId lets put(key, value)/get(key) round-trip
// verbatim even when they differ, matching RepositoryContract.
constexpr const char* kFieldKey = "k";
constexpr const char* kFieldSlot = "slot";
constexpr const char* kFieldOn = "on";

struct Row {
    QString key;
    SlotToggle value;
};

std::vector<Row> readRows(const QSettings& settings, const QString& listKey) {
    std::vector<Row> out;
    for (const auto& v : readJsonArray(settings, listKey)) {
        if (!v.isObject()) { continue; }
        const auto obj = v.toObject();
        const QString key = obj.value(QLatin1String(kFieldKey)).toString();
        if (key.isEmpty()) { continue; }
        const QString slotId = obj.value(QLatin1String(kFieldSlot)).toString();
        const bool enabled = obj.value(QLatin1String(kFieldOn)).toBool();
        out.push_back(Row{key, SlotToggle{slotId, enabled}});
    }
    return out;
}

void writeRows(QSettings& settings, const QString& listKey, const std::vector<Row>& rows) {
    QJsonArray arr;
    for (const auto& r : rows) {
        arr.append(QJsonObject{
            {kFieldKey, r.key}, {kFieldSlot, r.value.slotId}, {kFieldOn, r.value.enabled}});
    }
    writeJsonArray(settings, listKey, arr);
}

void eraseKey(std::vector<Row>& rows, const QString& key) {
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Row& r) { return r.key == key; }),
               rows.end());
}

} // namespace

SlotToggleRepository::SlotToggleRepository(QString listKey, std::shared_ptr<QSettings> settings)
    : listKey_(std::move(listKey)),
      settings_(settings
                    ? std::move(settings)
                    : std::make_shared<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish"))) {
}

std::optional<SlotToggle> SlotToggleRepository::get(const QString& slotId) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& r : readRows(*settings_, listKey_)) {
        if (r.key == slotId) { return r.value; }
    }
    return std::nullopt;
}

std::vector<SlotToggle> SlotToggleRepository::all() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SlotToggle> out;
    for (const auto& r : readRows(*settings_, listKey_)) { out.push_back(r.value); }
    return out;
}

void SlotToggleRepository::put(const QString& slotId, const SlotToggle& value) {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto rows = readRows(*settings_, listKey_);
    eraseKey(rows, slotId);
    rows.push_back(Row{slotId, value});
    writeRows(*settings_, listKey_, rows);
}

void SlotToggleRepository::remove(const QString& slotId) {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto rows = readRows(*settings_, listKey_);
    eraseKey(rows, slotId);
    writeRows(*settings_, listKey_, rows);
}

void SlotToggleRepository::clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    settings_->remove(listKey_);
}

} // namespace dish::repository
