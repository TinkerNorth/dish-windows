// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/CastTargetPoller.h"

#include "source/screen/IScreenControlTransport.h"

#include <QPointer>

#include <algorithm>

namespace dish::source::screen {

CastTargetPoller::CastTargetPoller(IScreenControlTransport* transport,
                                   ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), transport_(transport), scheduler_(scheduler) {}

CastTargetPoller::~CastTargetPoller() { stop(); }

void CastTargetPoller::stop() {
    stopped_ = true;
    pickerPcId_.clear();
    if (scheduler_ != nullptr && pollTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(pollTimer_);
        pollTimer_ = ports::kInvalidTimerHandle;
    }
}

void CastTargetPoller::setTargetPickerOpen(const QString& pcId, bool open) {
    if (!open) {
        if (pcId.isEmpty() || pickerPcId_ == pcId) {
            pickerPcId_.clear();
            if (scheduler_ != nullptr && pollTimer_ != ports::kInvalidTimerHandle) {
                scheduler_->cancel(pollTimer_);
                pollTimer_ = ports::kInvalidTimerHandle;
            }
        }
        return;
    }
    if (pcId.isEmpty() || stopped_) { return; }
    pickerPcId_ = pcId;
    pollNow();
    if (scheduler_ != nullptr && pollTimer_ == ports::kInvalidTimerHandle) {
        QPointer<CastTargetPoller> self(this);
        pollTimer_ = scheduler_->scheduleRepeating(kPollIntervalMs, [self] {
            if (self != nullptr) { self->pollNow(); }
        });
    }
}

QList<models::CastTargetDto> CastTargetPoller::targetsFor(const QString& pcId) const {
    const auto it = byPc_.constFind(pcId);
    return it != byPc_.constEnd() ? it->targets : QList<models::CastTargetDto>{};
}

bool CastTargetPoller::searchingFor(const QString& pcId) const {
    const auto it = byPc_.constFind(pcId);
    return it != byPc_.constEnd() && it->searching;
}

QString CastTargetPoller::tvOverlayModeFor(const QString& pcId) const {
    const auto it = byPc_.constFind(pcId);
    return it != byPc_.constEnd() ? it->tvOverlayMode : QStringLiteral("intro");
}

QString CastTargetPoller::evictTarget(const QString& pcId, const QString& targetId) {
    QString goneName;
    if (auto it = byPc_.find(pcId); it != byPc_.end()) {
        for (const auto& t : it->targets) {
            if (t.id == targetId) {
                goneName = t.name;
                break;
            }
        }
        const auto oldSize = it->targets.size();
        it->targets.erase(
            std::remove_if(it->targets.begin(), it->targets.end(),
                           [&](const models::CastTargetDto& t) { return t.id == targetId; }),
            it->targets.end());
        if (it->targets.size() != oldSize) { emit changed(); }
    }
    if (pickerPcId_ == pcId) { pollNow(); }
    return goneName;
}

void CastTargetPoller::setTargetsForTest(const QString& pcId,
                                         const QList<models::CastTargetDto>& targets) {
    byPc_[pcId].targets = targets;
    emit changed();
}

void CastTargetPoller::setTvOverlayMode(const QString& pcId, const QString& mode,
                                        const QString& activeCastTargetId) {
    if (pcId.isEmpty() || stopped_ || transport_ == nullptr ||
        !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const QString normalized = (mode == QLatin1String("off") || mode == QLatin1String("pinned"))
                                   ? mode
                                   : QStringLiteral("intro");
    byPc_[pcId].tvOverlayMode = normalized;
    emit changed();

    models::ScreenOverlayPostDto dto;
    dto.mode = normalized;
    if (!activeCastTargetId.isEmpty()) { dto.target = activeCastTargetId; }
    transport_->postScreenOverlay(pcId, dto, this, [](int, bool, const QString&) {});
}

void CastTargetPoller::clearPc(const QString& pcId) {
    if (pickerPcId_ == pcId) { setTargetPickerOpen(pcId, false); }
    if (byPc_.remove(pcId)) { emit changed(); }
}

void CastTargetPoller::pollNow() {
    if (stopped_ || transport_ == nullptr || pickerPcId_.isEmpty() ||
        !transport_->pcIsLiveAndGranted(pickerPcId_)) {
        if (scheduler_ != nullptr && pollTimer_ != ports::kInvalidTimerHandle) {
            scheduler_->cancel(pollTimer_);
            pollTimer_ = ports::kInvalidTimerHandle;
        }
        return;
    }
    const QString pcId = pickerPcId_;
    QPointer<CastTargetPoller> self(this);
    transport_->fetchScreenTargets(pcId, this, [self, pcId](const models::CastTargetsDto& dto) {
        if (self == nullptr || self->stopped_) { return; }
        if (!dto.reachable || dto.httpStatus != 200) { return; }
        auto& entry = self->byPc_[pcId];
        if (entry.targets != dto.targets || entry.searching != dto.searching) {
            entry.targets = dto.targets;
            entry.searching = dto.searching;
            emit self->changed();
        }
    });
}

} // namespace dish::source::screen
