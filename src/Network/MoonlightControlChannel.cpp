// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightControlChannel.h"

#include "core/Bits.h"
#include "core/thread/FixedSlabPool.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#ifdef _WIN32
#include <mswsock.h>
#include <ws2tcpip.h>
#endif

#include <sodium.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <utility>

namespace dish::net {

namespace {

constexpr std::size_t kEnetSlabBlockBytes = 128U;
constexpr std::size_t kEnetSlabCapacity = 2048U;
using EnetSlabPool = thread::FixedSlabPool<kEnetSlabBlockBytes, kEnetSlabCapacity>;

// Every hot-path ENet control struct fits inside one 128-byte slab block so
// direct sends and receives never touch the system heap in steady state.
static_assert(sizeof(ENetPacket) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetOutgoingCommand) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetIncomingCommand) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetAcknowledgement) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetChannel) <= EnetSlabPool::kBlockSize);

// Process-wide pool demanded by C libenet's context-free ENetCallbacks API
// (enet_initialize_with_callbacks carries no userData pointer). Must stay
// trivially destructible so process exit never tears down backing storage
// while ENet callbacks remain registered.
static_assert(std::is_trivially_destructible_v<EnetSlabPool>);

EnetSlabPool& enetSlabPool() noexcept {
    static EnetSlabPool pool;
    return pool;
}

void* ENET_CALLBACK enetSlabMalloc(std::size_t size) noexcept {
    return enetSlabPool().allocate(size);
}

void ENET_CALLBACK enetSlabFree(void* ptr) noexcept { enetSlabPool().deallocate(ptr); }

void ENET_CALLBACK enetNoMemory() noexcept { std::abort(); }

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The PERIODIC_PING cadence every Moonlight client keeps.
constexpr std::int64_t kPingIntervalMs = 500;
constexpr std::int64_t kTerminationAckTimeoutMs = 200;
constexpr std::uint8_t kChannel = 0U;
constexpr std::size_t kChannelCount = 1U;
// Poll ceiling while unacknowledged reliable ENet packets need timely resend clocks.
constexpr int kServicePollMs = 2;
// Coarser poll ceiling when no reliable ENet packets are awaiting acknowledgement;
// overflow/deferred/stop wakes and inbound host datagrams wake WSAPoll immediately.
constexpr int kIdlePollMaxMs = 50;
constexpr std::size_t kMaxReceivedPacketBytes = 320U;
constexpr std::size_t kMaxPendingRx = 16U;

constexpr std::uint64_t kConnectPending = 1ULL;
constexpr std::uint64_t kConnectConnected = 2ULL;
constexpr std::uint64_t kConnectFailed = 3ULL;
constexpr std::uint64_t kConnectStopped = 4ULL;

constexpr std::uint64_t packConnectState(std::uint64_t gen, std::uint64_t status) noexcept {
    return (gen << 3U) | (status & 7ULL);
}

struct PendingRxPacket {
    std::array<std::uint8_t, kMaxReceivedPacketBytes> data{};
    std::size_t len = 0U;
};

struct ServiceStepResult {
    bool justConnected = false;
    bool linkDown = false;
    bool awaitingAck = false;
    bool moreServiceWork = false;
    std::size_t rxCount = 0U;
    std::array<PendingRxPacket, kMaxPendingRx> rxPackets{};
};

} // namespace

bool ensureEnetInitialized() {
    static std::once_flag once;
    static bool initialized = false;
    std::call_once(once, [] {
        // Construct the pool before registering callbacks so its storage is live first.
        enetSlabPool().resetFallbackCount();
        ENetCallbacks callbacks{};
        callbacks.malloc = &enetSlabMalloc;
        callbacks.free = &enetSlabFree;
        callbacks.no_memory = &enetNoMemory;
        const ENetVersion enetVersion = (static_cast<ENetVersion>(ENET_VERSION_MAJOR) << 16U) |
                                        (static_cast<ENetVersion>(ENET_VERSION_MINOR) << 8U) |
                                        static_cast<ENetVersion>(ENET_VERSION_PATCH);
        initialized = enet_initialize_with_callbacks(enetVersion, &callbacks) == 0;
    });
    return initialized;
}

std::uint64_t enetSlabFallbackAllocations() noexcept {
    return enetSlabPool().fallbackAllocations();
}

std::size_t enetSlabInUse() noexcept { return enetSlabPool().inUse(); }

MoonlightControlChannel::MoonlightControlChannel(PacketOpener opener)
    : customOpen_(std::move(opener)) {
    if (!ensureEnetInitialized()) { return; }
    initWakeSocket();
}

MoonlightControlChannel::~MoonlightControlChannel() {
    stop(false);
    closeWakeSocket();
}

