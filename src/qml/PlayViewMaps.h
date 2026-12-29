// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML boundary QVariantMap projections for Play-window live telemetry &
// Moonlight media counters (Layer-L7).

#pragma once

#include "composer/MultiStreamTypes.h"

#include <QString>
#include <QVariantMap>

namespace dish::qml {

QVariantMap moonlightCountersToVariantMap(const composer::MoonlightMediaCountersView& c);
QVariantMap extractPlayStatsFields(const QVariantMap& playState, const QString& pcId);

} // namespace dish::qml
