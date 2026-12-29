// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "core/ports/IClock.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace dish::test {

class FakeClock final : public dish::ports::IClock {
  public:
    explicit FakeClock(std::int64_t initialMs = 100'000, std::uint64_t initialUs = 1'000'000ULL)
        : nowMs_(initialMs), steadyUs_(initialUs) {}

    std::int64_t nowMs() const noexcept override { return nowMs_; }
    std::uint64_t steadyNowUs() const noexcept override { return steadyUs_; }

    void setNowMs(std::int64_t ms) noexcept { nowMs_ = ms; }
    void setSteadyNowUs(std::uint64_t us) noexcept { steadyUs_ = us; }
    void advanceMs(std::int64_t deltaMs) noexcept {
        nowMs_ += deltaMs;
        if (deltaMs > 0) { steadyUs_ += static_cast<std::uint64_t>(deltaMs) * 1'000ULL; }
    }
    void advanceUs(std::uint64_t deltaUs) noexcept {
        steadyUs_ += deltaUs;
        nowMs_ += static_cast<std::int64_t>(deltaUs / 1'000ULL);
    }

  private:
    std::int64_t nowMs_ = 0;
    std::uint64_t steadyUs_ = 0ULL;
};

class FakeTimerScheduler final : public dish::ports::ITimerScheduler {
  public:
    explicit FakeTimerScheduler(FakeClock* clock = nullptr) : clock_(clock) {}

    dish::ports::TimerHandle scheduleOnce(int delayMs, std::function<void()> cb) override {
        return insert(delayMs, false, std::move(cb));
    }

    dish::ports::TimerHandle scheduleRepeating(int intervalMs, std::function<void()> cb) override {
        return insert(intervalMs, true, std::move(cb));
    }

    void cancel(dish::ports::TimerHandle handle) override { timers_.erase(handle); }

    bool isActive(dish::ports::TimerHandle handle) const noexcept {
        return timers_.find(handle) != timers_.end();
    }

    std::size_t activeCount() const noexcept { return timers_.size(); }

    void fireHandle(dish::ports::TimerHandle handle) {
        auto it = timers_.find(handle);
        if (it == timers_.end()) { return; }
        auto cb = it->second.cb;
        if (!it->second.repeating) {
            timers_.erase(it);
        } else {
            it->second.dueMs = nowMs() + it->second.intervalMs;
        }
        if (cb) { cb(); }
    }

    int fireAllDue() {
        int fired = 0;
        for (;;) {
            std::vector<dish::ports::TimerHandle> due;
            const std::int64_t cur = nowMs();
            for (const auto& [h, entry] : timers_) {
                if (entry.dueMs <= cur) { due.push_back(h); }
            }
            if (due.empty()) { break; }
            for (const auto h : due) {
                if (timers_.find(h) != timers_.end()) {
                    fireHandle(h);
                    ++fired;
                }
            }
        }
        return fired;
    }

    void fireAllRepeatingOnce() {
        std::vector<dish::ports::TimerHandle> ids;
        for (const auto& [h, e] : timers_) {
            if (e.repeating) { ids.push_back(h); }
        }
        for (const auto h : ids) { fireHandle(h); }
    }

  private:
    struct Entry {
        int intervalMs = 0;
        std::int64_t dueMs = 0;
        bool repeating = false;
        std::function<void()> cb;
    };

    std::int64_t nowMs() const noexcept { return clock_ != nullptr ? clock_->nowMs() : 0; }

    dish::ports::TimerHandle insert(int delayMs, bool repeating, std::function<void()> cb) {
        const auto h = nextHandle_++;
        const int clamped = std::max(0, delayMs);
        timers_.emplace(h, Entry{clamped, nowMs() + clamped, repeating, std::move(cb)});
        return h;
    }

    FakeClock* clock_ = nullptr;
    dish::ports::TimerHandle nextHandle_ = 1U;
    std::map<dish::ports::TimerHandle, Entry> timers_;
};

} // namespace dish::test
