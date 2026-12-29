// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Target-monitor display & WASAPI audio channel probe for D-103 "Auto (Max
// display)" resolution, fractional refresh rate, HDR10 capability vs active
// state, and surround output channels. Zero mutexes; safe on any Windows or
// headless CI host.

#pragma once

#include "core/screen/StreamQuickSettings.h"

class QWindow;

namespace dish::source::screen {

// Probes the display containing `hwnd` (or the primary display when `hwnd ==
// nullptr`): physical pixel width/height (via EnumDisplaySettingsExW /
// QScreen* size * dpr), exact fractional refreshRateX100 (via
// QueryDisplayConfig), HDR10 capable vs active status (via
// DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO + IDXGIOutput6::GetDesc1), and WASAPI
// default console render endpoint channel count (clamped to 2 / 6 / 8).
dish::screen::DisplayProbeInfo probeTargetDisplay(void* hwnd = nullptr) noexcept;

// Convenience overload extracting the native HWND / QScreen from a QWindow.
dish::screen::DisplayProbeInfo probeDisplayForWindow(const QWindow* window) noexcept;

// Queries the default Windows console audio render endpoint's shared-mode mix
// channel count via WASAPI IAudioClient::GetMixFormat(), clamped to 2, 6, or 8.
int probeWasapiDefaultAudioChannels() noexcept;

// True when Windows DisplayConfig reports the primary active monitor is an
// internal/embedded panel (eDP / LVDS / internal), false when docked to an
// external HDMI/DP monitor so Handheld Mode does not engage on a desktop TV.
bool probePrimaryDisplayIsInternalPanel() noexcept;

} // namespace dish::source::screen