void MoonlightControlChannel::initWakeSocket() {
#ifdef _WIN32
    const SOCKET sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) { return; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    int len = static_cast<int>(sizeof(addr));
    u_long nonBlocking = 1UL;
    if (::bind(sock, reinterpret_cast<const sockaddr*>(&addr), len) != 0 ||
        ::getsockname(sock, reinterpret_cast<sockaddr*>(&addr), &len) != 0 ||
        ::connect(sock, reinterpret_cast<const sockaddr*>(&addr), len) != 0 ||
        ::ioctlsocket(sock, FIONBIO, &nonBlocking) != 0) {
        ::closesocket(sock);
        return;
    }
    wakeSock_ = sock;
#endif
}

void MoonlightControlChannel::closeWakeSocket() {
#ifdef _WIN32
    if (wakeSock_ != ENET_SOCKET_NULL) {
        ::closesocket(wakeSock_);
        wakeSock_ = ENET_SOCKET_NULL;
    }
#endif
}

void MoonlightControlChannel::signalWake() noexcept {
#ifdef _WIN32
    if (wakeSock_ == ENET_SOCKET_NULL) { return; }
    wakeGen_.fetch_add(1ULL, std::memory_order_seq_cst);
    if (wakePending_.exchange(true, std::memory_order_seq_cst)) { return; }
    const char byte = 1;
    if (::send(wakeSock_, &byte, 1, 0) == SOCKET_ERROR) {
        wakePending_.store(false, std::memory_order_release);
    }
#endif
}

void MoonlightControlChannel::drainWakeSocket() noexcept {
#ifdef _WIN32
    if (wakeSock_ == ENET_SOCKET_NULL) { return; }
    const std::uint64_t genBefore = wakeGen_.load(std::memory_order_seq_cst);
    std::array<char, 64> drain{};
    while (::recv(wakeSock_, drain.data(), static_cast<int>(drain.size()), 0) > 0) {}
    wakePending_.store(false, std::memory_order_seq_cst);
    if (wakeGen_.load(std::memory_order_seq_cst) != genBefore) {
        if (!wakePending_.exchange(true, std::memory_order_seq_cst)) {
            const char byte = 1;
            if (::send(wakeSock_, &byte, 1, 0) == SOCKET_ERROR) {
                wakePending_.store(false, std::memory_order_release);
            }
        }
    }
#endif
}

void MoonlightControlChannel::releaseSlot(ENetPacket* packet) noexcept {
    if (packet == nullptr || packet->userData == nullptr) { return; }
    // Every ENet call (including ACK freeCallback inside enet_host_service and
    // disconnect/destroy teardown) executes under outbound_'s turn, so
    // Slot::inUse is strictly serialized across all threads.
    static_cast<Slot*>(packet->userData)->inUse = false;
}

template <typename Change> void MoonlightControlChannel::betweenCommands(Change&& change) {
    bool queuedAny = false;
    const bool drained = outbound_->alone(
        std::forward<Change>(change), kMostPerCall,
        [this, &queuedAny](const OutboundCommand& item) noexcept -> std::size_t {
            return sealCommand(item, queuedAny);
        },
        [this, &queuedAny]() noexcept {
            if (queuedAny) {
                flushLink();
                queuedAny = false;
            }
        });
    if (!drained) { signalWake(); }
}

