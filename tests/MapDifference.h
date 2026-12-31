// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a mapper says differently once one thing about its input changed, as
// compact JSON: the keys whose value moved and no others, so a case also fails
// when a fact shows up in a key that is not its own.

#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QVariant>
#include <QVariantMap>

#include <string>

namespace dish::test {

inline std::string movedKeys(const QVariantMap& before, QVariantMap after) {
    for (auto it = before.cbegin(); it != before.cend(); ++it) {
        if (!after.contains(it.key())) {
            after.insert(it.key(), QVariant());
        } else if (after.value(it.key()) == it.value()) {
            after.remove(it.key());
        }
    }
    return QJsonDocument(QJsonObject::fromVariantMap(after))
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

template <class Input> using Mapper = QVariantMap (*)(const Input&);

template <class Input, class Change>
std::string whatMoves(Mapper<Input> map, const Change& change) {
    Input input;
    const QVariantMap before = map(input);
    change(input);
    return movedKeys(before, map(input));
}

} // namespace dish::test
