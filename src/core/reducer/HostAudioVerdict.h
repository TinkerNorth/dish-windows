// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The host's controller-audio verdict, folded from GET /api/server/capabilities.
// Pure C++20 (zero Qt); CapabilitiesDto bridge lives in Models/CoreAdapters.h.

#pragma once

namespace dish::reducer {

struct HostAudioFacts {
    bool blockPresent = false;
    bool enabled = false;
    bool mic = false;
    bool speaker = false;
    bool hapticAudio = false;
    bool anyBackendAudio = false;
};

struct HostAudioVerdict {
    bool mic = false;
    bool speaker = false;
    bool hapticAudio = false;
};

inline HostAudioVerdict resolveHostControllerAudio(const HostAudioFacts& f) noexcept {
    if (f.blockPresent) {
        return {f.enabled && f.mic, f.enabled && f.speaker, f.enabled && f.hapticAudio};
    }
    return {f.anyBackendAudio, f.anyBackendAudio, false};
}

} // namespace dish::reducer
