// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/DesktopRemoteInputCoordinator.h"

#include "core/input/SpecialKeyMap.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightControl.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace dish::composer {

DesktopRemoteInputCoordinator::DesktopRemoteInputCoordinator(RemoteInputTransport transport)
    : transport_(std::move(transport)) {}

bool DesktopRemoteInputCoordinator::sendSpecialKey(const QString& token) {
    const auto mapping = input::lookupSpecialKey(token.toStdString());
    if (!mapping.has_value()) { return false; }

    const bool mlActive = transport_.isMoonlightActive && transport_.isMoonlightActive();
    if (mlActive) {
        if (!transport_.sendMoonlightKey) { return true; }
        const std::uint16_t vk = moonlight::usbHidToWin32Vk(mapping->hidUsage);
        if (vk != 0U) {
            const std::uint8_t mlMods = input::proto7ModsToMoonlightMods(mapping->proto7Mods);
            transport_.sendMoonlightKey(true, vk, mlMods);
            transport_.sendMoonlightKey(false, vk, 0U);
        }
        return true;
    }

    if (!transport_.sendSatelliteKey) { return true; }
    proto7::KeyboardEvent down{};
    down.seq = ++kbdSeq_;
    down.hidUsage = mapping->hidUsage;
    down.modifiers = mapping->proto7Mods;
    down.flags = proto7::kKeyFlagDown;
    transport_.sendSatelliteKey(down);

    proto7::KeyboardEvent up = down;
    up.seq = ++kbdSeq_;
    up.modifiers = 0U;
    up.flags = 0U;
    transport_.sendSatelliteKey(up);
    return true;
}

void DesktopRemoteInputCoordinator::sendVirtualKeyboardText(const QString& text) {
    if (text.isEmpty()) { return; }
    const QByteArray utf8 = text.toUtf8();
    const bool mlActive = transport_.isMoonlightActive && transport_.isMoonlightActive();
    if (mlActive) {
        if (!transport_.sendMoonlightUtf8Text) { return; }
        std::size_t off = 0U;
        const auto total = static_cast<std::size_t>(utf8.size());
        while (off < total) {
            const std::size_t chunk = std::min(total - off, moonlight::kUtf8TextMaxBytes);
            transport_.sendMoonlightUtf8Text(
                reinterpret_cast<const std::uint8_t*>(utf8.constData() + off), chunk);
            off += chunk;
        }
        return;
    }

    if (transport_.sendSatelliteText) {
        transport_.sendSatelliteText(++kbdSeq_,
                                     reinterpret_cast<const std::uint8_t*>(utf8.constData()),
                                     static_cast<std::size_t>(utf8.size()));
    }
}

void DesktopRemoteInputCoordinator::sendDesktopPointerAbs(double normX, double normY, int buttons,
                                                          int wheelV, int wheelH, bool hasMove,
                                                          bool hasButtons, bool hasScroll) {
    const auto clampedBtns = static_cast<std::uint8_t>(static_cast<unsigned int>(buttons) & 0x1FU);
    const auto wv = static_cast<std::int16_t>(std::clamp(wheelV, -32768, 32767));
    const auto wh = static_cast<std::int16_t>(std::clamp(wheelH, -32768, 32767));

    const bool mlActive = transport_.isMoonlightActive && transport_.isMoonlightActive();
    if (mlActive) {
        if (hasMove && transport_.sendMoonlightMouseAbs) {
            const auto mx =
                static_cast<std::int16_t>(std::lround(std::clamp(normX, 0.0, 1.0) * 32767.0));
            const auto my =
                static_cast<std::int16_t>(std::lround(std::clamp(normY, 0.0, 1.0) * 32767.0));
            transport_.sendMoonlightMouseAbs(mx, my, 32767, 32767);
        }
        if (hasButtons && transport_.sendMoonlightMouseButton) {
            const auto diff = input::diffPointerButtonsToMoonlight(mlAbsButtons_, clampedBtns);
            for (std::size_t i = 0; i < diff.count; ++i) {
                transport_.sendMoonlightMouseButton(diff.changes[i].down,
                                                    diff.changes[i].moonlightButton);
            }
            mlAbsButtons_ = clampedBtns;
        }
        if (hasScroll) {
            if (wv != 0 && transport_.sendMoonlightScrollV) { transport_.sendMoonlightScrollV(wv); }
            if (wh != 0 && transport_.sendMoonlightScrollH) { transport_.sendMoonlightScrollH(wh); }
        }
        return;
    }

    if (!transport_.sendSatellitePointerAbs) { return; }
    proto7::PointerAbsEvent ev{};
    ev.seq = ++absPtrSeq_;
    ev.normX = static_cast<std::uint16_t>(std::lround(std::clamp(normX, 0.0, 1.0) * 65535.0));
    ev.normY = static_cast<std::uint16_t>(std::lround(std::clamp(normY, 0.0, 1.0) * 65535.0));
    ev.buttons = clampedBtns;
    ev.flags = static_cast<std::uint8_t>(
        (hasMove ? static_cast<unsigned int>(proto7::kPtrAbsFlagHasMove) : 0U) |
        (hasButtons ? static_cast<unsigned int>(proto7::kPtrAbsFlagHasButtons) : 0U) |
        (hasScroll ? static_cast<unsigned int>(proto7::kPtrAbsFlagHasScroll) : 0U));
    ev.wheelV = wv;
    ev.wheelH = wh;
    transport_.sendSatellitePointerAbs(ev);
}

void DesktopRemoteInputCoordinator::sendClipboardText(const QString& text) {
    if (text.isEmpty() || !transport_.sendSatelliteClipboard) { return; }
    const QByteArray utf8 = text.toUtf8();
    const std::size_t chunkBytes =
        std::min<std::size_t>(static_cast<std::size_t>(utf8.size()),
                              static_cast<std::size_t>(proto::kClipboardMaxChunkBytes));
    proto7::ClipboardChunk chunk{};
    chunk.transferId = ++kbdSeq_;
    chunk.chunkIdx = 0U;
    chunk.chunkTotal = 1U;
    chunk.bytes = reinterpret_cast<const std::uint8_t*>(utf8.constData());
    chunk.length = chunkBytes;
    transport_.sendSatelliteClipboard(chunk);
}

} // namespace dish::composer
