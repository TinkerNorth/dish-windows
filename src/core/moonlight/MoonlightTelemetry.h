// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The unit translation between the satellite's wire conventions and Moonlight's,
// plus the host's lock-free motion subscription gate. One owner for both,
// because the two transports share every telemetry source: the same decoded pad
// report feeds a satellite MSG_MOTION and a Moonlight CONTROLLER_MOTION, and
// only the units and the cadence differ.
//
// Satellite (docs/contract.md): fixed-point int16, gyro at +/-2000 deg/s full
// scale, accel at +/-4 g, touch coordinates full-range int16.
// Moonlight (Wolf control.hpp): IEEE-754 floats, gyro in deg/s, accel in
// METRES PER SECOND SQUARED, touch normalised 0..1 across the pad.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace dish::moonlight {

// Satellite int16 -> deg/s. Same unit both ends, so this is pure scale.
inline constexpr float kGyroScaleDegS = 2000.0F / 32767.0F;
// Satellite int16 -> g.
inline constexpr float kAccelScaleG = 4.0F / 32767.0F;
// ...and Moonlight wants m/s^2, so the g value is multiplied through. Leaving
// this out is a silent 9.8x under-report that a host reads as a pad lying flat
// however hard it is shaken.
inline constexpr float kStandardGravity = 9.80665F;

inline float gyroDegS(std::int16_t wire) { return static_cast<float>(wire) * kGyroScaleDegS; }

inline float accelMs2(std::int16_t wire) {
    return static_cast<float>(wire) * kAccelScaleG * kStandardGravity;
}

// Full-range int16 -> 0..1. The offset makes the minimum exactly 0 and the
// maximum exactly 1, so a finger at the pad's edge does not land at 0.5.
inline float touchNorm(std::int16_t wire) {
    return static_cast<float>(static_cast<std::int32_t>(wire) + 32768) / 65535.0F;
}

// Host-requested motion streaming for one session (MOTION_EVENT 0x5501): per
// (controller number, motion type) the requested report rate, 0 = stop.
//
// The default is OFF. A host that never subscribes gets no motion at all, which
// is the point: an unasked-for IMU stream is bandwidth the host throws away, and
// Sunshine only asks once a game has opened the sensor.
//
// Senders keep their own cadence -- a pad reports at whatever rate its hardware
// polls -- so shouldSend() applies the host's ceiling on top, dropping samples
// that arrive faster than asked for rather than trying to reschedule them.
//
// Lock-free: the control-stream receive thread writes subscriptions while input
// threads read and rate-gate them with zero mutexes and zero heap allocations.
class MoonlightMotionGate {
  public:
    static constexpr std::size_t kMaxPads = 16;
    static constexpr std::size_t kMotionTypes = 2; // 1 = accel, 2 = gyro

    // rateHz 0 (or negative) unsubscribes, which is how a host says stop.
    void onMotionRequest(int controllerNumber, int reportRateHz, int motionType) noexcept {
        Slot* slot = slotFor(controllerNumber, motionType);
        if (slot == nullptr) { return; }
        if (reportRateHz <= 0) {
            slot->rateHz.store(0, std::memory_order_release);
            slot->lastSentUs.store(kUnsetUs, std::memory_order_release);
            slot->generation.fetch_add(1, std::memory_order_release);
            return;
        }
        const int prev = slot->rateHz.exchange(reportRateHz, std::memory_order_acq_rel);
        if (prev <= 0) { slot->lastSentUs.store(kUnsetUs, std::memory_order_release); }
    }

    // Forget one pad's subscriptions (it unbound), or all of them (the session
    // ended). A returning pad must wait to be asked again rather than resuming
    // a stream the host has forgotten about.
    void clear(int controllerNumber) noexcept {
        if (controllerNumber < 0 || static_cast<std::size_t>(controllerNumber) >= kMaxPads) {
            return;
        }
        for (Slot& slot : slots_[static_cast<std::size_t>(controllerNumber)]) {
            slot.rateHz.store(0, std::memory_order_release);
            slot.lastSentUs.store(kUnsetUs, std::memory_order_release);
            slot.generation.fetch_add(1, std::memory_order_release);
        }
    }

    void clearAll() noexcept {
        for (auto& pad : slots_) {
            for (Slot& slot : pad) {
                slot.rateHz.store(0, std::memory_order_release);
                slot.lastSentUs.store(kUnsetUs, std::memory_order_release);
                slot.generation.fetch_add(1, std::memory_order_release);
            }
        }
    }

    bool wanted(int controllerNumber, int motionType) const noexcept {
        const Slot* slot = slotFor(controllerNumber, motionType);
        return slot != nullptr && slot->rateHz.load(std::memory_order_acquire) > 0;
    }

    // True, and marks the send, when a sample of this type is due under the
    // requested rate. `nowUs` is any monotonic microsecond clock.
    bool shouldSend(int controllerNumber, int motionType, std::int64_t nowUs) noexcept {
        Slot* slot = slotFor(controllerNumber, motionType);
        if (slot == nullptr) { return false; }
        const std::uint64_t gen = slot->generation.load(std::memory_order_acquire);
        const int rate = slot->rateHz.load(std::memory_order_acquire);
        if (rate <= 0) { return false; }
        const std::int64_t intervalUs = 1000000 / rate;
        std::int64_t last = slot->lastSentUs.load(std::memory_order_acquire);
        for (;;) {
            if (last != kUnsetUs && nowUs - last < intervalUs) { return false; }
            if (slot->generation.load(std::memory_order_acquire) != gen) { return false; }
            if (slot->lastSentUs.compare_exchange_weak(last, nowUs, std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
                return true;
            }
        }
    }

  private:
    static constexpr std::int64_t kUnsetUs = std::numeric_limits<std::int64_t>::min();

    struct Slot {
        std::atomic<int> rateHz{0};
        std::atomic<std::int64_t> lastSentUs{kUnsetUs};
        std::atomic<std::uint64_t> generation{0};
    };

    Slot* slotFor(int controllerNumber, int motionType) noexcept {
        if (controllerNumber < 0 || static_cast<std::size_t>(controllerNumber) >= kMaxPads) {
            return nullptr;
        }
        if (motionType < 1 || static_cast<std::size_t>(motionType) > kMotionTypes) {
            return nullptr;
        }
        return &slots_[static_cast<std::size_t>(controllerNumber)]
                      [static_cast<std::size_t>(motionType - 1)];
    }

    const Slot* slotFor(int controllerNumber, int motionType) const noexcept {
        if (controllerNumber < 0 || static_cast<std::size_t>(controllerNumber) >= kMaxPads) {
            return nullptr;
        }
        if (motionType < 1 || static_cast<std::size_t>(motionType) > kMotionTypes) {
            return nullptr;
        }
        return &slots_[static_cast<std::size_t>(controllerNumber)]
                      [static_cast<std::size_t>(motionType - 1)];
    }

    std::array<std::array<Slot, kMotionTypes>, kMaxPads> slots_{};
};

} // namespace dish::moonlight
