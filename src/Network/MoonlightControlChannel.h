// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight control stream over ENet (UDP). This is the data plane of the
// GameStream path, the sibling of Network/SatelliteClient on the Satellite
// path: it connects to the host's control port, forwards controller state, and
// receives rumble / trigger / motion-request / LED events back.
//
// Hot path: sendControllerState/Motion/Touch/Battery encode into stack structs
// and push onto a bounded lock-free MPSC ring buffer drained exclusively by the
// MoonlightRx thread (which owns the ENet host, peer, sequence counter, and
// AES-GCM sealer). SdlInput and UsbReader take ZERO locks, do ZERO heap
// allocations, and never call enet_host_flush().
//
// The ENet C library is the MIT cgutman fork, vendored via FetchContent; see
// THIRD_PARTY.md.

#pragma once

#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/TrackedMutex.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Whole, not forward-declared: ENet's struct tags are reserved identifiers and its typedef
// names are the only spelling that is not.
#include <enet/enet.h>

namespace dish::net {

// One reference-counted global ENet init, so many channels can coexist.
void moonlightEnetRef();
void moonlightEnetUnref();

class MoonlightControlChannel {
  public:
    using PacketOpener = std::function<std::optional<moonlight::crypto::Bytes>(
        const std::array<std::uint8_t, 16>& key, const std::uint8_t* packet, std::size_t len)>;

    explicit MoonlightControlChannel(PacketOpener opener = {});
    ~MoonlightControlChannel();

    MoonlightControlChannel(const MoonlightControlChannel&) = delete;
    MoonlightControlChannel& operator=(const MoonlightControlChannel&) = delete;

    // Handlers fire on the internal receive thread. Install them before connect.
    using RumbleHandler = std::function<void(const moonlight::RumbleEvent&)>;
    using RumbleTriggerHandler = std::function<void(const moonlight::RumbleTriggerEvent&)>;
    using MotionRequestHandler = std::function<void(const moonlight::MotionRequestEvent&)>;
    using RgbLedHandler = std::function<void(const moonlight::RgbLedEvent&)>;
    using AdaptiveTriggersHandler = std::function<void(const moonlight::AdaptiveTriggersEvent&)>;
    using PlayerLedsHandler = std::function<void(const moonlight::PlayerLedsEvent&)>;
    using HdrModeHandler = std::function<void(const moonlight::HdrModeEvent&)>;
    // Called when the control stream goes away. `terminated` is true only when
    // the host said so with a TERMINATION packet; a link that simply closed is
    // recoverable and a deliberate stop is not, so the two must not be merged.
    using DisconnectHandler = std::function<void(bool terminated)>;

    void setRumbleHandler(RumbleHandler h) { rumbleHandler_ = std::move(h); }
    void setRumbleTriggerHandler(RumbleTriggerHandler h) { triggerHandler_ = std::move(h); }
    void setMotionRequestHandler(MotionRequestHandler h) { motionHandler_ = std::move(h); }
    void setRgbLedHandler(RgbLedHandler h) { ledHandler_ = std::move(h); }
    void setAdaptiveTriggersHandler(AdaptiveTriggersHandler h) {
        adaptiveTriggersHandler_ = std::move(h);
    }
    void setPlayerLedsHandler(PlayerLedsHandler h) { playerLedsHandler_ = std::move(h); }
    void setHdrModeHandler(HdrModeHandler h) { hdrModeHandler_ = std::move(h); }
    void setDisconnectHandler(DisconnectHandler h) { disconnectHandler_ = std::move(h); }

    // The 16-byte AES-GCM key is the launch rikey; `connectData` is the ENet
    // connect secret from the control SETUP response (X-SS-Connect-Data), or 0.
    // Blocks up to `timeoutMs` for the ENet CONNECT handshake. Returns false on
    // failure, leaving the channel closed.
    bool connect(const std::string& hostIp, std::uint16_t port,
                 const std::array<std::uint8_t, 16>& rikey, std::uint32_t connectData,
                 int timeoutMs = 5000);

    // TERMINATION (best effort) + ENet disconnect + receive-thread join.
    void disconnect();

    bool isConnected() const { return connected_.load(std::memory_order_acquire); }

    // Hot path: lock-free, zero heap allocation. Encodes onto the stack and enqueues for
    // MoonlightRx to seal and flush over ENet.
    void sendControllerState(const moonlight::ControllerState& state);

    // Cold-path control messages (arrival, replug) and hot-path motion/touch/battery:
    // all lock-free enqueues drained in FIFO order by MoonlightRx.
    void sendControllerArrival(std::uint8_t controllerNumber, std::uint8_t controllerType,
                               std::uint8_t capabilities, std::uint32_t supportedButtons);
    // The CONTROLLER_MULTI that names `controllerNumber` with its bit cleared (the unplug), then
    // the arrival that plugs it back in as another pad. Packed into one atomic queue entry so
    // MoonlightRx seals them with consecutive sequence numbers and nothing can land between them.
    void sendControllerReplug(std::uint8_t controllerNumber, std::uint16_t otherPadsMask,
                              std::uint8_t controllerType, std::uint8_t capabilities,
                              std::uint32_t supportedButtons);
    void sendControllerMotion(std::uint8_t controllerNumber, std::uint8_t motionType, float x,
                              float y, float z);
    // One CONTROLLER_TOUCH event. Already diffed by the caller: the wire wants
    // transitions, not the pad's full-state frame.
    void sendControllerTouch(std::uint8_t controllerNumber, std::uint8_t eventType,
                             std::uint32_t pointerId, float x, float y, float pressure);
    void sendControllerBattery(std::uint8_t controllerNumber, std::uint8_t batteryState,
                               std::uint8_t percentage);

