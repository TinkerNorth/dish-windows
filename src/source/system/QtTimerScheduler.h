// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Production Qt6::Core implementation of dish::ports::ITimerScheduler using QTimer.
// Uses stop() + disconnect() + deleteLater() so a QTimer is never synchronously
// destroyed while emitting its own timeout() signal.

#pragma once

#include "core/ports/IClock.h"

#include <QObject>
#include <QTimer>

#include <unordered_map>
#include <utility>

namespace dish::source {

class QtTimerScheduler final : public QObject, public ports::ITimerScheduler {
    Q_OBJECT

  public:
    explicit QtTimerScheduler(QObject* parent = nullptr) : QObject(parent) {}

    ~QtTimerScheduler() override {
        for (auto& [handle, timer] : timers_) { retireTimer(timer); }
        timers_.clear();
    }

    ports::TimerHandle scheduleOnce(int delayMs, std::function<void()> cb) override {
        const ports::TimerHandle handle = ++nextHandle_;
        auto* raw = new QTimer(this);
        raw->setSingleShot(true);
        timers_.emplace(handle, raw);
        QObject::connect(raw, &QTimer::timeout, this, [this, handle, fn = std::move(cb)]() mutable {
            // Move callback to the stack BEFORE disconnecting the timer, since
            // disconnect() destroys the QSlotObject owning lambda captures.
            auto callback = std::move(fn);
            if (const auto it = timers_.find(handle); it != timers_.end()) {
                QTimer* t = it->second;
                timers_.erase(it);
                retireTimer(t);
            }
            if (callback) { callback(); }
        });
        raw->start(delayMs < 0 ? 0 : delayMs);
        return handle;
    }

    ports::TimerHandle scheduleRepeating(int intervalMs, std::function<void()> cb) override {
        const ports::TimerHandle handle = ++nextHandle_;
        auto* raw = new QTimer(this);
        raw->setSingleShot(false);
        timers_.emplace(handle, raw);
        QObject::connect(raw, &QTimer::timeout, this, [fn = std::move(cb)]() {
            // Keep a stack copy alive in case the callback cancels this repeating timer
            // (which disconnects and destroys the QSlotObject holding `fn`).
            const auto callback = fn;
            if (callback) { callback(); }
        });
        raw->start(intervalMs < 0 ? 0 : intervalMs);
        return handle;
    }

    void cancel(ports::TimerHandle handle) override {
        if (handle == ports::kInvalidTimerHandle) { return; }
        const auto it = timers_.find(handle);
        if (it == timers_.end()) { return; }
        QTimer* t = it->second;
        timers_.erase(it);
        retireTimer(t);
    }

    bool isActive(ports::TimerHandle handle) const {
        const auto it = timers_.find(handle);
        return it != timers_.end() && it->second != nullptr && it->second->isActive();
    }

  private:
    static void retireTimer(QTimer* timer) {
        if (timer == nullptr) { return; }
        timer->stop();
        timer->disconnect();
        timer->deleteLater();
    }

    ports::TimerHandle nextHandle_ = 0U;
    std::unordered_map<ports::TimerHandle, QTimer*> timers_;
};

} // namespace dish::source
