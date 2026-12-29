// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt/D3D11-free DXGI presentation policy (DESK-EDGE-16, arch/04 §5.3):
// - Dynamic waitable swapchain timeout >= 34 ms (prevents 30..59.94 Hz thrash).
// - DXGI_PRESENT_ALLOW_TEARING restricted strictly to LowestLatency + VRR.
// - Preserves HDR10 stream metadata (ST.2086 / MaxCLL / MaxFALL) during SDR
//   tone-mapping so the D3D11 VideoProcessor tone-maps accurately.
// - Bounded AcquireSync timeout (4 ms) and bounded Direct DXGI auto-recovery
//   (up to 3 retries with 500 ms backoff, resetting on success or display event).

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace dish::screen {

inline constexpr std::uint32_t kDirectAcquireSyncTimeoutMs = 4U;

inline std::uint32_t frameWaitTimeoutMs(double refreshHz) noexcept {
    const double safeHz = std::clamp(refreshHz > 0.0 ? refreshHz : 60.0, 1.0, 1000.0);
    const auto twoFramesMs = static_cast<std::uint32_t>(std::ceil(2000.0 / safeHz));
    return std::max<std::uint32_t>(34U, twoFramesMs);
}

inline constexpr bool allowTearingFor(std::string_view pacingMode, bool vrrCapable) noexcept {
    return vrrCapable && pacingMode == "lowest_latency";
}

inline constexpr bool shouldPreserveHdrStreamMetadata(bool streamIsHdr10,
                                                      bool swapchainIsHdr10) noexcept {
    static_cast<void>(swapchainIsHdr10);
    return streamIsHdr10;
}

class FallbackRecoveryBudget {
  public:
    static constexpr int kMaxRetries = 3;
    static constexpr std::int64_t kBackoffMs = 500;

    constexpr void recordFailure(std::int64_t nowMs) noexcept {
        fallbackActive_ = true;
        if (retriesUsed_ < kMaxRetries) {
            ++retriesUsed_;
            lastFailureMs_ = nowMs;
        } else {
            exhausted_ = true;
        }
    }

    constexpr bool canRetry(std::int64_t nowMs) const noexcept {
        if (!fallbackActive_ || exhausted_) { return false; }
        if (retriesUsed_ > kMaxRetries) { return false; }
        return nowMs >= lastFailureMs_ && (nowMs - lastFailureMs_) >= kBackoffMs;
    }

    constexpr bool shouldAutoRetry() const noexcept {
        return fallbackActive_ && !exhausted_ && retriesUsed_ <= kMaxRetries;
    }

    constexpr std::int64_t remainingBackoffMs(std::int64_t nowMs) const noexcept {
        if (!shouldAutoRetry()) { return 0; }
        const std::int64_t retryAtMs = lastFailureMs_ + kBackoffMs;
        return nowMs < retryAtMs ? (retryAtMs - nowMs) : 0;
    }

    constexpr void recordSuccess() noexcept {
        fallbackActive_ = false;
        retriesUsed_ = 0;
        lastFailureMs_ = 0;
        exhausted_ = false;
    }

    constexpr void resetForDisplayEvent() noexcept {
        fallbackActive_ = false;
        retriesUsed_ = 0;
        lastFailureMs_ = 0;
        exhausted_ = false;
    }

    constexpr bool isFallbackActive() const noexcept { return fallbackActive_; }
    constexpr bool isExhausted() const noexcept { return exhausted_; }
    constexpr int retriesUsed() const noexcept { return retriesUsed_; }

  private:
    bool fallbackActive_ = false;
    bool exhausted_ = false;
    int retriesUsed_ = 0;
    std::int64_t lastFailureMs_ = 0;
};

} // namespace dish::screen
