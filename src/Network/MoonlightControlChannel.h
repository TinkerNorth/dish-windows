// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight control stream over ENet (UDP). This is the data plane of the
// GameStream path, the sibling of Network/SatelliteClient on the Satellite
// path: it connects to the host's control port, forwards controller state, and
// receives rumble / trigger / motion-request / LED events back.
//
// Hot path: TurnQueue's turn token guards the bidirectional ENet engine
// (ENetHost, ENetPeer, seal cipher context, sequence counter, and preallocated
// NO_ALLOCATE slots) with zero locks, zero heap allocations (via a lock-free
// slab allocator installed on ENetCallbacks), and zero waiting:
//   - Elevated input threads (SdlInput, UsbReader, desktop input) leave a
//     command in the bounded MPSC ring and call takeTurn(kMostPerCall). When
//     the turn is free they seal, queue, and issue one coalesced
//     enet_host_flush() on the calling thread without waking MoonlightRx; when
//     another thread holds the turn they return immediately with zero syscalls
//     and the holder drains their item.
//   - Cold / low-priority callers (arrival, replug, battery, IDR/RFI/FEC
//     control) defer via leave() + loopback UDP wake without stealing the turn
//     from input threads.
//   - MoonlightRx sleeps in WSAPoll strictly outside the turn, enters alone()
//     to pump enet_host_service(..., 0), periodic keepalives, and overflow /
//     deferred outbound items, and runs inbound decryption (dedicated decCtx_)
//     plus user callbacks strictly outside the turn.
//
// The ENet C library is the MIT cgutman fork, vendored via FetchContent; see
// THIRD_PARTY.md.

#pragma once

#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/TrackedMutex.h"
#include "core/thread/TurnQueue.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

// Whole, not forward-declared: ENet's struct tags are reserved identifiers and its typedef
// names are the only spelling that is not.
#include <enet/enet.h>

namespace dish::net {

// Process-wide ENet initialization with the lock-free hot-path slab allocator
// callbacks installed via std::call_once. Safe to call from any thread before
// creating an ENetHost (including test fixtures).
bool ensureEnetInitialized();

// Diagnostic counters for the process-wide ENet slab allocator (used by zero-
// allocation law tests to prove zero fallback mallocs on the hot path).
std::uint64_t enetSlabFallbackAllocations() noexcept;
std::size_t enetSlabInUse() noexcept;

class MoonlightControlChannel {
  public:
    // Maximum weighted commands drained by one calling thread per turn before
    // handing the remainder off to MoonlightRx via the wake socket.
    static constexpr std::size_t kMostPerCall = 8U;

    using PacketOpener = std::function<std::optional<moonlight::crypto::Bytes>(
        const std::array<std::uint8_t, 16>& key, const std::uint8_t* packet, std::size_t len)>;

    explicit MoonlightControlChannel(PacketOpener opener = {});
    ~MoonlightControlChannel();

    MoonlightControlChannel(const MoonlightControlChannel&) = delete;
    MoonlightControlChannel& operator=(const MoonlightControlChannel&) = delete;
    MoonlightControlChannel(MoonlightControlChannel&&) = delete;
    MoonlightControlChannel& operator=(MoonlightControlChannel&&) = delete;

    // Handlers fire on MoonlightRx strictly outside the turn. Install them before start/connect.
    using RumbleHandler = std::function<void(const moonlight::RumbleEvent&)>;
    using RumbleTriggerHandler = std::function<void(const moonlight::RumbleTriggerEvent&)>;
    using MotionRequestHandler = std::function<void(const moonlight::MotionRequestEvent&)>;
    using RgbLedHandler = std::function<void(const moonlight::RgbLedEvent&)>;
    using AdaptiveTriggersHandler = std::function<void(const moonlight::AdaptiveTriggersEvent&)>;
    using PlayerLedsHandler = std::function<void(const moonlight::PlayerLedsEvent&)>;
    using HdrModeHandler = std::function<void(const moonlight::HdrModeEvent&)>;
    // Called when an established control stream goes away. `terminated` is true
    // only when the host sent a TERMINATION packet before disconnecting.
    using DisconnectHandler = std::function<void(bool terminated)>;
    // Called on connect completion (`true`) and on spontaneous disconnect or
    // connect failure (`false`), never after stop()/disconnect() starts.
    using LinkHandler = std::function<void(bool connected)>;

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
    void setLinkHandler(LinkHandler h) { linkHandler_ = std::move(h); }

