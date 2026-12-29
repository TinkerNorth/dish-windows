// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure zero-Qt monotonic clock and timer scheduler ports for dish_pure_core
// and dish_composer coordinators, enabling deterministic < 1 ms unit tests
// without real QTimer wall-clock waits.

#pragma once

#include <chrono>
#include <cstdint>
#include <functional>

namespace dish::ports {

using TimerHandle = std::uint64_t;
inline constexpr TimerHandle kInvalidTimerHandle = 0U;

class IClock {
  public:
    virtual ~IClock() = default;
    virtual std::int64_t nowMs() const noexcept = 0;
    virtual std::uint64_t steadyNowUs() const noexcept = 0;
};

class SystemClock final : public IClock {
  public:
    std::int64_t nowMs() const noexcept override {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    std::uint64_t steadyNowUs() const noexcept override {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
    }
};

class ITimerScheduler {
  public:
    virtual ~ITimerScheduler() = default;
    virtual TimerHandle scheduleOnce(int delayMs, std::function<void()> cb) = 0;
    virtual TimerHandle scheduleRepeating(int intervalMs, std::function<void()> cb) = 0;
    virtual void cancel(TimerHandle handle) = 0;
};

} // namespace dish::ports
