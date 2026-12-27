// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Winsock2 IPv4 non-blocking UDP socket for the Protocol 6 screen & sound media
// lane. Marks outbound traffic for CS5 (DSCP 40) via runtime-loaded qwave.dll
// (QOSTrafficTypeAudioVideo) per docs/contract.md §Marking, uses WSAPoll plus a
// self-connected loopback wake socket, and takes zero locks and performs zero
// heap allocations on the receive/send hot path.

#pragma once

#include "core/screen/ScreenWire.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace dish::source::screen {

// Requested OS receive buffer; Windows grants up to its configured ceiling.
inline constexpr int kMediaReceiveBufferBytes = 4 * 1024 * 1024;
// Best-effort IP_TOS fallback (CS5 = DSCP 40 -> 40 << 2 = 0xA0) when qWave is
// unavailable.
inline constexpr unsigned long kMediaDscpCs5Tos = 0xA0UL;

struct MediaEndpoint {
    std::uint32_t ipv4NetworkOrder = 0U;
    std::uint16_t portHostOrder = 0U;

    bool valid() const noexcept { return ipv4NetworkOrder != 0U && portHostOrder != 0U; }

    bool operator==(const MediaEndpoint& other) const noexcept {
        return ipv4NetworkOrder == other.ipv4NetworkOrder && portHostOrder == other.portHostOrder;
    }
};

// Pre-allocated batch of inbound datagrams for zero-allocation hot-path reads.
class DatagramBatch {
  public:
    static constexpr std::size_t kCapacity = 32U;
    // One byte beyond the wire ceiling so oversized datagrams read as
    // kMediaDatagramMaxBytes + 1 and LaneReceiver rejects them cleanly.
    static constexpr std::size_t kSlotBytes = dish::screen::kMediaDatagramMaxBytes + 1U;

    DatagramBatch() noexcept = default;
    DatagramBatch(const DatagramBatch&) = delete;
    DatagramBatch& operator=(const DatagramBatch&) = delete;

    std::size_t count() const noexcept { return count_; }
    void setCount(std::size_t count) noexcept { count_ = count; }

    std::uint8_t* bytes(std::size_t index) noexcept { return buffers_[index].data(); }
    const std::uint8_t* bytes(std::size_t index) const noexcept { return buffers_[index].data(); }

    std::size_t length(std::size_t index) const noexcept { return lengths_[index]; }
    void setLength(std::size_t index, std::size_t length) noexcept { lengths_[index] = length; }

    MediaEndpoint sender(std::size_t index) const noexcept { return senders_[index]; }
    void setSender(std::size_t index, MediaEndpoint endpoint) noexcept {
        senders_[index] = endpoint;
    }

  private:
    std::array<std::array<std::uint8_t, kSlotBytes>, kCapacity> buffers_{};
    std::array<std::size_t, kCapacity> lengths_{};
    std::array<MediaEndpoint, kCapacity> senders_{};
    std::size_t count_ = 0U;
};

class ScreenMediaSocket {
  public:
    ScreenMediaSocket() noexcept = default;
    ~ScreenMediaSocket();

    ScreenMediaSocket(const ScreenMediaSocket&) = delete;
    ScreenMediaSocket& operator=(const ScreenMediaSocket&) = delete;

    // Binds an IPv4 non-blocking UDP socket on an ephemeral local port with
    // IP_DONTFRAGMENT, SO_RCVBUF (4 MiB), SIO_UDP_CONNRESET disabled, and a
    // loopback wake socket for WSAPoll.
    bool open();
    void close() noexcept;

    bool isOpen() const noexcept;
    std::uint16_t localPort() const noexcept { return localPort_; }

    // Registers a qWave audio/video flow (CS5 / DSCP 40) toward `host` via
    // runtime-loaded qwave.dll. Safe to call when switching streams; failures
    // are non-fatal (falls back to best-effort socket QoS).
    void attachHostQos(MediaEndpoint host) noexcept;
    void detachHostQos() noexcept;

    // Hot-path operations (MediaReceive thread): zero locks, zero allocations.
    std::size_t receiveBatch(DatagramBatch& out) noexcept;
    bool sendTo(MediaEndpoint dest, const std::uint8_t* data, std::size_t len) noexcept;
    // Waits until media arrives, wake() is called, or waitUs elapses
    // (UINT64_MAX waits indefinitely). Returns true when woken by wake().
    bool wait(std::uint64_t waitUs) noexcept;

    // Thread-safe, lock-free wake signal for WSAPoll.
    void wake() noexcept;

    // Parses a dotted-quad IPv4 literal and host-order UDP port into an
    // endpoint. Returns invalid endpoint on parse failure.
    static MediaEndpoint parseIpv4(const char* ipLiteral, std::uint16_t portHostOrder) noexcept;

  private:
    bool initWakeSocket() noexcept;
    void closeWakeSocket() noexcept;
    void drainWakeSocket() noexcept;

#ifdef _WIN32
    struct QosState;

    SOCKET sock_ = INVALID_SOCKET;
    SOCKET wakeSock_ = INVALID_SOCKET;
    void* qwaveModule_ = nullptr;
    void* qosHandle_ = nullptr;
    std::uint32_t qosFlowId_ = 0U;
#endif
    std::uint16_t localPort_ = 0U;
    std::atomic<bool> wakePending_{false};
    std::atomic<std::uint64_t> wakeGen_{0ULL};
};

} // namespace dish::source::screen
