// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML boundary QVariantMap / QVariantList projections and localized labels
// for MultiStreamController and DiscoverySource (Layer-L7).

#pragma once

#include "Models/Models.h"
#include "composer/MultiStreamTypes.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <vector>

namespace dish::qml {

QString discoverySourceLabel(models::DiscoverySource source);
QString inputPolicyDisplayLabel(const QString& policy);
QString streamCtaToken(dish::reducer::StreamCtaKind kind);

QVariantMap multiStreamInfoToVariantMap(const composer::MultiStreamInfoView& info);
QVariantList castTargetsToVariantList(const std::vector<composer::CastTargetView>& targets);

} // namespace dish::qml
