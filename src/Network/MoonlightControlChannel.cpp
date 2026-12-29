// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightControlChannel.h"

#include "core/Bits.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#ifdef _WIN32
#include <mswsock.h>
#include <ws2tcpip.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <utility>

namespace dish::net {

namespace {

// One process-wide ENet init, reference-counted so overlapping channels share it.
thread::TrackedMutex g_enetMtx{"moonlight.enet"};
int g_enetRefs = 0;

// The PERIODIC_PING cadence every Moonlight client keeps.
constexpr std::chrono::milliseconds kKeepaliveInterval{500};

// Poll ceiling while unacknowledged reliable ENet packets need timely resend clocks.
constexpr int kAckPollMs = 2;
// Coarser poll ceiling when no reliable ENet packets are awaiting acknowledgement; outbound
// producer pushes and inbound host datagrams wake WSAPoll immediately.
constexpr int kIdlePollMs = 50;

} // namespace

void moonlightEnetRef() {
    const std::lock_guard<thread::TrackedMutex> lock(g_enetMtx);
    if (g_enetRefs == 0) { enet_initialize(); }
    ++g_enetRefs;
}

void moonlightEnetUnref() {
    const std::lock_guard<thread::TrackedMutex> lock(g_enetMtx);
    if (g_enetRefs > 0) {
        --g_enetRefs;
        if (g_enetRefs == 0) { enet_deinitialize(); }
    }
}

MoonlightControlChannel::MoonlightControlChannel(PacketOpener opener)
    : customOpen_(std::move(opener)) {
    moonlightEnetRef();
    enetRef_ = true;
    initWakeSocket();
}

MoonlightControlChannel::~MoonlightControlChannel() {
    disconnect();
    closeWakeSocket();
    if (enetRef_) { moonlightEnetUnref(); }
}

void MoonlightControlChannel::initWakeSocket() {
#ifdef _WIN32
    const SOCKET sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) { return; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    int len = static_cast<int>(sizeof(addr));
    u_long nonBlocking = 1;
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

void MoonlightControlChannel::releaseTxSlab(ENetPacket* packet) noexcept {
    if (packet == nullptr || packet->userData == nullptr) { return; }
    static_cast<TxSlab*>(packet->userData)->inUse.store(false, std::memory_order_release);
}

bool MoonlightControlChannel::connect(const std::string& hostIp, std::uint16_t port,
                                      const std::array<std::uint8_t, 16>& rikey,
                                      std::uint32_t connectData, int timeoutMs) {
    disconnect();

    {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        key_ = rikey;
        terminated_ = false;
        cancelled_ = false;
        sealer_ = std::make_unique<moonlight::crypto::ControlSealer>(key_);
        opener_ = customOpen_ ? nullptr : std::make_unique<moonlight::crypto::ControlOpener>(key_);
        if (!sealer_->ok() || (!customOpen_ && !opener_->ok())) {
            sealer_.reset();
            opener_.reset();
            return false;
        }
        seq_ = 0;
    }

    // LOCALS UNTIL THE LINK IS UP. A disconnect() landing mid-handshake sets cancelled_, so this
    // link is torn down here rather than published.
    ENetHost* host = enet_host_create(AF_INET, nullptr, 1, 1, 0, 0);
    if (host == nullptr) { return false; }
#ifdef _WIN32
    // Prevent ICMP Port Unreachable responses from tearing down the ENet socket
    // and mark outbound control datagrams DSCP EF (best effort).
    BOOL connReset = FALSE;
    DWORD bytesReturned = 0UL;
#ifndef SIO_UDP_CONNRESET
    constexpr DWORD kConnResetIoctl = _WSAIOW(IOC_VENDOR, 12);
#else
    constexpr DWORD kConnResetIoctl = SIO_UDP_CONNRESET;
#endif
    ::WSAIoctl(host->socket, kConnResetIoctl, &connReset, sizeof(connReset), nullptr, 0UL,
               &bytesReturned, nullptr, nullptr);
    DWORD tos = 0xB8UL;
    ::setsockopt(host->socket, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&tos),
                 sizeof(tos));
#endif

    ENetAddress address{};
    if (enet_address_set_host(&address, hostIp.c_str()) != 0) {
        enet_host_destroy(host);
        return false;
    }
    enet_address_set_port(&address, port);

    ENetPeer* peer = enet_host_connect(host, &address, 1, connectData);
    if (peer == nullptr) {
        enet_host_destroy(host);
        return false;
    }

    ENetEvent event;
    const bool up =
        enet_host_service(host, &event, timeoutMs) > 0 && event.type == ENET_EVENT_TYPE_CONNECT;
    if (up) {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        if (!cancelled_) {
            host_ = host;
            peer_ = peer;
            awaitingAck_ = false;
            lastKeepalive_ = {};
            rxSleeping_.store(false, std::memory_order_relaxed);
            for (auto& word : heldVkBits_) { word.store(0ULL, std::memory_order_relaxed); }
            drainWakeSocket();
            const std::uint32_t epoch = connectEpoch_.fetch_add(1, std::memory_order_acq_rel) + 1;
            running_.store(true, std::memory_order_release);
            connected_.store(true, std::memory_order_release);
            rxThread_ =
                std::thread([this, socket = host->socket, epoch] { receiveLoop(socket, epoch); });
            return true;
        }
    }

    if (up) {
        enet_peer_disconnect_now(peer, 0);
    } else {
        enet_peer_reset(peer);
    }
    enet_host_destroy(host);
    const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
    sealer_.reset();
    opener_.reset();
    return false;
}

void MoonlightControlChannel::disconnect() {
    std::thread toJoin;
    {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        cancelled_ = true;
        if (running_.exchange(false, std::memory_order_acq_rel)) { signalWake(); }
        toJoin = std::move(rxThread_);
    }
    if (toJoin.joinable()) { toJoin.join(); }

    ENetPeer* peerToClose = nullptr;
    ENetHost* hostToClose = nullptr;
    {
        const std::lock_guard<thread::TrackedMutex> lock(lifecycleMtx_);
        connected_.store(false, std::memory_order_release);
        peerToClose = std::exchange(peer_, nullptr);
        hostToClose = std::exchange(host_, nullptr);
        sealer_.reset();
        opener_.reset();
    }
    // Tear down ENet outside lifecycleMtx_ so no TrackedMutex is held across blocking I/O.
    if (peerToClose != nullptr) {
        thread::blockingRegion("enet.teardown");
        enet_peer_disconnect_now(peerToClose, 0);
    }
    if (hostToClose != nullptr) {
        thread::blockingRegion("enet.teardown");
        enet_host_destroy(hostToClose);
    }
}

void MoonlightControlChannel::enqueueCommand(OutboundCommand& cmd) noexcept {
    if (!connected_.load(std::memory_order_acquire)) { return; }
    cmd.epoch = connectEpoch_.load(std::memory_order_acquire);
    if (!outbound_.push([&cmd](OutboundCommand& dst) noexcept { dst = cmd; })) { return; }
    // Dekker pair with waitForActivityOnRx: guarantees either MoonlightRx observes the item in
    // outbound_ before sleeping, or we observe rxSleeping_ == true and wake WSAPoll immediately.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (rxSleeping_.load(std::memory_order_relaxed)) { signalWake(); }
}

void MoonlightControlChannel::sendControllerState(const moonlight::ControllerState& state) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerMulti(state, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendControllerArrival(std::uint8_t controllerNumber,
                                                    std::uint8_t controllerType,
                                                    std::uint8_t capabilities,
                                                    std::uint32_t supportedButtons) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerArrival(
        controllerNumber, controllerType, capabilities, supportedButtons, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendControllerReplug(std::uint8_t controllerNumber,
                                                   std::uint16_t otherPadsMask,
                                                   std::uint8_t controllerType,
                                                   std::uint8_t capabilities,
                                                   std::uint32_t supportedButtons) {
    moonlight::ControllerState unplug;
    unplug.controllerNumber = controllerNumber;
    unplug.activeGamepadMask = otherPadsMask;
    OutboundCommand cmd;
    cmd.count = 2;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerMulti(unplug, cmd.pkt0.data()));
    cmd.len1 = static_cast<std::uint8_t>(moonlight::encodeControllerArrival(
        controllerNumber, controllerType, capabilities, supportedButtons, cmd.pkt1.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendControllerMotion(std::uint8_t controllerNumber,
                                                   std::uint8_t motionType, float x, float y,
                                                   float z) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(
        moonlight::encodeControllerMotion(controllerNumber, motionType, x, y, z, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendControllerTouch(std::uint8_t controllerNumber,
                                                  std::uint8_t eventType, std::uint32_t pointerId,
                                                  float x, float y, float pressure) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerTouch(
        controllerNumber, eventType, pointerId, x, y, pressure, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendControllerBattery(std::uint8_t controllerNumber,
                                                    std::uint8_t batteryState,
                                                    std::uint8_t percentage) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeControllerBattery(
        controllerNumber, batteryState, percentage, cmd.pkt0.data()));
    enqueueCommand(cmd);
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
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(
        moonlight::encodeKeyboardEvent(down, keyCode, modifiers, flags, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::releaseAllKeys() {
    for (std::size_t wordIdx = 0U; wordIdx < heldVkBits_.size(); ++wordIdx) {
        std::uint64_t mask = heldVkBits_[wordIdx].exchange(0ULL, std::memory_order_relaxed);
        while (mask != 0ULL) {
            std::uint64_t lsb = mask & (~mask + 1ULL);
            unsigned int bitPos = 0U;
            while (((lsb >> bitPos) & 1ULL) == 0ULL && bitPos < 63U) { ++bitPos; }
            const auto vk = static_cast<std::uint16_t>(
                0x8000U | ((wordIdx << 6U) + static_cast<std::size_t>(bitPos)));
            OutboundCommand cmd;
            cmd.count = 1;
            cmd.len0 = static_cast<std::uint8_t>(
                moonlight::encodeKeyboardEvent(false, vk, 0U, 0U, cmd.pkt0.data()));
            enqueueCommand(cmd);
            mask &= (mask - 1ULL);
        }
    }
}

void MoonlightControlChannel::sendUtf8Text(const std::uint8_t* utf8, std::size_t len) {
    if (utf8 == nullptr || len == 0U) { return; }
    std::size_t off = 0U;
    while (off < len) {
        const std::size_t chunk = std::min(len - off, moonlight::kUtf8TextMaxBytes);
        OutboundCommand cmd;
        cmd.count = 1;
        cmd.len0 = static_cast<std::uint8_t>(
            moonlight::encodeUtf8Text(utf8 + off, chunk, cmd.pkt0.data()));
        if (cmd.len0 > 0U) { enqueueCommand(cmd); }
        off += chunk;
    }
}

void MoonlightControlChannel::sendMouseMoveAbs(std::int16_t x, std::int16_t y,
                                               std::int16_t refWidth, std::int16_t refHeight) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(
        moonlight::encodeMouseMoveAbs(x, y, refWidth, refHeight, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeMouseMoveRel(dx, dy, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendMouseButton(bool down, std::uint8_t button) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 =
        static_cast<std::uint8_t>(moonlight::encodeMouseButton(down, button, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendMouseScrollV(std::int16_t scrollAmount) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 =
        static_cast<std::uint8_t>(moonlight::encodeMouseScrollV(scrollAmount, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendMouseScrollH(std::int16_t scrollAmount) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 =
        static_cast<std::uint8_t>(moonlight::encodeMouseScrollH(scrollAmount, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendTouchInput(const moonlight::TouchInputEvent& ev) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeTouchInput(ev, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendPenInput(const moonlight::PenInputEvent& ev) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodePenInput(ev, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendInvalidateRefFrames(std::uint64_t firstFrame,
                                                      std::uint64_t lastFrame) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(
        moonlight::encodeInvalidateRefFrames(firstFrame, lastFrame, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendRequestIdrFrame() {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeRequestIdrFrame(cmd.pkt0.data()));
    enqueueCommand(cmd);
}

void MoonlightControlChannel::sendFrameFecStatus(const moonlight::FrameFecStatus& status) {
    OutboundCommand cmd;
    cmd.count = 1;
    cmd.len0 = static_cast<std::uint8_t>(moonlight::encodeFrameFecStatus(status, cmd.pkt0.data()));
    enqueueCommand(cmd);
}

bool MoonlightControlChannel::sealAndQueueOnRx(const std::uint8_t* plaintext, std::size_t len) {
    if (host_ == nullptr || peer_ == nullptr || !sealer_) { return false; }
    std::size_t outLen = 0;
    const std::uint8_t* pkt = sealer_->seal(seq_, plaintext, len, &outLen);
    if (pkt == nullptr) { return false; }
    ++seq_;
    ENetPacket* packet = nullptr;
    if (outLen <= kTxSlabBytes) {
        for (std::size_t attempt = 0U; attempt < kTxSlabCount; ++attempt) {
            TxSlab& slab = txSlabs_[(txSlabCursor_ + attempt) % kTxSlabCount];
            if (!slab.inUse.exchange(true, std::memory_order_acq_rel)) {
                txSlabCursor_ = (txSlabCursor_ + attempt + 1U) % kTxSlabCount;
                std::memcpy(slab.bytes.data(), pkt, outLen);
                packet =
                    enet_packet_create(slab.bytes.data(), outLen,
                                       static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) |
                                           static_cast<enet_uint32>(ENET_PACKET_FLAG_NO_ALLOCATE));
                if (packet != nullptr) {
                    packet->userData = &slab;
                    packet->freeCallback = &MoonlightControlChannel::releaseTxSlab;
                } else {
                    slab.inUse.store(false, std::memory_order_release);
                }
                break;
            }
        }
    }
    if (packet == nullptr) { packet = enet_packet_create(pkt, outLen, ENET_PACKET_FLAG_RELIABLE); }
    if (packet == nullptr) { return false; }
    if (enet_peer_send(peer_, 0, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    awaitingAck_ = true;
    return true;
}

void MoonlightControlChannel::drainOutboundOnRx(std::uint32_t epoch) {
    bool queuedAny = false;
    OutboundCommand cmd;
    while (outbound_.pop(cmd)) {
        if (cmd.epoch != epoch) { continue; }
        if (sealAndQueueOnRx(cmd.pkt0.data(), cmd.len0)) { queuedAny = true; }
        if (cmd.count == 2 && sealAndQueueOnRx(cmd.pkt1.data(), cmd.len1)) { queuedAny = true; }
    }
    if (queuedAny && host_ != nullptr) {
        thread::blockingRegion("enet.flush");
        enet_host_flush(host_);
    }
}

void MoonlightControlChannel::keepAliveIfDueOnRx() {
    const auto now = std::chrono::steady_clock::now();
    const bool due = lastKeepalive_.time_since_epoch().count() == 0 ||
                     now - lastKeepalive_ >= kKeepaliveInterval;
    if (!due) { return; }
    lastKeepalive_ = now;
    std::array<std::uint8_t, moonlight::kPeriodicPingBytes> ping{};
    const std::size_t len = moonlight::encodePeriodicPing(ping.data());
    if (sealAndQueueOnRx(ping.data(), len) && host_ != nullptr) {
        thread::blockingRegion("enet.flush");
        enet_host_flush(host_);
    }
}

void MoonlightControlChannel::waitForActivityOnRx(ENetSocket socket) {
    rxSleeping_.store(true, std::memory_order_relaxed);
    // Dekker pair with enqueueCommand(): prevents the load of outbound_.empty() from hoisting
    // above rxSleeping_.store(true) on either x64 or ARM64.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (!running_.load(std::memory_order_acquire) || !outbound_.empty()) {
        rxSleeping_.store(false, std::memory_order_relaxed);
        return;
    }
    if (outbound_.hasPending()) {
        // A producer claimed an MPSC slot and is mid-memcpy; yield once rather than parking.
        rxSleeping_.store(false, std::memory_order_relaxed);
        std::this_thread::yield();
        return;
    }

    int timeoutMs = awaitingAck_ ? kAckPollMs : kIdlePollMs;
    if (wakeSock_ == ENET_SOCKET_NULL) { timeoutMs = std::min(timeoutMs, kAckPollMs); }
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - lastKeepalive_);
    const auto untilPing = kKeepaliveInterval - elapsed;
    if (untilPing.count() <= 0) {
        rxSleeping_.store(false, std::memory_order_relaxed);
        return;
    }
    timeoutMs = std::min(timeoutMs, static_cast<int>(untilPing.count()));

    thread::blockingRegion("enet.wait");
#ifdef _WIN32
    std::array<WSAPOLLFD, 2> fds{};
    fds[0].fd = socket;
    fds[0].events = POLLRDNORM;
    ULONG nfds = 1;
    if (wakeSock_ != ENET_SOCKET_NULL) {
        fds[1].fd = wakeSock_;
        fds[1].events = POLLRDNORM;
        nfds = 2;
    }
    const int rc = ::WSAPoll(fds.data(), nfds, timeoutMs);
    rxSleeping_.store(false, std::memory_order_relaxed);
    if (rc > 0 && nfds == 2 &&
        (static_cast<unsigned int>(fds[1].revents) & static_cast<unsigned int>(POLLRDNORM)) != 0U) {
        drainWakeSocket();
    }
#else
    enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
    (void)enet_socket_wait(socket, &condition, static_cast<enet_uint32>(timeoutMs));
    rxSleeping_.store(false, std::memory_order_relaxed);
#endif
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

void MoonlightControlChannel::onPacket(const std::uint8_t* sealed, std::size_t len) {
    if (customOpen_) {
        const auto opened = customOpen_(key_, sealed, len);
        if (!opened.has_value()) { return; }
        const auto ev = moonlight::decodeServerEvent(opened->data(), opened->size());
        if (!ev.has_value()) { return; }
        dispatchServerEvent(*ev);
        return;
    }
    if (opener_ == nullptr) { return; }
    std::size_t plainLen = 0;
    const std::uint8_t* plain = opener_->open(sealed, len, &plainLen);
    if (plain == nullptr) { return; }
    const auto ev = moonlight::decodeServerEvent(plain, plainLen);
    if (!ev.has_value()) { return; }
    dispatchServerEvent(*ev);
}

void MoonlightControlChannel::receiveLoop(ENetSocket socket, std::uint32_t epoch) {
    const thread::ScopedThreadRole role(thread::ThreadRole::MoonlightRx);
    const source::ScopedThreadPriority priority(thread::ThreadRole::MoonlightRx);

    while (running_.load(std::memory_order_acquire)) {
        keepAliveIfDueOnRx();
        drainOutboundOnRx(epoch);

        bool disconnected = false;
        for (;;) {
            ENetEvent event{};
            thread::blockingRegion("enet.service");
            const int rc = enet_host_service(host_, &event, 0);
            awaitingAck_ = peer_ != nullptr && enet_peer_has_outgoing_commands(peer_) != 0;
            if (rc <= 0) {
                if (rc < 0) { disconnected = true; }
                break;
            }
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
                connected_.store(false, std::memory_order_release);
                if (disconnectHandler_) { disconnectHandler_(terminated_); }
                disconnected = true;
                break;
            }
            if (event.type == ENET_EVENT_TYPE_RECEIVE) {
                if (event.packet != nullptr) {
                    onPacket(event.packet->data, event.packet->dataLength);
                    enet_packet_destroy(event.packet);
                    event.packet = nullptr;
                }
                // Drain any outbound reports queued while onPacket ran before looping.
                drainOutboundOnRx(epoch);
            }
        }
        if (disconnected) { return; }

        if (!outbound_.hasPending()) { waitForActivityOnRx(socket); }
    }

    // Graceful teardown: flush any final queued packets (such as an unplug farewell) before
    // sending TERMINATION.
    drainOutboundOnRx(epoch);
    if (connected_.exchange(false, std::memory_order_acq_rel)) {
        std::array<std::uint8_t, moonlight::kTerminationBytes> term{};
        const std::size_t len = moonlight::encodeTermination(term.data());
        if (sealAndQueueOnRx(term.data(), len) && host_ != nullptr) {
            thread::blockingRegion("enet.flush");
            enet_host_flush(host_);
        }
    }
}

} // namespace dish::net