    // D-98 full GameStream input & video-recovery senders (all lock-free, zero alloc).
    void sendKeyboardEvent(bool down, std::uint16_t keyCode, std::uint8_t modifiers,
                           std::uint8_t flags = 0U);
    void releaseAllKeys();
    void sendUtf8Text(const std::uint8_t* utf8, std::size_t len);
    void sendMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                          std::int16_t refHeight);
    void sendMouseMoveRel(std::int16_t dx, std::int16_t dy);
    void sendMouseButton(bool down, std::uint8_t button);
    void sendMouseScrollV(std::int16_t scrollAmount);
    void sendMouseScrollH(std::int16_t scrollAmount);
    void sendTouchInput(const moonlight::TouchInputEvent& ev);
    void sendPenInput(const moonlight::PenInputEvent& ev);
    void sendInvalidateRefFrames(std::uint64_t firstFrame, std::uint64_t lastFrame);
    void sendRequestIdrFrame();
    void sendFrameFecStatus(const moonlight::FrameFecStatus& status);

  private:
    static constexpr std::size_t kOutboundRingCapacity = 512;
    static constexpr std::size_t kTxSlabCount = 128;
    static constexpr std::size_t kTxSlabBytes = 128;

    struct TxSlab {
        std::atomic<bool> inUse{false};
        std::array<std::uint8_t, kTxSlabBytes> bytes{};
    };
    static void releaseTxSlab(ENetPacket* packet) noexcept;

    struct OutboundCommand {
        std::uint32_t epoch = 0;
        std::uint8_t count = 1;
        std::uint8_t len0 = 0;
        std::uint8_t len1 = 0;
        std::array<std::uint8_t, moonlight::kMaxControlPlaintextBytes> pkt0{};
        std::array<std::uint8_t, moonlight::kMaxControlPlaintextBytes> pkt1{};
    };

    void initWakeSocket();
    void closeWakeSocket();
    void signalWake() noexcept;
    void drainWakeSocket() noexcept;

    void enqueueCommand(OutboundCommand& cmd) noexcept;

    // MoonlightRx-thread-only helpers (zero mutexes).
    void receiveLoop(ENetSocket socket, std::uint32_t epoch);
    bool sealAndQueueOnRx(const std::uint8_t* plaintext, std::size_t len);
    void drainOutboundOnRx(std::uint32_t epoch);
    void keepAliveIfDueOnRx();
    void waitForActivityOnRx(ENetSocket socket);
    void onPacket(const std::uint8_t* sealed, std::size_t len);
    void dispatchServerEvent(const moonlight::ServerEvent& ev);

    const PacketOpener customOpen_;

    // Cold-only lifecycle lock: taken ONLY by connect() and disconnect(). Never touched by
    // SdlInput, UsbReader, or MoonlightRx.
    thread::TrackedMutex lifecycleMtx_{"moonlight.lifecycle"};
    ENetHost* host_ = nullptr;
    ENetPeer* peer_ = nullptr;
    std::unique_ptr<moonlight::crypto::ControlSealer> sealer_;
    std::unique_ptr<moonlight::crypto::ControlOpener> opener_;
    std::uint32_t seq_ = 0;
    // Receive-thread only once the link is up; connect() resets it before the thread starts.
    bool awaitingAck_ = false;
    std::chrono::steady_clock::time_point lastKeepalive_{};

    // Lock-free outbound command queue drained solely by MoonlightRx.
    thread::MpscQueue<OutboundCommand, kOutboundRingCapacity> outbound_;
    std::atomic<std::uint32_t> connectEpoch_{0};
    // Loopback non-blocking UDP socket created once in ctor and closed only in dtor so
    // signalWake() is always race-free.
    ENetSocket wakeSock_ = ENET_SOCKET_NULL;
    std::atomic<bool> rxSleeping_{false};
    std::atomic<bool> wakePending_{false};
    std::atomic<std::uint64_t> wakeGen_{0ULL};
    std::array<TxSlab, kTxSlabCount> txSlabs_{};
    std::size_t txSlabCursor_ = 0U;
    // 256-bit lock-free held Win32 VK bitset so releaseAllKeys() emits explicit key-ups
    // on focus loss or overlay summon without sticking modifiers/keys on Moonlight hosts.
    std::array<std::atomic<std::uint64_t>, 4> heldVkBits_{};

    std::thread rxThread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};

    RumbleHandler rumbleHandler_;
    RumbleTriggerHandler triggerHandler_;
    MotionRequestHandler motionHandler_;
    RgbLedHandler ledHandler_;
    AdaptiveTriggersHandler adaptiveTriggersHandler_;
    PlayerLedsHandler playerLedsHandler_;
    HdrModeHandler hdrModeHandler_;
    DisconnectHandler disconnectHandler_;
    // Set by the receive thread when the host sends TERMINATION, read by the
    // same thread when the disconnect that follows it arrives.
    bool terminated_ = false;
    // Raised by disconnect() while a connect() is blocked in its handshake, so
    // the link that handshake establishes is torn down rather than published.
    bool cancelled_ = false;

    std::array<std::uint8_t, 16> key_{};
    bool enetRef_ = false;
};

} // namespace dish::net
