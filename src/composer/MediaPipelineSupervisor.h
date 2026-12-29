// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cohesive facade over ScreenSessionCoordinator & MoonlightManager live media
// pipeline telemetry, audio endpoint state, and 2 Hz isolated stats extraction.

#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class QTimer;

namespace dish::source::screen {
class ScreenSessionCoordinator;
} // namespace dish::source::screen

namespace dish::net {
class MoonlightManager;
} // namespace dish::net

namespace dish::composer {

class MediaPipelineSupervisor : public QObject {
    Q_OBJECT

  public:
    MediaPipelineSupervisor(source::screen::ScreenSessionCoordinator* screenCoordinator,
                            net::MoonlightManager* moonlight, QObject* parent = nullptr);

    void setMoonlightActive(bool active);
    static QVariantMap extractStatsFields(const QVariantMap& playState, const QString& pcId);
    QVariantMap moonlightMediaCounters(const QString& hostId) const;

  signals:
    void statsTick();
    void firstMoonlightFrameReady();

  private:
    void onMoonlightTimerTick();

    source::screen::ScreenSessionCoordinator* screenCoordinator_ = nullptr;
    net::MoonlightManager* moonlight_ = nullptr;
    QTimer* moonlightStatsTimer_ = nullptr;
    bool moonlightActive_ = false;
    bool moonlightHadFirstFrame_ = false;
};

} // namespace dish::composer
