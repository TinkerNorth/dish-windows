// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Encodes and dispatches Play-window remote keyboard shortcuts, virtual
// keyboard UTF-8 text, absolute desktop pointer events, and clipboard chunks
// across both Satellite Protocol 7 and Moonlight control channels.
// Pure Qt6::Core: zero QGuiApplication/QClipboard/QVariant*.

#pragma once

#include "core/model/Protocol7Wire.h"

#include <QByteArray>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace dish::composer {

struct RemoteInputTransport {
    std::function<bool()> isMoonlightActive;
    // Moonlight callbacks
    std::function<void(bool down, std::uint16_t vk, std::uint8_t mlMods)> sendMoonlightKey;
    std::function<void(const std::uint8_t* data, std::size_t len)> sendMoonlightUtf8Text;
    std::function<void(std::int16_t x, std::int16_t y, std::int16_t refW, std::int16_t refH)>
        sendMoonlightMouseAbs;
    std::function<void(bool down, std::uint8_t mlButton)> sendMoonlightMouseButton;
    std::function<void(std::int16_t clicks)> sendMoonlightScrollV;
    std::function<void(std::int16_t clicks)> sendMoonlightScrollH;
    // Satellite Protocol 7 callbacks
    std::function<void(const proto7::KeyboardEvent& ev)> sendSatelliteKey;
    std::function<void(std::uint16_t seq, const std::uint8_t* data, std::size_t len)>
        sendSatelliteText;
    std::function<void(const proto7::PointerAbsEvent& ev)> sendSatellitePointerAbs;
    std::function<void(const proto7::ClipboardChunk& chunk)> sendSatelliteClipboard;
};

class DesktopRemoteInputCoordinator {
  public:
    explicit DesktopRemoteInputCoordinator(RemoteInputTransport transport = {});

    void setTransport(RemoteInputTransport transport) { transport_ = std::move(transport); }
    void resetMoonlightButtons() noexcept { mlAbsButtons_ = 0U; }

    bool sendSpecialKey(const QString& token);
    void sendVirtualKeyboardText(const QString& text);
    void sendDesktopPointerAbs(double normX, double normY, int buttons, int wheelV, int wheelH,
                               bool hasMove, bool hasButtons, bool hasScroll);
    void sendClipboardText(const QString& text);

    std::uint16_t keyboardSeq() const noexcept { return kbdSeq_; }
    std::uint16_t absPointerSeq() const noexcept { return absPtrSeq_; }

  private:
    RemoteInputTransport transport_;
    std::uint16_t kbdSeq_ = 0U;
    std::uint16_t absPtrSeq_ = 0U;
    std::uint8_t mlAbsButtons_ = 0U;
};

} // namespace dish::composer
