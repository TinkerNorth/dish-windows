// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Production Qt6::Core implementation of dish::ports::ITimerScheduler using QTimer.

#pragma once

#include "core/ports/IClock.h"

#include <QObject>
#include <QTimer>

#include <memory>
#include <unordered_map>
#include <utility>

namespace dish::source {

class QtTimerScheduler final : public QObject, public ports::ITimerScheduler {
    Q_OBJECT

  public:
    explicit QtTimerScheduler(QObject* parent = nullptr) : QObject(parent) {}

    ~QtTimerScheduler() override {
        for (auto& [handle, timer] : timers_) {
            if (timer != nullptr) { timer->stop(); }
        }
        timers_.clear();
    }

    ports::TimerHandle scheduleOnce(int delayMs, std::function<void()> cb) override {
        const ports::TimerHandle handle = ++nextHandle_;
        auto timer = std::make_unique<QTimer>(nullptr);
        timer->setSingleShot(true);
        QTimer* raw = timer.get();
        QObject::connect(raw, &QTimer::timeout, this, [this, handle, fn = std::move(cb)]() {
            auto it = timers_.find(handle);
            std::unique_ptr<QTimer> owned;
            if (it != timers_.end()) {
                owned = std::move(it->second);
                timers_.erase(it);
            }
            if (fn) { fn(); }
        });
        raw->start(delayMs < 0 ? 0 : delayMs);
        timers_.emplace(handle, std::move(timer));
        return handle;
    }

    ports::TimerHandle scheduleRepeating(int intervalMs, std::function<void()> cb) override {
        const ports::TimerHandle handle = ++nextHandle_;
        auto timer = std::make_unique<QTimer>(nullptr);
        timer->setSingleShot(false);
        QTimer* raw = timer.get();
        QObject::connect(raw, &QTimer::timeout, this, [fn = std::move(cb)]() {
            if (fn) { fn(); }
        });
        raw->start(intervalMs < 0 ? 0 : intervalMs);
        timers_.emplace(handle, std::move(timer));
        return handle;
    }

    void cancel(ports::TimerHandle handle) override {
        if (handle == ports::kInvalidTimerHandle) { return; }
        auto it = timers_.find(handle);
        if (it == timers_.end()) { return; }
        if (it->second != nullptr) { it->second->stop(); }
        timers_.erase(it);
    }

    bool isActive(ports::TimerHandle handle) const {
        const auto it = timers_.find(handle);
        return it != timers_.end() && it->second != nullptr && it->second->isActive();
    }

  private:
    ports::TimerHandle nextHandle_ = 0U;
    std::unordered_map<ports::TimerHandle, std::unique_ptr<QTimer>> timers_;
};

} // namespace dish::source
