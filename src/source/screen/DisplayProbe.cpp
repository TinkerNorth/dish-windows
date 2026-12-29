// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/DisplayProbe.h"

#include "source/screen/ScreenVideoDecoder.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <audioclient.h>
#include <cwchar>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#endif

namespace dish::source::screen {

namespace {

void populateFromQtScreen(const QScreen* screen, dish::screen::DisplayProbeInfo& out) noexcept {
    if (screen == nullptr) { return; }
    const QSize size = screen->size();
    const qreal dpr = std::max<qreal>(1.0, screen->devicePixelRatio());
    const int physW = static_cast<int>(std::lround(static_cast<double>(size.width()) * dpr));
    const int physH = static_cast<int>(std::lround(static_cast<double>(size.height()) * dpr));
    if (physW >= 640 && physH >= 360) {
        out.width = physW;
        out.height = physH;
    }
    const double rate = screen->refreshRate();
    if (rate >= 24.0 && rate <= 500.0) {
        out.refreshRateX100 = static_cast<int>(std::lround(rate * 100.0));
        out.refreshHz = std::clamp(static_cast<int>(std::lround(rate)), 30, 360);
    }
}

#ifdef _WIN32
bool probeWin32DisplayConfig(const wchar_t* gdiDeviceName,
                             dish::screen::DisplayProbeInfo& out) noexcept {
    if (gdiDeviceName == nullptr || gdiDeviceName[0] == L'\0') { return false; }

    try {
        constexpr int kMaxDisplayConfigAttempts = 3;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> modes;
        LONG queryRes = ERROR_GEN_FAILURE;
        for (int attempt = 0; attempt < kMaxDisplayConfigAttempts; ++attempt) {
            UINT32 pathCount = 0U;
            UINT32 modeCount = 0U;
            if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) !=
                    ERROR_SUCCESS ||
                pathCount == 0U) {
                return false;
            }
            paths.resize(pathCount);
            modes.resize(modeCount);
            queryRes = ::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                            &modeCount, modes.data(), nullptr);
            if (queryRes == ERROR_SUCCESS) {
                paths.resize(pathCount);
                break;
            }
            if (queryRes != ERROR_INSUFFICIENT_BUFFER) { return false; }
        }
        if (queryRes != ERROR_SUCCESS) { return false; }

        for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName;
            std::memset(&srcName, 0, sizeof(srcName));
            srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            srcName.header.size = sizeof(DISPLAYCONFIG_SOURCE_DEVICE_NAME);
            srcName.header.adapterId = path.sourceInfo.adapterId;
            srcName.header.id = path.sourceInfo.id;
            if (::DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS) { continue; }
            if (std::wcscmp(srcName.viewGdiDeviceName, gdiDeviceName) != 0) { continue; }

            const UINT32 num = path.targetInfo.refreshRate.Numerator;
            const UINT32 den = path.targetInfo.refreshRate.Denominator;
            if (num > 0U && den > 0U) {
                const double exactHz = static_cast<double>(num) / static_cast<double>(den);
                if (exactHz >= 24.0 && exactHz <= 500.0) {
                    out.refreshRateX100 = static_cast<int>(std::lround(exactHz * 100.0));
                    out.refreshHz = std::clamp(static_cast<int>(std::lround(exactHz)), 30, 360);
                }
            }

            DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO colorInfo;
            std::memset(&colorInfo, 0, sizeof(colorInfo));
            colorInfo.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
            colorInfo.header.size = sizeof(DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO);
            colorInfo.header.adapterId = path.targetInfo.adapterId;
            colorInfo.header.id = path.targetInfo.id;
            if (::DisplayConfigGetDeviceInfo(&colorInfo.header) == ERROR_SUCCESS) {
                if (colorInfo.advancedColorSupported != 0U) { out.hdrCapable = true; }
                if (colorInfo.advancedColorEnabled != 0U) {
                    out.hdrActive = true;
                    out.hdrCapable = true;
                }
            }
            return true;
        }
        return false;
    } catch (...) {
        // Keep previously gathered monitor geometry on transient allocation failure.
        return false;
    }
}
#endif

} // namespace

int probeWasapiDefaultAudioChannels() noexcept {
#ifdef _WIN32
    const HRESULT coHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comOwned = SUCCEEDED(coHr);
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) { return 2; }

    int channels = 2;
    {
        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        if (SUCCEEDED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                         IID_PPV_ARGS(&enumerator))) &&
            enumerator != nullptr) {
            Microsoft::WRL::ComPtr<IMMDevice> device;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
                device != nullptr) {
                Microsoft::WRL::ComPtr<IAudioClient> client;
                if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                               reinterpret_cast<void**>(client.GetAddressOf()))) &&
                    client != nullptr) {
                    WAVEFORMATEX* mixFormat = nullptr;
                    if (SUCCEEDED(client->GetMixFormat(&mixFormat)) && mixFormat != nullptr) {
                        channels = dish::screen::clampAudioChannelCount(
                            static_cast<int>(mixFormat->nChannels));
                        ::CoTaskMemFree(mixFormat);
                    }
                }
            }
        }
    }

    if (comOwned) { ::CoUninitialize(); }
    return channels;