bool MoonlightControlChannel::startWithGen(const std::string& hostIp, std::uint16_t port,
                                           const std::array<std::uint8_t, 16>& rikey,
                                           std::uint32_t connectData, int timeoutMs,
                                           std::uint64_t& outGen) {
    stop(false);
    if (!ensureEnetInitialized()) { return false; }

    ENetAddress address{};
    if (enet_address_set_host(&address, hostIp.c_str()) != 0) { return false; }
    enet_address_set_port(&address, port);

    std::uint64_t gen = 0ULL;
    {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        stopRequested_.store(false, std::memory_order_release);
        gen = ++connectGen_;
        connectState_.store(packConnectState(gen, kConnectPending), std::memory_order_release);
    }
    outGen = gen;

    auto socket = ENET_SOCKET_NULL;
    bool started = false;
    betweenCommands([&](OutboundRing& ring) {
        discardAllThatIsIn(ring);
        if (stopRequested_.load(std::memory_order_acquire)) { return; }
        key_ = rikey;
        terminated_ = false;
        if (!cipher_.setKey(rikey)) {
            cipher_.clearKey();
            sodium_memzero(key_.data(), key_.size());
            return;
        }
        seq_ = 0U;
        for (auto& slot : slots_) { slot.inUse = false; }
        nextSlot_ = 0U;
        for (auto& word : heldVkBits_) { word.store(0ULL, std::memory_order_relaxed); }

        host_ = enet_host_create(address.address.ss_family, nullptr, 1, kChannelCount, 0, 0);
        if (host_ == nullptr) {
            cipher_.clearKey();
            sodium_memzero(key_.data(), key_.size());
            return;
        }
#ifdef _WIN32
        // Prevent ICMP Port Unreachable responses from tearing down the ENet
        // socket and mark outbound IPv4 control datagrams DSCP EF (best effort).
        BOOL connReset = FALSE;
        DWORD bytesReturned = 0UL;
#ifndef SIO_UDP_CONNRESET
        constexpr DWORD kConnResetIoctl = _WSAIOW(IOC_VENDOR, 12);
#else
        constexpr DWORD kConnResetIoctl = SIO_UDP_CONNRESET;
#endif
        ::WSAIoctl(host_->socket, kConnResetIoctl, &connReset, sizeof(connReset), nullptr, 0UL,
                   &bytesReturned, nullptr, nullptr);
        if (address.address.ss_family == AF_INET) {
            DWORD tos = 0xB8UL;
            ::setsockopt(host_->socket, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&tos),
                         sizeof(tos));
        }
#endif
        peer_ = enet_host_connect(host_, &address, kChannelCount, connectData);
        if (peer_ == nullptr) {
            enet_host_destroy(host_);
            host_ = nullptr;
            cipher_.clearKey();
            sodium_memzero(key_.data(), key_.size());
            return;
        }
        socket = host_->socket;
        const std::int64_t now = steadyNowMs();
        lastPingMs_ = now;
        connectDeadlineMs_ = now + std::max<std::int64_t>(1, timeoutMs);

        const std::uint32_t next = nextSession_;
        ++nextSession_;
        if (nextSession_ == 0U) { nextSession_ = 1U; }
        session_.store(next, std::memory_order_release);
        started = true;
    });

    if (!started) {
        std::uint64_t expected = packConnectState(gen, kConnectPending);
        if (connectState_.compare_exchange_strong(expected, packConnectState(gen, kConnectFailed),
                                                  std::memory_order_acq_rel)) {
            connectState_.notify_all();
        }
        return false;
    }

    drainWakeSocket();

    bool cancelledBeforeSpawn = false;
    {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        if (stopRequested_.load(std::memory_order_acquire)) {
            cancelledBeforeSpawn = true;
        } else {
            connected_.store(false, std::memory_order_release);
            running_.store(true, std::memory_order_release);
            rxThreadActive_.store(true, std::memory_order_release);
            rxThread_ = std::thread(&MoonlightControlChannel::serviceLoop, this, socket, gen);
        }
    }

    if (cancelledBeforeSpawn) {
        betweenCommands([this](OutboundRing& ring) {
            connected_.store(false, std::memory_order_release);
            session_.store(0U, std::memory_order_release);
            discardAllThatIsIn(ring);
            if (peer_ != nullptr) {
                enet_peer_reset(peer_);
                peer_ = nullptr;
            }
            if (host_ != nullptr) {
                enet_host_destroy(host_);
                host_ = nullptr;
            }
            cipher_.clearKey();
            sodium_memzero(key_.data(), key_.size());
        });
        return false;
    }

    return true;
}

bool MoonlightControlChannel::start(const std::string& hostIp, std::uint16_t port,
                                    const std::array<std::uint8_t, 16>& rikey,
                                    std::uint32_t connectData, int timeoutMs) {
    std::uint64_t gen = 0ULL;
    return startWithGen(hostIp, port, rikey, connectData, timeoutMs, gen);
}

bool MoonlightControlChannel::connect(const std::string& hostIp, std::uint16_t port,
                                      const std::array<std::uint8_t, 16>& rikey,
                                      std::uint32_t connectData, int timeoutMs) {
    std::uint64_t gen = 0ULL;
    if (!startWithGen(hostIp, port, rikey, connectData, timeoutMs, gen)) { return false; }

    const std::uint64_t pending = packConnectState(gen, kConnectPending);
    std::uint64_t state = connectState_.load(std::memory_order_acquire);
    while (state == pending) {
        connectState_.wait(pending, std::memory_order_acquire);
        state = connectState_.load(std::memory_order_acquire);
    }

    if (state == packConnectState(gen, kConnectConnected) &&
        !stopRequested_.load(std::memory_order_acquire)) {
        return true;
    }
    if (state == packConnectState(gen, kConnectFailed)) { stop(false); }
    return false;
}

