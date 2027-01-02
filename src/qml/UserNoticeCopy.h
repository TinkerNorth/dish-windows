// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Single UI localization edge for typed UserNotice events and built-in
// handheld controller display names. Lives in src/qml/ (Layer 7) so Network/,
// source/, composer/, and app/ never call tr() or QCoreApplication::translate().

#pragma once

#include "Models/Models.h"
#include "core/model/UserNotice.h"

#include <QCoreApplication>
#include <QString>

namespace dish::qml {

class UserNoticeCopy {
    Q_DECLARE_TR_FUNCTIONS(UserNoticeCopy)

  public:
    static QString format(const models::UserNotice& notice);
    static QString slotDisplayName(const models::ControllerSlot& slot);
    static QString slotDisplayName(const QString& rawName, models::BuiltInPadKind builtInKind);
};

inline QString formatUserNotice(const models::UserNotice& notice) {
    return UserNoticeCopy::format(notice);
}

inline QString slotDisplayName(const models::ControllerSlot& slot) {
    return UserNoticeCopy::slotDisplayName(slot);
}

inline QString slotDisplayName(const QString& rawName, models::BuiltInPadKind builtInKind) {
    return UserNoticeCopy::slotDisplayName(rawName, builtInKind);
}

} // namespace dish::qml