#else
    return 2;
#endif
}

dish::screen::DisplayProbeInfo probeTargetDisplay(void* hwnd) noexcept {
    dish::screen::DisplayProbeInfo info{};

    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr) {
        populateFromQtScreen(QGuiApplication::primaryScreen(), info);
    }

#ifdef _WIN32
    HMONITOR targetMon = nullptr;
    if (hwnd != nullptr && ::IsWindow(static_cast<HWND>(hwnd)) != FALSE) {
        targetMon = ::MonitorFromWindow(static_cast<HWND>(hwnd), MONITOR_DEFAULTTONEAREST);
    }
    if (targetMon == nullptr) {
        targetMon = ::MonitorFromPoint(POINT{0L, 0L}, MONITOR_DEFAULTTOPRIMARY);
    }
    if (targetMon != nullptr) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (::GetMonitorInfoW(targetMon, &mi) != FALSE) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (::EnumDisplaySettingsExW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm, 0U) != FALSE) {
                if (dm.dmPelsWidth >= 640U && dm.dmPelsHeight >= 360U) {
                    info.width = static_cast<int>(dm.dmPelsWidth);
                    info.height = static_cast<int>(dm.dmPelsHeight);
                }
                if (dm.dmDisplayFrequency >= 24U && dm.dmDisplayFrequency <= 500U) {
                    info.refreshHz = std::clamp(static_cast<int>(dm.dmDisplayFrequency), 30, 360);
                    info.refreshRateX100 = info.refreshHz * 100;
                }
            }
            static_cast<void>(probeWin32DisplayConfig(mi.szDevice, info));
        }
    }
#else
    static_cast<void>(hwnd);
#endif

    const DisplayHdrCapabilities dxgiHdr = probeDisplayHdr10(hwnd);
    if (dxgiHdr.hdrActive) {
        info.hdrActive = true;
        info.hdrCapable = true;
    }
    if (dxgiHdr.maxLuminanceNits > 0) { info.maxLuminanceNits = dxgiHdr.maxLuminanceNits; }
    info.audioChannels = probeWasapiDefaultAudioChannels();
    return info;
}

dish::screen::DisplayProbeInfo probeDisplayForWindow(const QWindow* window) noexcept {
    void* hwnd = nullptr;
    if (window != nullptr && window->handle() != nullptr) {
        hwnd = reinterpret_cast<void*>(window->winId());
    }
    dish::screen::DisplayProbeInfo info = probeTargetDisplay(hwnd);
    if (window != nullptr && hwnd == nullptr && window->screen() != nullptr) {
        populateFromQtScreen(window->screen(), info);
    }
    return info;
}

bool probePrimaryDisplayIsInternalPanel() noexcept {
#ifdef _WIN32
    HMONITOR primMon = ::MonitorFromPoint(POINT{0L, 0L}, MONITOR_DEFAULTTOPRIMARY);
    if (primMon == nullptr) { return true; }
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (::GetMonitorInfoW(primMon, &mi) == FALSE) { return true; }
    try {
        UINT32 pathCount = 0U;
        UINT32 modeCount = 0U;
        if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) !=
                ERROR_SUCCESS ||
            pathCount == 0U) {
            return true;
        }
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        if (::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount,
                                 modes.data(), nullptr) != ERROR_SUCCESS) {
            return true;
        }
        paths.resize(pathCount);
        for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName;
            std::memset(&srcName, 0, sizeof(srcName));
            srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            srcName.header.size = sizeof(DISPLAYCONFIG_SOURCE_DEVICE_NAME);
            srcName.header.adapterId = path.sourceInfo.adapterId;
            srcName.header.id = path.sourceInfo.id;
            if (::DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS) { continue; }
            if (std::wcscmp(srcName.viewGdiDeviceName, mi.szDevice) != 0) { continue; }
            const auto tech = static_cast<std::uint32_t>(path.targetInfo.outputTechnology);
            return tech == static_cast<std::uint32_t>(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL) ||
                   tech == static_cast<std::uint32_t>(
                               DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED) ||
                   tech == static_cast<std::uint32_t>(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS);
        }
    } catch (...) { return true; }
#endif
    return true;
}

} // namespace dish::source::screen
