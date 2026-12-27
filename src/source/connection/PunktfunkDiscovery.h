// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Discovers Punktfunk hosts advertised over mDNS as `_punktfunk._udp.local.`
// (D-98). Day 1 connects over Punktfunk `--gamestream` (`PUNKTFUNK_GAMESTREAM=1`)
// using the clean-room GameStream pipeline while preserving exact Punktfunk
// vendor identity (`Punktfunk · <ip>`) and exposing the IPunktfunkClient seam.

#pragma once

#include "Network/MoonlightHost.h"
#include "core/net/HostProtocolAdapter.h"

#include <QList>
#include <QString>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace dish::net {

class PunktfunkDiscovery {
  public:
    static constexpr int kDefaultTimeoutMs = 4000;

    // Blocking; call from a background thread.
    static QList<models::MoonlightHost> discover(int timeoutMs = kDefaultTimeoutMs,
                                                 const std::atomic<bool>* cancelled = nullptr);
};

namespace punktfunk_detail {

// Pure mDNS response parser for `_punktfunk._udp.local.` records.
std::optional<models::MoonlightHost> parseResponse(const std::uint8_t* p, std::size_t len);

} // namespace punktfunk_detail

// Day 1 Punktfunk adapter riding Punktfunk's `--gamestream` compatibility mode.
class PunktfunkGameStreamAdapter final : public IPunktfunkClient {
  public:
    explicit PunktfunkGameStreamAdapter(std::string hostIp, int httpPort = 47989)
        : hostIp_(std::move(hostIp)), httpPort_(httpPort) {}

    HostProtocolKind protocolKind() const noexcept override { return HostProtocolKind::Punktfunk; }
    HostCapabilities capabilities() const override {
        return capabilitiesForVendor(HostProtocolKind::Punktfunk, moonlight::HostVendor::Punktfunk,
                                     16, false, false);
    }
    bool isConnected() const noexcept override { return connected_; }
    bool startStream(const StreamStartRequest&) override {
        connected_ = !hostIp_.empty();
        return connected_;
    }
    void stopStream() override { connected_ = false; }
    bool usesGameStreamCompat() const noexcept override { return true; }
    std::string transportVersion() const override { return "punktfunk-gamestream-v1"; }

    const std::string& hostIp() const noexcept { return hostIp_; }
    int httpPort() const noexcept { return httpPort_; }

  private:
    std::string hostIp_;
    int httpPort_ = 47989;
    bool connected_ = false;
};

} // namespace dish::net
