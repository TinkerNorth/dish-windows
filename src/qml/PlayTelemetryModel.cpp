// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayTelemetryModel.h"

#include "composer/MediaPipelineSupervisor.h"
#include "qml/PlayViewMaps.h"

#include <utility>

namespace dish::qml {

PlayTelemetryModel::PlayTelemetryModel(PlayTelemetryPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)) {
    if (ports_.mediaSupervisor != nullptr) {
        QObject::connect(ports_.mediaSupervisor, &composer::MediaPipelineSupervisor::statsTick,
                         this, &PlayTelemetryModel::screenStatsChanged);
    }
}

QVariantMap PlayTelemetryModel::screenStatsFor(const QString& pcId) const {
    if (!ports_.readPlayWindowState) { return {}; }
    return extractPlayStatsFields(ports_.readPlayWindowState(), pcId);
}

QString PlayTelemetryModel::activeFramePacingMode() const {
    return ports_.activeFramePacingMode ? ports_.activeFramePacingMode() : QStringLiteral("auto");
}

} // namespace dish::qml
