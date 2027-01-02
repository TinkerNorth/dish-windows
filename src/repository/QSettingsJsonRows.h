// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <QJsonArray>
#include <QSettings>
#include <QString>

namespace dish::repository {

// Reads a JSON array (or {"entries":[...]} wrapper) stored under `key`;
// corrupt or mismatched payloads fall back to an empty array.
QJsonArray readJsonArray(const QSettings& settings, const QString& key);

// Writes `rows` as compact JSON under `key` (optionally wrapped in {"entries":[...]}).
void writeJsonArray(QSettings& settings, const QString& key, const QJsonArray& rows,
                    bool wrapEntries = false);

} // namespace dish::repository
