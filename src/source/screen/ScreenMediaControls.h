// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Windows System Media Transport Controls (SMTC) integration for Protocol 6
// "Sound here" alone. Active only while this PC holds sound without showing
// the picture: displays "PC sound" (never the PC's name), wires Pause/Stop ->
// POST /api/screen {"audio":"none"}, and Play -> POST /api/screen {"audio":"self"}.

#pragma once

#include <functional>
#include <memory>
#include <string>

namespace dish::source::screen {

class ScreenMediaControls {
  public:
    using ActionCallback = std::function<void()>;

    ScreenMediaControls();
    ~ScreenMediaControls();

    ScreenMediaControls(const ScreenMediaControls&) = delete;
    ScreenMediaControls& operator=(const ScreenMediaControls&) = delete;

    // Binds to the application's top-level HWND. Passing nullptr detaches and
    // clears any active SMTC registration.
    bool attachWindow(void* hwnd, ActionCallback onPlayRequested, ActionCallback onPauseRequested);
    void detach();

    // Updates SMTC visibility and playback state.
    // `soundAloneActive` must be true ONLY when holding Sound here without a
    // live picture; `title` defaults to L"PC sound" (never the remote PC name).
    void setState(bool soundAloneActive, bool playing, const std::wstring& title = L"PC sound");

    bool isAttached() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dish::source::screen
