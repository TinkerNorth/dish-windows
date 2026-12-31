// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Carries the PC's power facts into the sleep machine and its effects out to one
// sink, and remembers the lid across a sleep so a stream that a lid-closed sleep
// paused is announced once after the resume. The sink applies the whole effect,
// in its own order.

#pragma once

#include "core/reducer/LidSleep.h"
#include "core/reducer/SleepCycle.h"

#include <QObject>

#include <functional>

namespace dish::source {
class SleepMonitor;
}

namespace dish::composer {

class SleepCoordinator : public QObject {
    Q_OBJECT
  public:
    using EffectSink = std::function<void(reducer::SleepEffect)>;
    // Whether a slot is streaming, read as the sleep begins and before the
    // teardown closes it. An empty probe reads as nothing streaming.
    using StreamingProbe = std::function<bool()>;

    SleepCoordinator(source::SleepMonitor* monitor, EffectSink sink,
                     StreamingProbe isStreaming = {}, QObject* parent = nullptr);
    ~SleepCoordinator() override = default;

    reducer::SleepPhase phase() const { return phase_; }
    reducer::LidPosition lid() const { return lid_.lid; }

  signals:
    // Once per resume, after a sleep that began (or went on) with the lid
    // closed while a slot was streaming.
    void pausedWhileLidClosed();

  private:
    void onPowerChanged(reducer::PowerFact fact);
    void onLidPositionChanged(reducer::LidPosition position);
    void announce(reducer::LidNotice notice);

    EffectSink sink_;
    StreamingProbe isStreaming_;
    reducer::SleepPhase phase_ = reducer::SleepPhase::Awake;
    reducer::LidSleepState lid_;
};

} // namespace dish::composer
