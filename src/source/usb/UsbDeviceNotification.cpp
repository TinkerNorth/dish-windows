// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/usb/UsbDeviceNotification.h"

#include <QLoggingCategory>
#include <QTimer>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dbt.h>

#include <cstring>

namespace dish::source::usb {

namespace {

Q_LOGGING_CATEGORY(lcDishUsbNotify, "dish.usb.notify")

// GUID_DEVINTERFACE_HID ({4D1E55B2-F16F-11CF-88CB-001111000030})
constexpr GUID kHidInterfaceGuid = {
    0x4D1E55B2U, 0xF16FU, 0x11CFU, {0x88U, 0xCBU, 0x00U, 0x11U, 0x11U, 0x00U, 0x00U, 0x30U}};

// DEVINTERFACE_AUDIO_RENDER ({E6327CAD-DCEC-4949-AE8A-991E976A79D2})
constexpr GUID kAudioRenderGuid = {
    0xE6327CADU, 0xDCECU, 0x4949U, {0xAEU, 0x8AU, 0x99U, 0x1EU, 0x97U, 0x6AU, 0x79U, 0xD2U}};

// DEVINTERFACE_AUDIO_CAPTURE ({2EEF81BE-33FA-4800-9670-1CD474972E3F})
constexpr GUID kAudioCaptureGuid = {
    0x2EEF81BEU, 0x33FAU, 0x4800U, {0x96U, 0x70U, 0x1CU, 0xD4U, 0x74U, 0x97U, 0x2EU, 0x3FU}};

constexpr wchar_t kNotifyWindowClassName[] = L"DishUsbDeviceNotifyWindow";

bool guidEquals(const GUID& a, const GUID& b) {
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

HDEVNOTIFY registerInterface(HWND window, const GUID& classGuid) {
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = classGuid;
    return RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
}

LRESULT CALLBACK deviceNotifyWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* watcher =
        reinterpret_cast<UsbDeviceNotification*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message != WM_DEVICECHANGE || watcher == nullptr) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    watcher->onDeviceChange(static_cast<std::uintptr_t>(wParam),
                            static_cast<std::intptr_t>(lParam));
    return TRUE;
}

} // namespace

UsbDeviceNotification::UsbDeviceNotification(QObject* parent) : QObject(parent) {
    hidDebounceTimer_ = new QTimer(this);
    hidDebounceTimer_->setSingleShot(true);
    hidDebounceTimer_->setInterval(kDebounceMs);
    QObject::connect(hidDebounceTimer_, &QTimer::timeout, this,
                     &UsbDeviceNotification::hidDevicesChanged);

    audioDebounceTimer_ = new QTimer(this);
    audioDebounceTimer_->setSingleShot(true);
    audioDebounceTimer_->setInterval(kDebounceMs);
    QObject::connect(audioDebounceTimer_, &QTimer::timeout, this,
                     &UsbDeviceNotification::audioDevicesChanged);
}

UsbDeviceNotification::~UsbDeviceNotification() { stop(); }

bool UsbDeviceNotification::start() {
    if (started_) { return hidRegistered_; }
    started_ = true;

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &deviceNotifyWindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = kNotifyWindowClassName;
    const ATOM windowClass = RegisterClassExW(&wc);
    const bool classMissing = windowClass == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS;
    if (classMissing) {
        qCWarning(lcDishUsbNotify)
            << "device notify window class registration failed:" << GetLastError();
        return false;
    }

    const HWND window = CreateWindowExW(0, kNotifyWindowClassName, L"Dish device notify", 0, 0, 0,
                                        0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    if (window == nullptr) {
        qCWarning(lcDishUsbNotify) << "device notify window creation failed:" << GetLastError();
        return false;
    }

    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    window_ = window;

    notifications_[0] = registerInterface(window, kHidInterfaceGuid);
    hidRegistered_ = notifications_[0] != nullptr;
    if (!hidRegistered_) {
        qCWarning(lcDishUsbNotify)
            << "HID device notification registration failed:" << GetLastError();
    }

    notifications_[1] = registerInterface(window, kAudioRenderGuid);
    notifications_[2] = registerInterface(window, kAudioCaptureGuid);
    if (notifications_[1] == nullptr || notifications_[2] == nullptr) {
        qCWarning(lcDishUsbNotify)
            << "audio endpoint notification registration partially failed:" << GetLastError();
    }

    return hidRegistered_;
}

void UsbDeviceNotification::stop() {
    if (!started_) { return; }
    hidDebounceTimer_->stop();
    audioDebounceTimer_->stop();
    for (void*& handle : notifications_) {
        if (handle != nullptr) {
            UnregisterDeviceNotification(static_cast<HDEVNOTIFY>(handle));
            handle = nullptr;
        }
    }
    if (window_ != nullptr) {
        auto* window = static_cast<HWND>(window_);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        DestroyWindow(window);
        window_ = nullptr;
    }
    hidRegistered_ = false;
    started_ = false;
}

void UsbDeviceNotification::onDeviceChange(std::uintptr_t eventType, std::intptr_t data) {
    if (eventType != DBT_DEVICEARRIVAL && eventType != DBT_DEVICEREMOVECOMPLETE) { return; }
    const auto* hdr = reinterpret_cast<const DEV_BROADCAST_HDR*>(data);
    if (hdr == nullptr || hdr->dbch_devicetype != DBT_DEVTYP_DEVICEINTERFACE ||
        hdr->dbch_size < sizeof(DEV_BROADCAST_DEVICEINTERFACE_W)) {
        return;
    }
    const auto* iface = reinterpret_cast<const DEV_BROADCAST_DEVICEINTERFACE_W*>(hdr);
    if (guidEquals(iface->dbcc_classguid, kHidInterfaceGuid)) {
        scheduleHidNotify();
        return;
    }
    if (guidEquals(iface->dbcc_classguid, kAudioRenderGuid) ||
        guidEquals(iface->dbcc_classguid, kAudioCaptureGuid)) {
        scheduleAudioNotify();
    }
}

void UsbDeviceNotification::scheduleHidNotify() { hidDebounceTimer_->start(); }

void UsbDeviceNotification::scheduleAudioNotify() { audioDebounceTimer_->start(); }

} // namespace dish::source::usb
