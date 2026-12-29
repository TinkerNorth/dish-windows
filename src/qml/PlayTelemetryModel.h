// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated 2 Hz telemetry leaf model (`App.play.telemetry`). Receives 2 Hz
// MediaPipelineSupervisor::statsTick and emits ONLY screenStatsChanged() —
// never dirtying PlayViewModel::screenStateChanged or App::stateChanged.

#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

namespace dish::composer {
class MediaPipelineSupervisor;
} // namespace dish::composer

namespace dish::qml {

struct PlayTelemetryPorts {
    composer::MediaPipelineSupervisor* mediaSupervisor = nullptr;
    std::function<QVariantMap()> readPlayWindowState;
    std::function<QString()> activeFramePacingMode;
};

class PlayTelemetryModel : public QObject {
    Q_OBJECT

  public:
    explicit PlayTelemetryModel(PlayTelemetryPorts ports, QObject* parent = nullptr);
    ~PlayTelemetryModel() override = default;

    Q_INVOKABLE QVariantMap screenStatsFor(const QString& pcId) const;
    Q_INVOKABLE QString activeFramePacingMode() const;

  signals:
    void screenStatsChanged();

  private:
    PlayTelemetryPorts ports_;
};

} // namespace dish::qml
