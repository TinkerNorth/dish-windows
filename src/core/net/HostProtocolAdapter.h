// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated multi-protocol transport seam (D-98): defines HostProtocolAdapter
// and IPunktfunkClient so Satellite, GameStream (Sunshine/Apollo/Vibepollo/Wolf),
// and Punktfunk (GameStream Day 1 -> frozen post-1.0 punktfunk/2) plug cleanly
// into the same Home Play Card, Play Window, and decoder/audio pipelines.

#pragma once

#include "core/moonlight/HostVendor.h"

#include <cstdint>
#include <string>
#include <vector>

namespace dish::net {

enum class HostProtocolKind : std::uint8_t {
    Satellite = 0U,
    GameStream = 1U,
    Punktfunk = 2U,
};

inline constexpr std::string_view hostProtocolName(HostProtocolKind kind) noexcept {
    switch (kind) {
    case HostProtocolKind::Satellite:
        return "satellite";
    case HostProtocolKind::GameStream:
        return "gamestream";
    case HostProtocolKind::Punktfunk:
        return "punktfunk";
    }
    return "gamestream";
}

struct HostCapabilities {
    HostProtocolKind protocol = HostProtocolKind::Satellite;
    moonlight::HostVendor vendor = moonlight::HostVendor::Satellite;
    int maxControllers = 4;
    bool supportsCast = false;
    bool supportsStandaloneSound = false;
    bool supportsScreen = true;
    bool supportsDesktopMode = true;
    bool supportsHdr10 = false;
    bool supportsChroma444 = false;
    bool supportsSurroundAudio = true;
    bool supportsClipboard = false;
    bool supportsOtpPairing = false;
    bool supportsRemoteSleep = false;
    bool supportsWakeOnLan = true;
};

struct StreamStartRequest {
    std::string appId;
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int bitrateKbps = 0; // 0 = auto
    bool hdr10 = false;
    bool chroma444 = false;
    int audioChannels = 2;
    bool doubleRefresh = false;
    bool virtualDisplay = true;
    std::string preferredCodec = "auto";
};

class HostProtocolAdapter {
  public:
    virtual ~HostProtocolAdapter() = default;

    virtual HostProtocolKind protocolKind() const noexcept = 0;
    virtual HostCapabilities capabilities() const = 0;
    virtual bool isConnected() const noexcept = 0;
    virtual bool startStream(const StreamStartRequest& request) = 0;
    virtual void stopStream() = 0;
};

// Isolated Punktfunk transport interface: Day 1 implementation rides Punktfunk
// --gamestream (PUNKTFUNK_GAMESTREAM=1) over MoonlightSession; post-1.0
// punktfunk/2 swaps in behind this seam with zero UI or decoder churn.
class IPunktfunkClient : public HostProtocolAdapter {
  public:
    ~IPunktfunkClient() override = default;

    virtual bool usesGameStreamCompat() const noexcept = 0;
    virtual std::string transportVersion() const = 0;
};

inline HostCapabilities capabilitiesForVendor(HostProtocolKind protocol,
                                              moonlight::HostVendor vendor, int maxControllers = 4,
                                              bool supportsClipboard = false,
                                              bool supportsOtp = false) noexcept {
    HostCapabilities c{};
    c.protocol = protocol;
    c.vendor = vendor;
    c.maxControllers = maxControllers;
    if (protocol == HostProtocolKind::Satellite) {
        c.supportsCast = true;
        c.supportsStandaloneSound = true;
        c.supportsRemoteSleep = true;
        c.supportsClipboard = supportsClipboard;
        c.supportsHdr10 = true;
        c.supportsChroma444 = true;
        return c;
    }
    // GameStream family (Sunshine / Apollo / Vibepollo / Wolf / Punktfunk Day 1):
    // honest capability adaptation — never show fake Cast or standalone sound.
    c.supportsCast = false;
    c.supportsStandaloneSound = false;
    c.supportsRemoteSleep = false;
    c.supportsClipboard = supportsClipboard;
    c.supportsOtpPairing = supportsOtp;
    c.supportsHdr10 = true;
    c.supportsChroma444 =
        (vendor == moonlight::HostVendor::Apollo || vendor == moonlight::HostVendor::Vibepollo ||
         vendor == moonlight::HostVendor::Sunshine);
    return c;
}

} // namespace dish::net
