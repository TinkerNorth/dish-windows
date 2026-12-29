// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns 2-second Cast-target discovery polling (active ONLY while a target
// picker is open), unknownTarget eviction, and TV overlay mode writes.

#pragma once

#include "Models/ScreenModels.h"
#include "core/ports/IClock.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

namespace dish::source::screen {

class IScreenControlTransport;

class CastTargetPoller : public QObject {
    Q_OBJECT

  public:
    static constexpr int kPollIntervalMs = 2'000;

    CastTargetPoller(IScreenControlTransport* transport, ports::ITimerScheduler* scheduler,
                     QObject* parent = nullptr);
    ~CastTargetPoller() override;

    CastTargetPoller(const CastTargetPoller&) = delete;
    CastTargetPoller& operator=(const CastTargetPoller&) = delete;

    void setTargetPickerOpen(const QString& pcId, bool open);
    QString activePickerPcId() const { return pickerPcId_; }
    bool isPolling() const noexcept { return pollTimer_ != ports::kInvalidTimerHandle; }

    QList<models::CastTargetDto> targetsFor(const QString& pcId) const;
    bool searchingFor(const QString& pcId) const;
    QString tvOverlayModeFor(const QString& pcId) const;

    // Removes a target after HTTP 404 unknownTarget, returns its display name, and
    // triggers an immediate refresh when the picker is open on `pcId`.
    QString evictTarget(const QString& pcId, const QString& targetId);
    void setTargetsForTest(const QString& pcId, const QList<models::CastTargetDto>& targets);
    void setTvOverlayMode(const QString& pcId, const QString& mode,
                          const QString& activeCastTargetId = QString());

    void clearPc(const QString& pcId);
    void stop();

  signals:
    void changed();

  private:
    struct PcTargets {
        QList<models::CastTargetDto> targets;
        bool searching = false;
        QString tvOverlayMode = QStringLiteral("intro");
    };

    void pollNow();

    IScreenControlTransport* transport_ = nullptr;
    ports::ITimerScheduler* scheduler_ = nullptr;
    ports::TimerHandle pollTimer_ = ports::kInvalidTimerHandle;
    QString pickerPcId_;
    QHash<QString, PcTargets> byPc_;
    bool stopped_ = false;
};

} // namespace dish::source::screen