void MoonlightControlChannel::stop(bool sendTermination) {
    connected_.store(false, std::memory_order_release);
    stopRequested_.store(true, std::memory_order_release);
    running_.store(false, std::memory_order_release);

    std::uint64_t curState = connectState_.load(std::memory_order_acquire);
    while ((curState & 7ULL) == kConnectPending) {
        const std::uint64_t stopped = packConnectState(curState >> 3U, kConnectStopped);
        if (connectState_.compare_exchange_weak(curState, stopped, std::memory_order_acq_rel,
                                                std::memory_order_acquire)) {
            connectState_.notify_all();
            break;
        }
    }

    // Wake MoonlightRx immediately so it exits WSAPoll ahead of any TERMINATION ACK wait.
    signalWake();

    betweenCommands([this, sendTermination](OutboundRing& ring) {
        // Re-clear under the turn so a concurrent ENET_EVENT_TYPE_CONNECT on
        // MoonlightRx can never leave connected_ == true after stop() takes over.
        connected_.store(false, std::memory_order_release);
        drainAllInRing(ring);
        if (sendTermination && canSendOnLink()) {
            std::array<std::uint8_t, moonlight::kTerminationBytes> term{};
            const std::size_t len = moonlight::encodeTermination(term.data());
            if (sealAndQueue(term.data(), len)) {
                flushLink();
                // Wait briefly for the peer to acknowledge queued reliable packets and
                // TERMINATION before sending an unsequenced DISCONNECT, which otherwise causes
                // ENet on the peer to reset its receive queue if read in the same poll batch.
                const std::int64_t ackDeadline = steadyNowMs() + kTerminationAckTimeoutMs;
                thread::blockingRegion("enet.teardown");
                while (host_ != nullptr && peer_ != nullptr &&
                       enet_peer_has_outgoing_commands(peer_) != 0) {
                    const std::int64_t remaining = ackDeadline - steadyNowMs();
                    if (remaining <= 0) { break; }
#ifdef _WIN32
                    WSAPOLLFD pfd{};
                    pfd.fd = host_->socket;
                    pfd.events = POLLRDNORM;
                    const int waitMs = static_cast<int>(std::min<std::int64_t>(remaining, 5));
                    const int ready = ::WSAPoll(&pfd, 1UL, waitMs);
                    if (ready < 0) { break; }
#else
                    enet_uint32 cond = ENET_SOCKET_WAIT_RECEIVE;
                    (void)enet_socket_wait(
                        host_->socket, &cond,
                        static_cast<enet_uint32>(std::min<std::int64_t>(remaining, 5)));
#endif
                    ENetEvent ev{};
                    while (enet_host_service(host_, &ev, 0) > 0) {
                        if (ev.type == ENET_EVENT_TYPE_RECEIVE && ev.packet != nullptr) {
                            enet_packet_destroy(ev.packet);
                        }
                    }
                }
            }
        }
        if (peer_ != nullptr) {
            thread::blockingRegion("enet.teardown");
            enet_peer_disconnect_now(peer_, 0);
            peer_ = nullptr;
        }
        session_.store(0U, std::memory_order_release);
        discardAllThatIsIn(ring);
    });

    signalWake();

    std::thread toJoin;
    {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        toJoin = std::move(rxThread_);
    }
    if (toJoin.joinable()) {
        toJoin.join();
        rxThreadActive_.store(false, std::memory_order_release);
        rxThreadActive_.notify_all();
    } else {
        rxThreadActive_.wait(true, std::memory_order_acquire);
    }

    betweenCommands([this](OutboundRing& ring) {
        discardAllThatIsIn(ring);
        if (host_ != nullptr) {
            thread::blockingRegion("enet.teardown");
            enet_host_destroy(host_);
            host_ = nullptr;
        }
        peer_ = nullptr;
        for (auto& slot : slots_) { slot.inUse = false; }
        nextSlot_ = 0U;
        seq_ = 0U;
        cipher_.clearKey();
        sodium_memzero(key_.data(), key_.size());
    });
    drainWakeSocket();
}

template <typename Encode> void MoonlightControlChannel::enqueueDirect(Encode&& encode) noexcept {
    const std::uint32_t session = session_.load(std::memory_order_acquire);
    if (session == 0U || !connected_.load(std::memory_order_acquire)) { return; }
    const bool pushed = outbound_->leave([session, &encode](OutboundCommand& dst) noexcept {
        dst.session = session;
        encode(dst);
    });
    if (!pushed) { return; }
    if (!takeOutboundTurn()) { signalWake(); }
}

template <typename Encode> void MoonlightControlChannel::enqueueDeferred(Encode&& encode) noexcept {
    const std::uint32_t session = session_.load(std::memory_order_acquire);
    if (session == 0U || !connected_.load(std::memory_order_acquire)) { return; }
    const bool pushed = outbound_->leave([session, &encode](OutboundCommand& dst) noexcept {
        dst.session = session;
        encode(dst);
    });
    if (!pushed) { return; }
    signalWake();
}

bool MoonlightControlChannel::takeOutboundTurn() noexcept {
    bool queuedAny = false;
    return outbound_->takeTurn(
        kMostPerCall,
        [this, &queuedAny](const OutboundCommand& item) noexcept -> std::size_t {
            return sealCommand(item, queuedAny);
        },
        [this, &queuedAny]() noexcept {
            if (queuedAny) {
                flushLink();
                queuedAny = false;
            }
        });
}

