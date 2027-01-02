// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What Windows says about the PC's power, its lid and the user's session, one signal per kind of
// fact. It decides nothing: what a power fact means is core/reducer/SleepCycle.h's to say, what the
// lid means is LidSleep.h's, and a lock is not a power fact at all. Abstract so all of that can be
// driven by a fake without a power event; the Windows implementation is below.
//
// A suspend comes by one of two ways, and Dish hears both:
//   - Classic sleep (S3): Windows broadcasts PBT_APMSUSPEND to every top-level window, a hidden one
//     included, and waits about two seconds for the answers.
//   - Modern Standby (S0): nothing is broadcast. Windows pauses desktop programs a few seconds
//     after it told those that asked to be told, with RegisterSuspendResumeNotification
//     (learn.microsoft.com/windows/win32/w8cookbook/desktop-activity-moderator).
// The message is delivered synchronously either way, so what a listener finishes itself before
// returning runs before the PC sleeps — for the S3 broadcast only (Windows does not wait on a
// registered notification, and work queued onto the event loop only runs if the listener pumps it).
// There is no delay lock to hold, unlike logind.

#pragma once

#include "core/reducer/LidSleep.h"
#include "core/reducer/SleepCycle.h"

#include <QAbstractNativeEventFilter>
#include <QByteArray>
#include <QObject>

#include <functional>
#include <optional>

namespace dish::source {

class SleepMonitor : public QObject {
    Q_OBJECT
  public:
    explicit SleepMonitor(QObject* parent = nullptr) : QObject(parent) {}
    ~SleepMonitor() override = default;

    virtual void start() = 0;
    virtual void stop() = 0;

  signals:
    void powerChanged(dish::reducer::PowerFact fact);
    void lidPositionChanged(dish::reducer::LidPosition position);
    void sessionLockedChanged(bool locked);
};

class WindowsPowerSleepMonitor final : public SleepMonitor, public QAbstractNativeEventFilter {
    Q_OBJECT
  public:
    using ModernStandbyProbe = std::function<bool()>;

    explicit WindowsPowerSleepMonitor(QObject* parent = nullptr);
    explicit WindowsPowerSleepMonitor(ModernStandbyProbe modernStandby, QObject* parent = nullptr);
    ~WindowsPowerSleepMonitor() override;

    // Installs / removes the filter on the application and the window with its registrations.
    // Idempotent.
    void start() override;
    void stop() override;

    // Never consumes the message: every window still sees its own broadcast.
    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

    // Both doors land here: the filter (the S3 broadcast to Qt's own windows) and this monitor's
    // window. `data` is the message's lParam.
    void onPowerBroadcast(quintptr powerEvent, qintptr data);
    // WM_WTSSESSION_CHANGE's wParam: a lock (Win+L included) or an unlock (DESK-EDGE-23).
    void onSessionChange(quintptr wtsEvent);

    // The fact a WM_POWERBROADCAST carries, or nothing for the rest (battery and power-source
    // changes and the lid ride the same message). `powerSetting` is read for
    // PBT_POWERSETTINGCHANGE alone. Pure, so the mapping is pinned without a window.
    static std::optional<reducer::PowerFact> powerFactFor(unsigned long long powerEvent,
                                                          const void* powerSetting);

    // WTS_SESSION_LOCK (7) -> true (locked), WTS_SESSION_UNLOCK (8) -> false.
    static std::optional<bool> sessionChangeLockEdgeFor(unsigned long long wtsEvent);

    // The lid position a PBT_POWERSETTINGCHANGE's POWERBROADCAST_SETTING
    // carries, or nothing when the setting is another one or malformed.
    static std::optional<reducer::LidPosition> lidPositionFor(const void* powerSetting);

    // True when Windows reports Modern Standby (Always-On Always-Connected) via GetPwrCapabilities.
    static bool hostUsesModernStandby() noexcept;

    bool isStarted() const { return started_; }
    bool isWatchingSuspends() const { return suspendNotification_ != nullptr; }
    bool isWatchingDisplay() const { return displayNotification_ != nullptr; }

  private:
    void openWindow();
    void closeWindow();

    ModernStandbyProbe modernStandby_;
    bool started_ = false;
    // An HWND and HPOWERNOTIFY handles, kept opaque so this header stays free of
    // <windows.h>.
    void* window_ = nullptr;
    void* suspendNotification_ = nullptr;
    void* lidNotification_ = nullptr;
    void* displayNotification_ = nullptr;
    bool wtsRegistered_ = false;
};

} // namespace dish::source
