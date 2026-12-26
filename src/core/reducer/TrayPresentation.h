// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the tray item shows. There is deliberately no "hidden" or "passive"
// state: a hidden item is a running Dish the user can neither reach nor quit,
// so the item stays in the notification area for as long as it is registered
// and only its icon and tooltip follow the streaming state.

#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace dish::reducer {

enum class TrayActivity : std::uint8_t { Idle, Streaming };

struct TrayContext {
    int onlinePcs = 0;
    bool micArmed = false;
    bool micMuted = false;
    bool scanning = false;
    // Non-empty while holding a PC's sound alone in the background (D-94).
    std::string soundAlonePcName{};

    bool operator==(const TrayContext&) const = default;
};

struct TrayPresentation {
    TrayActivity activity = TrayActivity::Idle;
    int streamingSlots = 0;
    bool windowVisible = true;
    int onlinePcs = 0;
    bool micArmed = false;
    bool micMuted = false;
    bool scanning = false;
    // Non-empty while holding a PC's sound alone in the background (D-94).
    std::string soundAlonePcName{};

    bool operator==(const TrayPresentation& o) const {
        return activity == o.activity && streamingSlots == o.streamingSlots &&
               windowVisible == o.windowVisible && onlinePcs == o.onlinePcs &&
               micArmed == o.micArmed && micMuted == o.micMuted && scanning == o.scanning &&
               soundAlonePcName == o.soundAlonePcName;
    }
    bool operator!=(const TrayPresentation& o) const { return !(*this == o); }
};

inline TrayPresentation deriveTrayPresentation(bool windowVisible, int streamingSlots,
                                               int onlinePcs = 0, bool micArmed = false,
                                               bool micMuted = false, bool scanning = false,
                                               std::string soundAlonePcName = {}) {
    const int active = streamingSlots > 0 ? streamingSlots : 0;
    const int online = onlinePcs > 0 ? onlinePcs : 0;
    return TrayPresentation{active > 0 ? TrayActivity::Streaming : TrayActivity::Idle,
                            active,
                            windowVisible,
                            online,
                            micArmed,
                            micArmed && micMuted,
                            scanning,
                            std::move(soundAlonePcName)};
}

inline TrayPresentation deriveTrayPresentationWithContext(bool windowVisible, int streamingSlots,
                                                          const TrayContext& context) {
    return deriveTrayPresentation(windowVisible, streamingSlots, context.onlinePcs,
                                  context.micArmed, context.micMuted, context.scanning,
                                  context.soundAlonePcName);
}

} // namespace dish::reducer
