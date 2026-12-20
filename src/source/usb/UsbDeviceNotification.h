// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Event-driven Win32 device interface watcher for HID and WASAPI audio arrival
// and removal. Runs a message-only window (HWND_MESSAGE) registered via
// RegisterDeviceNotificationW so arrival/removal events are delivered even
// while Dish is hidden in the system tray, eliminating unconditional 1 Hz
// SetupAPI/WASAPI polling on the GUI thread.

#pragma once

#include <QObject>

#include <array>
#include <cstdint>

class QTimer;

namespace dish::source::usb {

class UsbDeviceNotification : public QObject {
    Q_OBJECT
  public:
    static constexpr int kDebounceMs = 150;

    explicit UsbDeviceNotification(QObject* parent = nullptr);
    ~UsbDeviceNotification() override;

    UsbDeviceNotification(const UsbDeviceNotification&) = delete;
    UsbDeviceNotification& operator=(const UsbDeviceNotification&) = delete;
    UsbDeviceNotification(UsbDeviceNotification&&) = delete;
    UsbDeviceNotification& operator=(UsbDeviceNotification&&) = delete;

    // Registers the HID and audio interface notifications. Returns true when
    // the HID interface registration succeeded (no polling fallback needed).
    bool start();
    void stop();

    bool isHidRegistered() const { return hidRegistered_; }

    // Called from the window procedure on WM_DEVICECHANGE. Exposed for tests
    // and the file-local WndProc trampoline.
    void onDeviceChange(std::uintptr_t eventType, std::intptr_t data);

  signals:
    // Emitted once after a debounced burst of HID arrival/removal events.
    void hidDevicesChanged();
    // Emitted once after a debounced burst of audio render/capture endpoint events.
    void audioDevicesChanged();

  private:
    void scheduleHidNotify();
    void scheduleAudioNotify();

    bool started_ = false;
    bool hidRegistered_ = false;
    void* window_ = nullptr; // HWND (kept opaque so <windows.h> stays out of the header)
    std::array<void*, 3> notifications_{}; // HDEVNOTIFY handles (HID, audio render, audio capture)
    QTimer* hidDebounceTimer_ = nullptr;
    QTimer* audioDebounceTimer_ = nullptr;
};

} // namespace dish::source::usb