    // Begins dialing `hostIp:port` asynchronously, reporting connect success or
    // failure through LinkHandler. Returns false only if ENet setup fails.
    bool start(const std::string& hostIp, std::uint16_t port,
               const std::array<std::uint8_t, 16>& rikey, std::uint32_t connectData,
               int timeoutMs = 5000);

    // Synchronous dial: starts the ENet handshake and blocks up to `timeoutMs`
    // for CONNECT (waking immediately if stop()/disconnect() cancels it).
    // Returns false on failure or cancellation, leaving the channel closed.
    bool connect(const std::string& hostIp, std::uint16_t port,
                 const std::array<std::uint8_t, 16>& rikey, std::uint32_t connectData,
                 int timeoutMs = 5000);

    // Graceful teardown: drains queued items, optionally sends TERMINATION and
    // awaits ACK briefly, disconnects, joins MoonlightRx, destroys ENetHost,
    // and wipes cipher keys. Idempotent.
    void stop(bool sendTermination);

    // TERMINATION (best effort) + ENet disconnect + receive-thread join + key wipe.
    void disconnect() { stop(true); }

    bool isConnected() const noexcept { return connected_.load(std::memory_order_acquire); }

    // ── Hot input senders (direct via TurnQueue; zero wait, zero alloc) ─────
    void sendControllerState(const moonlight::ControllerState& state);
    void sendControllerMotion(std::uint8_t controllerNumber, std::uint8_t motionType, float x,
                              float y, float z);
    // One CONTROLLER_TOUCH event. Already diffed by the caller: the wire wants
    // transitions, not the pad's full-state frame.
    void sendControllerTouch(std::uint8_t controllerNumber, std::uint8_t eventType,
                             std::uint32_t pointerId, float x, float y, float pressure);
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

    // ── Cold / control senders (deferred to MoonlightRx; never steal turn) ──
    void sendControllerArrival(std::uint8_t controllerNumber, std::uint8_t controllerType,
                               std::uint8_t capabilities, std::uint32_t supportedButtons);
    // The CONTROLLER_MULTI that names `controllerNumber` with its bit cleared (the unplug), then
    // the arrival that plugs it back in as another pad. Packed into one atomic queue entry
    // (weight 2) so both packets are sealed with consecutive sequence numbers inside one turn.
    void sendControllerReplug(std::uint8_t controllerNumber, std::uint16_t otherPadsMask,
                              std::uint8_t controllerType, std::uint8_t capabilities,
                              std::uint32_t supportedButtons);
    void sendControllerBattery(std::uint8_t controllerNumber, std::uint8_t batteryState,
                               std::uint8_t percentage);
    void sendInvalidateRefFrames(std::uint64_t firstFrame, std::uint64_t lastFrame);
    void sendRequestIdrFrame();
    void sendFrameFecStatus(const moonlight::FrameFecStatus& status);

  private:
    friend class MoonlightControlChannelTestAccess;

    static constexpr std::size_t kOutboundRingCapacity = 512U;
    static constexpr std::size_t kSlotCount = 256U;

    struct OutboundCommand {
        std::uint32_t session = 0U;
        std::uint8_t count = 1U;
        std::uint8_t len0 = 0U;
        std::uint8_t len1 = 0U;
        std::array<std::uint8_t, moonlight::kMaxControlPlaintextBytes> pkt0{};
        std::array<std::uint8_t, moonlight::kControllerArrivalBytes> pkt1{};
    };
    static_assert(moonlight::kControllerMultiBytes <= moonlight::kMaxControlPlaintextBytes);
    static_assert(moonlight::kControllerArrivalBytes <= sizeof(OutboundCommand::pkt1));

    using OutboundRing = thread::MpscQueue<OutboundCommand, kOutboundRingCapacity>;

    // A sealed-packet slot ENet borrows until ACK/teardown. Sized for the
    // largest plaintext plus the AES-GCM framing. Strictly serialized under
    // outbound_'s turn token while live.
    struct Slot {
        std::array<std::uint8_t, 128> buffer{};
        bool inUse = false;
    };
    static_assert(moonlight::kMaxControlPlaintextBytes +
                      moonlight::crypto::ControlCipher::kOverhead <=
                  sizeof(Slot::buffer));

    using FlushHookFn = void (*)(void*) noexcept;

    bool startWithGen(const std::string& hostIp, std::uint16_t port,
                      const std::array<std::uint8_t, 16>& rikey, std::uint32_t connectData,
                      int timeoutMs, std::uint64_t& outGen);

    void initWakeSocket();
    void closeWakeSocket();
    void signalWake() noexcept;
    void drainWakeSocket() noexcept;

