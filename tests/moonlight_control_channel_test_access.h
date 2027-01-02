// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Network/MoonlightControlChannel.h"
#include "core/moonlight/MoonlightControl.h"

#include <cstdint>
#include <mutex>

namespace dish::net {

// Test-only friend seam for MoonlightControlChannel, matching SatelliteClientTestAccess.
class MoonlightControlChannelTestAccess {
  public:
    using FlushHookFn = void (*)(void*) noexcept;

    static void setFlushHook(MoonlightControlChannel& channel, FlushHookFn hook,
                             void* ctx) noexcept {
        channel.flushHook_ = hook;
        channel.flushHookCtx_ = ctx;
    }

    static std::uint32_t currentSession(const MoonlightControlChannel& channel) noexcept {
        return channel.session_.load(std::memory_order_acquire);
    }

    static bool cipherHasKey(const MoonlightControlChannel& channel) noexcept {
        return channel.cipher_.hasKey();
    }

    // Places a CONTROLLER_MULTI command straight into the ring with an explicit session tag
    // without taking the turn: reproduces a producer stalled between reading session_ and calling
    // leave() across stop() -> start().
    static bool leaveMultiInRing(MoonlightControlChannel& channel, std::uint32_t session,
                                 std::uint16_t controllerNumber, std::uint16_t activeMask,
                                 std::int16_t rx) noexcept {
        moonlight::ControllerState state;
        state.controllerNumber = controllerNumber;
        state.activeGamepadMask = activeMask;
        state.rightStickX = rx;
        return channel.outbound_->leave(
            [session, &state](MoonlightControlChannel::OutboundCommand& dst) noexcept {
                dst.session = session;
                dst.count = 1U;
                dst.len0 = static_cast<std::uint8_t>(
                    moonlight::encodeControllerMulti(state, dst.pkt0.data()));
                dst.len1 = 0U;
            });
    }

    // Native OS handle of MoonlightRx for cycle-counter checks in Law 11.
    static void* rxThreadHandle(MoonlightControlChannel& channel) {
        const std::lock_guard<thread::TrackedMutex> lock(channel.lifecycleMtx_);
        return channel.rxThread_.joinable() ? channel.rxThread_.native_handle() : nullptr;
    }
};

} // namespace dish::net
