// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/SleepMonitor.h"

#include <QCoreApplication>
#include <QLoggingCategory>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <powrprof.h>

#include <cstring>
#include <utility>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishSleepMonitor, "dish.sleep")

// GUID_LIDSWITCH_STATE_CHANGE, spelled out so nothing depends on which import
// library happens to define the winnt.h symbol.
constexpr GUID kLidSwitchStateChange = {
    0xba3e0f4d, 0xb817, 0x4094, {0xa2, 0xd1, 0xd5, 0x63, 0x79, 0xe6, 0xa0, 0xf3}};

// GUID_CONSOLE_DISPLAY_STATE.
constexpr GUID kConsoleDisplayState = {
    0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

constexpr UINT kWmWtsSessionChange = 0x02B1U;
constexpr unsigned long long kWtsSessionLock = 0x7ULL;
constexpr unsigned long long kWtsSessionUnlock = 0x8ULL;
constexpr DWORD kNotifyForThisSession = 0UL;

using WtsRegisterFn = BOOL(WINAPI*)(HWND, DWORD);
using WtsUnregisterFn = BOOL(WINAPI*)(HWND);

HMODULE loadWtsApi() noexcept {
    static HMODULE const kMod =
        ::LoadLibraryExW(L"wtsapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return kMod;
}

bool registerWtsSession(HWND hwnd) noexcept {
    HMODULE mod = loadWtsApi();
    if (mod == nullptr) { return false; }
    const FARPROC raw = ::GetProcAddress(mod, "WTSRegisterSessionNotification");
    if (raw == nullptr) { return false; }
    WtsRegisterFn fn = nullptr;
    std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
    return fn(hwnd, kNotifyForThisSession) != FALSE;
}

void unregisterWtsSession(HWND hwnd) noexcept {
    HMODULE mod = loadWtsApi();
    if (mod == nullptr) { return; }
    const FARPROC raw = ::GetProcAddress(mod, "WTSUnRegisterSessionNotification");
    if (raw == nullptr) { return; }
    WtsUnregisterFn fn = nullptr;
    std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
    static_cast<void>(fn(hwnd));
}

constexpr wchar_t kWindowClassName[] = L"DishPowerWindow";

// The DWORD a PBT_POWERSETTINGCHANGE carries for `setting`, or nothing when it is about another
// one or malformed.
std::optional<DWORD> stateOf(const GUID& setting, const void* powerSetting) {
    if (powerSetting == nullptr) { return std::nullopt; }
    const auto* change = static_cast<const POWERBROADCAST_SETTING*>(powerSetting);
    const bool isAboutIt = change->PowerSetting == setting;
    const bool carriesADword = change->DataLength == sizeof(DWORD);
    if (!isAboutIt || !carriesADword) { return std::nullopt; }
    DWORD state = 0;
    std::memcpy(&state, change->Data, sizeof(state));
    return state;
}

LRESULT CALLBACK powerWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* monitor =
        reinterpret_cast<WindowsPowerSleepMonitor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (monitor == nullptr) { return DefWindowProcW(hwnd, message, wParam, lParam); }
    if (message == WM_POWERBROADCAST) {
        monitor->onPowerBroadcast(wParam, lParam);
        return TRUE;
    }
    if (message == kWmWtsSessionChange) {
        monitor->onSessionChange(wParam);
        return TRUE;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// Empty when Windows refused, which is logged and costs only what that registration reports.
void* registered(HPOWERNOTIFY notification, const char* what) {
    const DWORD error = GetLastError();
    if (notification == nullptr) {
        qCWarning(lcDishSleepMonitor)
            << what << "registration failed; it goes unreported:" << error;
    }
    return notification;
}

void unregisterSetting(void*& notification) {
    if (notification == nullptr) { return; }
    UnregisterPowerSettingNotification(static_cast<HPOWERNOTIFY>(notification));
    notification = nullptr;
}

} // namespace

WindowsPowerSleepMonitor::WindowsPowerSleepMonitor(QObject* parent)
    : WindowsPowerSleepMonitor(&hostUsesModernStandby, parent) {}

WindowsPowerSleepMonitor::WindowsPowerSleepMonitor(ModernStandbyProbe modernStandby,
                                                   QObject* parent)
    : SleepMonitor(parent), modernStandby_(std::move(modernStandby)) {}

WindowsPowerSleepMonitor::~WindowsPowerSleepMonitor() { stop(); }

bool WindowsPowerSleepMonitor::hostUsesModernStandby() noexcept {
    SYSTEM_POWER_CAPABILITIES caps{};
    return GetPwrCapabilities(&caps) != FALSE && caps.AoAc != FALSE;
}

void WindowsPowerSleepMonitor::start() {
    if (started_) { return; }
    auto* app = QCoreApplication::instance();
    if (app == nullptr) { return; }
    app->installNativeEventFilter(this);
    openWindow();
    started_ = true;
}

void WindowsPowerSleepMonitor::stop() {
    if (!started_) { return; }
    closeWindow();
    if (auto* app = QCoreApplication::instance()) { app->removeNativeEventFilter(this); }
    started_ = false;
}

// Message-only is enough here, unlike the tray's window: every registration addresses this window
// directly, and the S3 broadcast it would miss reaches Qt's own windows through the filter.
void WindowsPowerSleepMonitor::openWindow() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc;
    std::memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &powerWindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = kWindowClassName;
    const ATOM windowClass = RegisterClassExW(&wc);
    const bool classIsMissing = windowClass == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS;
    if (classIsMissing) {
        qCWarning(lcDishSleepMonitor)
            << "power window class registration failed:" << GetLastError();
        return;
    }
    const HWND window = CreateWindowExW(0, kWindowClassName, L"Dish power", 0, 0, 0, 0, 0,
                                        HWND_MESSAGE, nullptr, instance, nullptr);
    if (window == nullptr) {
        qCWarning(lcDishSleepMonitor) << "power window creation failed:" << GetLastError();
        return;
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    window_ = window;
    suspendNotification_ = registered(
        RegisterSuspendResumeNotification(window, DEVICE_NOTIFY_WINDOW_HANDLE), "suspend");
    lidNotification_ = registered(RegisterPowerSettingNotification(window, &kLidSwitchStateChange,
                                                                   DEVICE_NOTIFY_WINDOW_HANDLE),
                                  "lid switch");
    // Only Modern Standby (AoAc) needs display-on as a wake fallback; on classic S3 sleep,
    // PBT_APMRESUMEAUTOMATIC always arrives and a stray display-on just before sleep would reopen
    // sessions prematurely.
    if (modernStandby_ && modernStandby_()) {
        displayNotification_ =
            registered(RegisterPowerSettingNotification(window, &kConsoleDisplayState,
                                                        DEVICE_NOTIFY_WINDOW_HANDLE),
                       "display state");
    }
    wtsRegistered_ = registerWtsSession(window);
}

void WindowsPowerSleepMonitor::closeWindow() {
    unregisterSetting(displayNotification_);
    unregisterSetting(lidNotification_);
    if (suspendNotification_ != nullptr) {
        UnregisterSuspendResumeNotification(static_cast<HPOWERNOTIFY>(suspendNotification_));
        suspendNotification_ = nullptr;
    }
    if (window_ != nullptr) {
        auto* window = static_cast<HWND>(window_);
        if (wtsRegistered_) {
            unregisterWtsSession(window);
            wtsRegistered_ = false;
        }
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        DestroyWindow(window);
        window_ = nullptr;
    }
}

std::optional<reducer::PowerFact>
WindowsPowerSleepMonitor::powerFactFor(unsigned long long powerEvent, const void* powerSetting) {
    switch (powerEvent) {
    case PBT_APMSUSPEND:
        return reducer::PowerFact::Suspending;
    case PBT_APMRESUMEAUTOMATIC:
    case PBT_APMRESUMESUSPEND:
        return reducer::PowerFact::Resumed;
    case PBT_POWERSETTINGCHANGE:
        break;
    default:
        return std::nullopt;
    }
    const auto display = stateOf(kConsoleDisplayState, powerSetting);
    if (!display.has_value()) { return std::nullopt; }
    switch (*display) {
    case PowerMonitorOff:
        return reducer::PowerFact::DisplayOff;
    case PowerMonitorOn:
        return reducer::PowerFact::DisplayOn;
    default: // dimmed, which is still lit
        return std::nullopt;
    }
}

std::optional<reducer::LidPosition>
WindowsPowerSleepMonitor::lidPositionFor(const void* powerSetting) {
    const auto lid = stateOf(kLidSwitchStateChange, powerSetting);
    if (!lid.has_value()) { return std::nullopt; }
    return reducer::lidPositionFromSwitchState(*lid);
}

std::optional<bool>
WindowsPowerSleepMonitor::sessionChangeLockEdgeFor(unsigned long long wtsEvent) {
    if (wtsEvent == kWtsSessionLock) { return true; }
    if (wtsEvent == kWtsSessionUnlock) { return false; }
    return std::nullopt;
}

void WindowsPowerSleepMonitor::onSessionChange(quintptr wtsEvent) {
    if (const auto locked = sessionChangeLockEdgeFor(wtsEvent)) {
        emit sessionLockedChanged(*locked);
    }
}

void WindowsPowerSleepMonitor::onPowerBroadcast(quintptr powerEvent, qintptr data) {
    const auto* setting = reinterpret_cast<const void*>(data);
    if (const auto fact = powerFactFor(powerEvent, setting)) {
        emit powerChanged(*fact);
        return;
    }
    if (powerEvent != PBT_POWERSETTINGCHANGE) { return; }
    if (const auto lid = lidPositionFor(setting)) { emit lidPositionChanged(*lid); }
}

bool WindowsPowerSleepMonitor::nativeEventFilter(const QByteArray& eventType, void* message,
                                                 qintptr* /*result*/) {
    if (message == nullptr || eventType != "windows_generic_MSG") { return false; }
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message == WM_POWERBROADCAST) { onPowerBroadcast(msg->wParam, msg->lParam); }
    return false;
}

} // namespace dish::source
