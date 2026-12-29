// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure zero-Qt bounded restart-backoff ladder for media-lane END(Restarted)
// recovery: [250, 500, 1000, 2000, 2000] ms before failing cleanly to ViewerLost.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::reducer {

inline constexpr std::array<std::int64_t, 5> kScreenRestartBackoffMs{
    250LL, 500LL, 1'000LL, 2'000LL, 2'000LL,
};

enum class RestartTimeoutAction : std::uint8_t {
    None,
    RetryFetch,
    Exhausted,
};

struct ScreenRestartBackoff {
    std::string pcId;
    std::uint32_t oldStreamId = 0U;
    int retryCount = 0;
    std::int64_t nextRetryMs = 0;

    bool active() const noexcept { return !pcId.empty(); }

    void arm(std::string targetPcId, std::uint32_t endedStreamId, std::int64_t curMs) {
        pcId = std::move(targetPcId);
        oldStreamId = endedStreamId;
        retryCount = 0;
        nextRetryMs = curMs + kScreenRestartBackoffMs[0];
    }

    void clear() noexcept {
        pcId.clear();
        oldStreamId = 0U;
        retryCount = 0;
        nextRetryMs = 0;
    }

    bool isStaleReply(std::string_view targetPcId, std::uint32_t streamId) const noexcept {
        return !pcId.empty() && pcId == targetPcId && streamId == oldStreamId;
    }

    bool isDue(std::int64_t curMs) const noexcept {
        return !pcId.empty() && nextRetryMs > 0 && curMs >= nextRetryMs;
    }

    RestartTimeoutAction onTimeout(std::int64_t curMs, bool targetLiveAndGranted) {
        if (pcId.empty()) { return RestartTimeoutAction::None; }
        if (!targetLiveAndGranted) {
            clear();
            return RestartTimeoutAction::None;
        }
        if (retryCount < static_cast<int>(kScreenRestartBackoffMs.size())) {
            ++retryCount;
            const std::size_t idx = std::min<std::size_t>(static_cast<std::size_t>(retryCount),
                                                          kScreenRestartBackoffMs.size() - 1U);
            nextRetryMs = curMs + kScreenRestartBackoffMs[idx];
            return RestartTimeoutAction::RetryFetch;
        }
        clear();
        return RestartTimeoutAction::Exhausted;
    }
};

} // namespace dish::reducer
