// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/QSettingsJsonRows.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace dish::repository {

QJsonArray readJsonArray(const QSettings& settings, const QString& key) {
    const auto raw = settings.value(key).toByteArray();
    if (raw.isEmpty()) { return {}; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError) { return {}; }
    if (doc.isArray()) { return doc.array(); }
    if (doc.isObject()) { return doc.object().value(QLatin1String("entries")).toArray(); }
    return {};
}

void writeJsonArray(QSettings& settings, const QString& key, const QJsonArray& rows,
                    bool wrapEntries) {
    const QJsonDocument doc = wrapEntries
                                  ? QJsonDocument(QJsonObject{{QStringLiteral("entries"), rows}})
                                  : QJsonDocument(rows);
    settings.setValue(key, doc.toJson(QJsonDocument::Compact));
}

} // namespace dish::repository