    template <typename Encode> void enqueueDirect(Encode&& encode) noexcept;
    template <typename Encode> void enqueueDeferred(Encode&& encode) noexcept;
    [[nodiscard]] bool takeOutboundTurn() noexcept;
    template <typename Change> void betweenCommands(Change&& change);

    void serviceLoop(ENetSocket socket, std::uint64_t connectGen);
    void waitForWork(ENetSocket socket, bool awaitingAck) noexcept;
    void drainAllInRing(OutboundRing& ring) noexcept;
    static void discardAllThatIsIn(OutboundRing& ring) noexcept;
    std::size_t sealCommand(const OutboundCommand& cmd, bool& queuedAny) noexcept;
    void pingIfDue() noexcept;
    void dispatchReceived(const std::uint8_t* data, std::size_t len);
    void dispatchServerEvent(const moonlight::ServerEvent& ev);
    void notifyLink(bool connected);
    bool canSendOnLink() const noexcept;
    bool sealAndQueue(const std::uint8_t* plaintext, std::size_t len) noexcept;
    bool queuePacket(const std::uint8_t* sealed, std::size_t sealedLen, Slot* slot) noexcept;
    void flushLink() noexcept;
    static void releaseSlot(ENetPacket* packet) noexcept;

    const PacketOpener customOpen_;

    // Cold-only thread-handle handoff lock: NEVER held across blocking I/O,
    // thread::join(), WSAPoll, or TurnQueue::alone(). Never touched by hot
    // threads (SdlInput, UsbReader, MoonlightRx).
    thread::TrackedMutex lifecycleMtx_{"moonlight.lifecycle"};

    // TurnQueue guards the bidirectional ENet engine (host_, peer_, cipher_
    // encCtx_, seq_, slots_, nextSlot_) across input producers and MoonlightRx.
    const std::unique_ptr<thread::TurnQueue<OutboundRing>> outbound_ =
        std::make_unique<thread::TurnQueue<OutboundRing>>();

    ENetHost* host_ = nullptr;
    ENetPeer* peer_ = nullptr;
    moonlight::crypto::ControlCipher cipher_;
    std::uint32_t seq_ = 0U;
    std::array<Slot, kSlotCount> slots_{};
    std::size_t nextSlot_ = 0U;

    // Session generation stamped on every queued command (0 while unkeyed or
    // stopped). Advances strictly monotonically across start() calls so no
    // straggler from an earlier session can ever transmit on a later one.
    std::uint32_t nextSession_ = 1U;
    std::atomic<std::uint32_t> session_{0U};

    // Loopback non-blocking UDP socket created once in ctor and closed only in
    // dtor so overflow/deferred/stop signalWake() is always race-free.
    ENetSocket wakeSock_ = ENET_SOCKET_NULL;
    std::atomic<bool> wakePending_{false};
    std::atomic<std::uint64_t> wakeGen_{0ULL};

    // 256-bit lock-free held Win32 VK bitset so releaseAllKeys() emits explicit
    // key-ups on focus loss or overlay summon without sticking keys.
    std::array<std::atomic<std::uint64_t>, 4> heldVkBits_{};

    // Service-thread timing state (written under turn in start(), read/updated
    // on MoonlightRx).
    std::int64_t lastPingMs_ = 0;
    std::int64_t connectDeadlineMs_ = 0;

    // Synchronous connect() handshake coordination (packed connectGen + status).
    std::uint64_t connectGen_ = 0ULL;
    std::atomic<std::uint64_t> connectState_{0ULL};

    std::thread rxThread_;
    std::atomic<bool> rxThreadActive_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> stopRequested_{false};

    RumbleHandler rumbleHandler_;
    RumbleTriggerHandler triggerHandler_;
    MotionRequestHandler motionHandler_;
    RgbLedHandler ledHandler_;
    AdaptiveTriggersHandler adaptiveTriggersHandler_;
    PlayerLedsHandler playerLedsHandler_;
    HdrModeHandler hdrModeHandler_;
    DisconnectHandler disconnectHandler_;
    LinkHandler linkHandler_;

    // Set on MoonlightRx when the host sends TERMINATION, read on MoonlightRx
    // when the disconnect that follows it arrives.
    bool terminated_ = false;

    // Kept solely for customOpen_ test seams; wiped via sodium_memzero on stop().
    std::array<std::uint8_t, 16> key_{};

    // Test-only seam installed before start()/connect(); nullptr in production.
    FlushHookFn flushHook_ = nullptr;
    void* flushHookCtx_ = nullptr;
};

} // namespace dish::net
