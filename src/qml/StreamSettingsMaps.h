// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML boundary QVariantMap projections for AudioVideoSettingsController
// (Layer-L7). Keeps QVariant / QVariantMap completely out of src/composer/.

#pragma once

#include "composer/MultiStreamTypes.h"
#include "core/screen/StreamQuickSettings.h"

#include <QVariantMap>

namespace dish::qml {

dish::screen::StreamSettingsOverrides overridesFromVariantMap(const QVariantMap& values);
QVariantMap overridesToVariantMap(const dish::screen::StreamSettingsOverrides& o);
QVariantMap resolvedToVariantMap(const dish::screen::ResolvedStreamSettings& r);
void attachHostCapsToVariantMap(QVariantMap& out, const dish::screen::HostStreamCapabilities& c);

QVariantMap globalSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap);
QVariantMap perPcSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap);
QVariantMap perGameSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap);
QVariantMap liveSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap);

} // namespace dish::qml