void MoonlightControlChannel::sendControllerState(const moonlight::ControllerState& state) {
    enqueueDirect([&state](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeControllerMulti(state, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendControllerArrival(std::uint8_t controllerNumber,
                                                    std::uint8_t controllerType,
                                                    std::uint8_t capabilities,
                                                    std::uint32_t supportedButtons) {
    enqueueDeferred([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerArrival(
            controllerNumber, controllerType, capabilities, supportedButtons, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendControllerReplug(std::uint8_t controllerNumber,
                                                   std::uint16_t otherPadsMask,
                                                   std::uint8_t controllerType,
                                                   std::uint8_t capabilities,
                                                   std::uint32_t supportedButtons) {
    moonlight::ControllerState unplug;
    unplug.controllerNumber = controllerNumber;
    unplug.activeGamepadMask = otherPadsMask;
    enqueueDeferred([&unplug, controllerNumber, controllerType, capabilities,
                     supportedButtons](OutboundCommand& dst) noexcept {
        dst.count = 2U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeControllerMulti(unplug, dst.pkt0.data()));
        dst.len1 = static_cast<std::uint8_t>(moonlight::encodeControllerArrival(
            controllerNumber, controllerType, capabilities, supportedButtons, dst.pkt1.data()));
    });
}

void MoonlightControlChannel::sendControllerMotion(std::uint8_t controllerNumber,
                                                   std::uint8_t motionType, float x, float y,
                                                   float z) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerMotion(
            controllerNumber, motionType, x, y, z, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendControllerTouch(std::uint8_t controllerNumber,
                                                  std::uint8_t eventType, std::uint32_t pointerId,
                                                  float x, float y, float pressure) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerTouch(
            controllerNumber, eventType, pointerId, x, y, pressure, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendControllerBattery(std::uint8_t controllerNumber,
                                                    std::uint8_t batteryState,
                                                    std::uint8_t percentage) {
    enqueueDeferred([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerBattery(
            controllerNumber, batteryState, percentage, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendKeyboardEvent(bool down, std::uint16_t keyCode,
                                                std::uint8_t modifiers, std::uint8_t flags) {
    const auto vk = static_cast<std::uint8_t>(keyCode & 0xFFU);
    const auto wordIdx = static_cast<std::size_t>(vk >> 6U);
    const std::uint64_t bit = std::uint64_t{1ULL} << (vk & 63U);
    if (down) {
        heldVkBits_[wordIdx].fetch_or(bit, std::memory_order_relaxed);
    } else {
        heldVkBits_[wordIdx].fetch_and(~bit, std::memory_order_relaxed);
    }
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(
            moonlight::encodeKeyboardEvent(down, keyCode, modifiers, flags, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::releaseAllKeys() {
    for (std::size_t wordIdx = 0U; wordIdx < heldVkBits_.size(); ++wordIdx) {
        std::uint64_t mask = heldVkBits_[wordIdx].exchange(0ULL, std::memory_order_relaxed);
        while (mask != 0ULL) {
            const std::uint64_t lsb = mask & (~mask + 1ULL);
            unsigned int bitPos = 0U;
            while (((lsb >> bitPos) & 1ULL) == 0ULL && bitPos < 63U) { ++bitPos; }
            const auto vk = static_cast<std::uint16_t>(
                0x8000U | ((wordIdx << 6U) + static_cast<std::size_t>(bitPos)));
            enqueueDirect([vk](OutboundCommand& dst) noexcept {
                dst.count = 1U;
                dst.len0 = static_cast<std::uint8_t>(
                    moonlight::encodeKeyboardEvent(false, vk, 0U, 0U, dst.pkt0.data()));
                dst.len1 = 0U;
            });
            mask &= (mask - 1ULL);
        }
    }
}

void MoonlightControlChannel::sendUtf8Text(const std::uint8_t* utf8, std::size_t len) {
    if (utf8 == nullptr || len == 0U) { return; }
    std::size_t off = 0U;
    while (off < len) {
        const std::size_t chunk = std::min(len - off, moonlight::kUtf8TextMaxBytes);
        enqueueDirect([ptr = utf8 + off, chunk](OutboundCommand& dst) noexcept {
            dst.count = 1U;
            dst.len0 =
                static_cast<std::uint8_t>(moonlight::encodeUtf8Text(ptr, chunk, dst.pkt0.data()));
            dst.len1 = 0U;
        });
        off += chunk;
    }
}

void MoonlightControlChannel::sendMouseMoveAbs(std::int16_t x, std::int16_t y,
                                               std::int16_t refWidth, std::int16_t refHeight) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(
            moonlight::encodeMouseMoveAbs(x, y, refWidth, refHeight, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeMouseMoveRel(dx, dy, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendMouseButton(bool down, std::uint8_t button) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeMouseButton(down, button, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendMouseScrollV(std::int16_t scrollAmount) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeMouseScrollV(scrollAmount, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendMouseScrollH(std::int16_t scrollAmount) {
    enqueueDirect([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeMouseScrollH(scrollAmount, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendTouchInput(const moonlight::TouchInputEvent& ev) {
    enqueueDirect([&ev](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodeTouchInput(ev, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendPenInput(const moonlight::PenInputEvent& ev) {
    enqueueDirect([&ev](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodePenInput(ev, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendInvalidateRefFrames(std::uint64_t firstFrame,
                                                      std::uint64_t lastFrame) {
    enqueueDeferred([=](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(
            moonlight::encodeInvalidateRefFrames(firstFrame, lastFrame, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendRequestIdrFrame() {
    enqueueDeferred([](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 = static_cast<std::uint8_t>(moonlight::encodeRequestIdrFrame(dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::sendFrameFecStatus(const moonlight::FrameFecStatus& status) {
    enqueueDeferred([&status](OutboundCommand& dst) noexcept {
        dst.count = 1U;
        dst.len0 =
            static_cast<std::uint8_t>(moonlight::encodeFrameFecStatus(status, dst.pkt0.data()));
        dst.len1 = 0U;
    });
}

void MoonlightControlChannel::notifyLink(bool connected) {
    if (linkHandler_) { linkHandler_(connected); }
}

bool MoonlightControlChannel::canSendOnLink() const noexcept {
    return host_ != nullptr && peer_ != nullptr && peer_->state == ENET_PEER_STATE_CONNECTED &&
           cipher_.hasKey();
}

void MoonlightControlChannel::flushLink() noexcept {
    if (flushHook_ != nullptr) { flushHook_(flushHookCtx_); }
    if (host_ == nullptr) { return; }
    enet_host_flush(host_);
}

bool MoonlightControlChannel::queuePacket(const std::uint8_t* sealed, std::size_t sealedLen,
                                          Slot* slot) noexcept {
    ENetPacket* packet = nullptr;
    if (slot != nullptr) {
        packet = enet_packet_create(nullptr, 0U,
                                    static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) |
                                        static_cast<enet_uint32>(ENET_PACKET_FLAG_NO_ALLOCATE));
        if (packet != nullptr) {
            packet->data = slot->buffer.data();
            packet->dataLength = sealedLen;
            packet->userData = slot;
            packet->freeCallback = &MoonlightControlChannel::releaseSlot;
            slot->inUse = true;
        }
    } else {
        // Ring exhausted (deep unacked backlog): fall back to a copying send
        // served by the 128-byte ENet slab pool rather than dropping input.
        packet = enet_packet_create(sealed, sealedLen,
                                    static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE));
    }
    if (packet == nullptr) { return false; }
    if (enet_peer_send(peer_, kChannel, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    return true;
}

bool MoonlightControlChannel::sealAndQueue(const std::uint8_t* plaintext,
                                           std::size_t len) noexcept {
    if (!canSendOnLink() || plaintext == nullptr || len == 0U) { return false; }
    Slot* slot = nullptr;
    for (std::size_t i = 0U; i < kSlotCount; ++i) {
        Slot& candidate = slots_[(nextSlot_ + i) % kSlotCount];
        if (!candidate.inUse) {
            slot = &candidate;
            nextSlot_ = ((nextSlot_ + i) % kSlotCount) + 1U;
            break;
        }
    }

    if (slot != nullptr) {
        const std::size_t sealedLen = cipher_.seal(seq_, plaintext, len, slot->buffer.data());
        if (sealedLen == 0U) { return false; }
        ++seq_;
        return queuePacket(slot->buffer.data(), sealedLen, slot);
    }

    std::array<std::uint8_t,
               moonlight::kMaxControlPlaintextBytes + moonlight::crypto::ControlCipher::kOverhead>
        fallback{};
    const std::size_t sealedLen = cipher_.seal(seq_, plaintext, len, fallback.data());
    if (sealedLen == 0U) { return false; }
    ++seq_;
    return queuePacket(fallback.data(), sealedLen, nullptr);
}

std::size_t MoonlightControlChannel::sealCommand(const OutboundCommand& cmd,
                                                 bool& queuedAny) noexcept {
    const std::uint32_t current = session_.load(std::memory_order_relaxed);
    if (current == 0U || cmd.session != current || !canSendOnLink()) { return 1U; }

    if (cmd.len0 > 0U && sealAndQueue(cmd.pkt0.data(), cmd.len0)) { queuedAny = true; }
    if (cmd.count == 2U) {
        if (cmd.len1 > 0U && sealAndQueue(cmd.pkt1.data(), cmd.len1)) { queuedAny = true; }
        return 2U;
    }
    return 1U;
}

void MoonlightControlChannel::drainAllInRing(OutboundRing& ring) noexcept {
    bool queuedAny = false;
    std::size_t drained = 0U;
    const auto sendOne = [this, &queuedAny, &drained](const OutboundCommand& item) noexcept {
        drained += sealCommand(item, queuedAny);
    };
    for (std::size_t n = 0U; n < kOutboundRingCapacity && ring.consume(sendOne); ++n) {}
    if (queuedAny && drained > 0U) { flushLink(); }
}

void MoonlightControlChannel::discardAllThatIsIn(OutboundRing& ring) noexcept {
    for (std::size_t n = 0U;
         n < kOutboundRingCapacity && ring.consume([](const OutboundCommand&) noexcept {}); ++n) {}
}

void MoonlightControlChannel::pingIfDue() noexcept {
    if (!canSendOnLink()) { return; }
    const std::int64_t now = steadyNowMs();
    if (now - lastPingMs_ < kPingIntervalMs) { return; }
    lastPingMs_ = now;
    std::array<std::uint8_t, moonlight::kPeriodicPingBytes> ping{};
    const std::size_t len = moonlight::encodePeriodicPing(ping.data());
    if (sealAndQueue(ping.data(), len)) { flushLink(); }
}

void MoonlightControlChannel::dispatchServerEvent(const moonlight::ServerEvent& ev) {
    switch (ev.type) {
    case moonlight::ServerEventType::Rumble:
        if (rumbleHandler_) { rumbleHandler_(ev.rumble); }
        break;
    case moonlight::ServerEventType::RumbleTriggers:
        if (triggerHandler_) { triggerHandler_(ev.triggers); }
        break;
    case moonlight::ServerEventType::MotionEvent:
        if (motionHandler_) { motionHandler_(ev.motion); }
        break;
    case moonlight::ServerEventType::RgbLed:
        if (ledHandler_) { ledHandler_(ev.led); }
        break;
    case moonlight::ServerEventType::AdaptiveTriggers:
        if (adaptiveTriggersHandler_) { adaptiveTriggersHandler_(ev.adaptiveTriggers); }
        break;
    case moonlight::ServerEventType::PlayerLeds:
        if (playerLedsHandler_) { playerLedsHandler_(ev.playerLeds); }
        break;
    case moonlight::ServerEventType::HdrMode:
        if (hdrModeHandler_) { hdrModeHandler_(ev.hdrMode); }
        break;
    case moonlight::ServerEventType::Termination:
        terminated_ = true;
        break;
    case moonlight::ServerEventType::Unknown:
        break;
    }
}

// Runs strictly outside outbound_'s turn on MoonlightRx (uses ControlCipher's
// dedicated inbound decCtx_).
void MoonlightControlChannel::dispatchReceived(const std::uint8_t* data, std::size_t len) {
    if (data == nullptr || len == 0U) { return; }
    if (customOpen_) {
        const auto opened = customOpen_(key_, data, len);
        if (!opened.has_value()) { return; }
        const auto ev = moonlight::decodeServerEvent(opened->data(), opened->size());
        if (!ev.has_value()) { return; }
        dispatchServerEvent(*ev);
        return;
    }
    std::array<std::uint8_t, kMaxReceivedPacketBytes> plaintext{};
    const auto opened = cipher_.open(data, len, plaintext.data(), plaintext.size());
    if (!opened.has_value()) { return; }
    const auto ev = moonlight::decodeServerEvent(plaintext.data(), *opened);
    if (!ev.has_value()) { return; }
    dispatchServerEvent(*ev);
}

void MoonlightControlChannel::waitForWork(ENetSocket socket, bool awaitingAck) noexcept {
    int timeoutMs = kServicePollMs;
    if (connected_.load(std::memory_order_acquire) && !awaitingAck) {
        const std::int64_t elapsed = steadyNowMs() - lastPingMs_;
        const std::int64_t remaining = std::max<std::int64_t>(1, kPingIntervalMs - elapsed);
        timeoutMs = static_cast<int>(std::min<std::int64_t>(remaining, kIdlePollMaxMs));
    }
    if (wakeSock_ == ENET_SOCKET_NULL) { timeoutMs = std::min(timeoutMs, kServicePollMs); }

    thread::blockingRegion("enet.wait");
#ifdef _WIN32
    std::array<WSAPOLLFD, 2> fds{};
    fds[0].fd = socket;
    fds[0].events = POLLRDNORM;
    ULONG nfds = 1UL;
    if (wakeSock_ != ENET_SOCKET_NULL) {
        fds[1].fd = wakeSock_;
        fds[1].events = POLLRDNORM;
        nfds = 2UL;
    }
    static_cast<void>(::WSAPoll(fds.data(), nfds, timeoutMs));
#else
    enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
    static_cast<void>(enet_socket_wait(socket, &condition, static_cast<enet_uint32>(timeoutMs)));
#endif
}

void MoonlightControlChannel::serviceLoop(ENetSocket socket, std::uint64_t connectGen) {
    const thread::ScopedThreadRole role(thread::ThreadRole::MoonlightRx);
    const source::ScopedThreadPriority priority(thread::ThreadRole::MoonlightRx);

    bool announcedConnect = false;

    while (running_.load(std::memory_order_acquire)) {
        // Drain wakeSock_ BEFORE taking the turn: any overflow/deferred/stop
        // signalWake() that runs after this point leaves a datagram queued on
        // wakeSock_ so WSAPoll returns immediately with zero lost wakeups.
        drainWakeSocket();
        if (!running_.load(std::memory_order_acquire)) { break; }

        ServiceStepResult step{};
        bool queuedInTurn = false;
        bool flushedInTurn = false;
        const bool outboundDrained = outbound_->alone(
            [&](OutboundRing& ring) {
                if (!running_.load(std::memory_order_acquire) || host_ == nullptr) { return; }
                pingIfDue();
                for (;;) {
                    if (step.rxCount >= kMaxPendingRx) {
                        step.moreServiceWork = true;
                        break;
                    }
                    ENetEvent event{};
                    const int status = enet_host_service(host_, &event, 0);
                    if (status <= 0) {
                        if (status < 0) { step.linkDown = true; }
                        break;
                    }
                    switch (event.type) {
                    case ENET_EVENT_TYPE_CONNECT:
                        if (running_.load(std::memory_order_acquire) &&
                            !stopRequested_.load(std::memory_order_acquire)) {
                            connected_.store(true, std::memory_order_release);
                            if (!announcedConnect) {
                                announcedConnect = true;
                                step.justConnected = true;
                            }
                        }
                        break;
                    case ENET_EVENT_TYPE_DISCONNECT:
                        connected_.store(false, std::memory_order_release);
                        session_.store(0U, std::memory_order_release);
                        discardAllThatIsIn(ring);
                        step.linkDown = true;
                        break;
                    case ENET_EVENT_TYPE_RECEIVE:
                        if (event.packet != nullptr) {
                            if (event.packet->data != nullptr && event.packet->dataLength > 0U &&
                                event.packet->dataLength <= kMaxReceivedPacketBytes) {
                                auto& dst = step.rxPackets[step.rxCount++];
                                std::memcpy(dst.data.data(), event.packet->data,
                                            event.packet->dataLength);
                                dst.len = event.packet->dataLength;
                            }
                            enet_packet_destroy(event.packet);
                        }
                        break;
                    case ENET_EVENT_TYPE_NONE:
                    default:
                        break;
                    }
                    if (step.linkDown || !running_.load(std::memory_order_acquire)) { break; }
                }
                step.awaitingAck = peer_ != nullptr && enet_peer_has_outgoing_commands(peer_) != 0;
            },
            kMostPerCall,
            [this, &queuedInTurn](const OutboundCommand& item) noexcept -> std::size_t {
                return sealCommand(item, queuedInTurn);
            },
            [this, &queuedInTurn, &flushedInTurn]() noexcept {
                if (queuedInTurn) {
                    flushLink();
                    queuedInTurn = false;
                    flushedInTurn = true;
                }
            });

        // Inbound decryption and user callbacks run strictly outside the turn.
        if (step.justConnected && !stopRequested_.load(std::memory_order_acquire)) {
            notifyLink(true);
            std::uint64_t expected = packConnectState(connectGen, kConnectPending);
            if (connectState_.compare_exchange_strong(
                    expected, packConnectState(connectGen, kConnectConnected),
                    std::memory_order_acq_rel)) {
                connectState_.notify_all();
            }
        }
        for (std::size_t i = 0U; i < step.rxCount; ++i) {
            if (!running_.load(std::memory_order_acquire)) { break; }
            dispatchReceived(step.rxPackets[i].data.data(), step.rxPackets[i].len);
        }

        const bool connectTimedOut = !announcedConnect &&
                                     !connected_.load(std::memory_order_acquire) &&
                                     !step.linkDown && steadyNowMs() > connectDeadlineMs_;
        if (step.linkDown || connectTimedOut) {
            if (!announcedConnect) {
                std::uint64_t expected = packConnectState(connectGen, kConnectPending);
                if (connectState_.compare_exchange_strong(
                        expected, packConnectState(connectGen, kConnectFailed),
                        std::memory_order_acq_rel)) {
                    connectState_.notify_all();
                }
            }
            if (!stopRequested_.load(std::memory_order_acquire)) {
                notifyLink(false);
                if (announcedConnect && disconnectHandler_) { disconnectHandler_(terminated_); }
            }
            running_.store(false, std::memory_order_release);
            break;
        }
        if (!running_.load(std::memory_order_acquire)) { break; }

        if (!outboundDrained || step.moreServiceWork) { continue; }

        waitForWork(socket, step.awaitingAck || flushedInTurn);
    }

    // Disconnect peer on spontaneous link drop / connect timeout only; when
    // stop() requested shutdown, stop() owns the final ring drain, optional
    // TERMINATION send, and peer disconnect under the turn.
    if (!stopRequested_.load(std::memory_order_acquire)) {
        betweenCommands([this](OutboundRing& ring) {
            if (stopRequested_.load(std::memory_order_acquire)) { return; }
            connected_.store(false, std::memory_order_release);
            session_.store(0U, std::memory_order_release);
            discardAllThatIsIn(ring);
            if (peer_ != nullptr) {
                thread::blockingRegion("enet.teardown");
                enet_peer_disconnect_now(peer_, 0);
                peer_ = nullptr;
            }
        });
    }

    std::uint64_t expected = packConnectState(connectGen, kConnectPending);
    if (connectState_.compare_exchange_strong(
            expected, packConnectState(connectGen, kConnectFailed), std::memory_order_acq_rel)) {
        connectState_.notify_all();
    }
}

} // namespace dish::net
