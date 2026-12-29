// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "SatelliteClient.h"

#include "core/Bits.h"
#include "Util/Endian.h"
#include "core/wire/SessionCrypto.h"
#include "source/system/ThreadPriority.h"

#include <QtGlobal>

#include <sodium.h>
#ifdef _WIN32
#include <mswsock.h>
#include <windows.h>
#endif

#include <array>
#include <chrono>
#include <cstring>
#include <thread>

namespace dish::net {

using util::putU16Be;
using util::putU32Be;
using util::readU16Be;

// Windows has no MSG_NOSIGNAL and raises no SIGPIPE, so 0 is correct here.
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace {
constexpr std::size_t kAuthTag = 16;   // Poly1305 tag appended by the AEAD
constexpr std::size_t kHeaderSize = 8; // token(4) + counter(4)
constexpr std::size_t kInnerHeaderSize = 4;
// Room for a burst of audio frames and reports while the link drains, before a send is dropped.
constexpr int kSendBufferBytes = 256 * 1024;
// How long the receive thread waits for a datagram before it looks at its stop flag again.
constexpr int kReceivePollMs = 100;

#ifdef _WIN32
#ifndef SIO_UDP_CONNRESET
constexpr DWORD kSioUdpConnReset = _WSAIOW(IOC_VENDOR, 12);
#else
constexpr DWORD kSioUdpConnReset = SIO_UDP_CONNRESET;
#endif

struct QosVersionAbi {
    USHORT majorVersion = 1U;
    USHORT minorVersion = 0U;
};
using QosFlowId = ULONG;
constexpr int kQosTrafficTypeControl = 5;
constexpr DWORD kQosNonAdaptiveFlow = 0x00000002UL;
using QosCreateHandleFn = BOOL(WINAPI*)(QosVersionAbi*, PHANDLE);
using QosAddSocketToFlowFn = BOOL(WINAPI*)(HANDLE, SOCKET, PSOCKADDR, int, DWORD, QosFlowId*);
using QosRemoveSocketFromFlowFn = BOOL(WINAPI*)(HANDLE, SOCKET, QosFlowId, DWORD);
using QosCloseHandleFn = BOOL(WINAPI*)(HANDLE);

template <typename Fn> Fn loadQwaveProc(HMODULE mod, const char* sym) noexcept {
    const FARPROC raw = ::GetProcAddress(mod, sym);
    if (raw == nullptr) { return nullptr; }
    Fn fn = nullptr;
    std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
    return fn;
}
#endif

std::int64_t nowSteadyUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

SatelliteClient::SatelliteClient() {
    // Unrecoverable if libsodium fails to initialize, and there is nothing to
    // report to yet; encryptPacket then fails on every send, so the session
    // stays silent rather than shipping plaintext.
    static_cast<void>(sodium_init());
    initRxWakeSocket();
}

SatelliteClient::~SatelliteClient() {
    closeSocket();
    closeRxWakeSocket();
#ifdef _WIN32
    if (qwaveModule_ != nullptr) {
        ::FreeLibrary(static_cast<HMODULE>(qwaveModule_));
        qwaveModule_ = nullptr;
    }
#endif
}

void SatelliteClient::initRxWakeSocket() {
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
    rxWakeSock_ = sock;
#endif
}

void SatelliteClient::closeRxWakeSocket() {
#ifdef _WIN32
    if (rxWakeSock_ != INVALID_SOCKET) {
        ::closesocket(rxWakeSock_);
        rxWakeSock_ = INVALID_SOCKET;
    }
#endif
}

void SatelliteClient::signalRxWake() noexcept {
#ifdef _WIN32
    if (rxWakeSock_ == INVALID_SOCKET) { return; }
    const char b = 1;
    static_cast<void>(::send(rxWakeSock_, &b, 1, 0));
#endif
}

void SatelliteClient::drainRxWake() noexcept {
#ifdef _WIN32
    if (rxWakeSock_ == INVALID_SOCKET) { return; }
    std::array<char, 64> drain{};
    while (::recv(rxWakeSock_, drain.data(), static_cast<int>(drain.size()), 0) > 0) {}
#endif
}

bool SatelliteClient::openSocket(const std::string& ip, int port) {
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { return false; }

    // DSCP EF, best-effort only: Windows strips IP_TOS for non-admin processes
    // by default, and the call still reports success.
    DWORD tos = 0xB8;
    ::setsockopt(s, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&tos), sizeof(tos));

    // A sender never blocks: a datagram the send buffer cannot take is dropped (softDrops), and
    // the receive thread waits in WSAPoll instead of in recvfrom.
    u_long nonBlocking = 1;
    if (::ioctlsocket(s, FIONBIO, &nonBlocking) != 0) {
        ::closesocket(s);
        return false;
    }
    const int sendBuffer = kSendBufferBytes;
    ::setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sendBuffer),
                 sizeof(sendBuffer));
    ::setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&sendBuffer),
                 sizeof(sendBuffer));
#ifdef _WIN32
    // Prevent ICMP Port Unreachable responses from poisoning subsequent recvfrom calls.
    BOOL connReset = FALSE;
    DWORD bytesReturned = 0UL;
    ::WSAIoctl(s, kSioUdpConnReset, &connReset, sizeof(connReset), nullptr, 0UL, &bytesReturned,
               nullptr, nullptr);
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        ::closesocket(s);
        return false;
    }

    closeSocket();
    dest_ = addr;
#ifdef _WIN32
    if (qwaveModule_ == nullptr) {
        qwaveModule_ = ::LoadLibraryExW(L"qwave.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (qwaveModule_ != nullptr) {
        auto* const mod = static_cast<HMODULE>(qwaveModule_);
        const auto createHandle = loadQwaveProc<QosCreateHandleFn>(mod, "QOSCreateHandle");
        const auto addFlow = loadQwaveProc<QosAddSocketToFlowFn>(mod, "QOSAddSocketToFlow");
        const auto closeHandle = loadQwaveProc<QosCloseHandleFn>(mod, "QOSCloseHandle");
        if (createHandle != nullptr && addFlow != nullptr && closeHandle != nullptr) {
            QosVersionAbi ver{};
            HANDLE h = nullptr;
            if (createHandle(&ver, &h) != FALSE && h != nullptr) {
                QosFlowId flowId = 0UL;
                sockaddr_in qosDest = dest_;
                if (addFlow(h, s, reinterpret_cast<PSOCKADDR>(&qosDest), kQosTrafficTypeControl,
                            kQosNonAdaptiveFlow, &flowId) != FALSE) {
                    qosHandle_ = h;
                    qosFlowId_ = static_cast<std::uint32_t>(flowId);
                } else {
                    closeHandle(h);
                }
            }
        }
    }
#endif
    // Drain any stale queued entries from a previous socket while txThread_ is stopped.
    TxPacket stale;
    while (txQueue_->pop(stale)) {}
    sock_.store(s, std::memory_order_release);
    startTxLoop();
    return true;
}

// The sender thread is joined BEFORE closing the socket handle so no sendto()
// can ever target a closed or recycled Win32 SOCKET handle.
void SatelliteClient::closeSocket() {
    stopHeartbeat();
    stopReceiveLoop();
    stopTxLoop();
    const SOCKET s = sock_.exchange(INVALID_SOCKET, std::memory_order_acq_rel);
#ifdef _WIN32
    if (qosHandle_ != nullptr && qwaveModule_ != nullptr) {
        auto* const mod = static_cast<HMODULE>(qwaveModule_);
        if (qosFlowId_ != 0U && s != INVALID_SOCKET) {
            const auto removeFlow =
                loadQwaveProc<QosRemoveSocketFromFlowFn>(mod, "QOSRemoveSocketFromFlow");
            if (removeFlow != nullptr) {
                removeFlow(qosHandle_, s, static_cast<QosFlowId>(qosFlowId_), 0UL);
            }
        }
        const auto closeHandle = loadQwaveProc<QosCloseHandleFn>(mod, "QOSCloseHandle");
        if (closeHandle != nullptr) { closeHandle(qosHandle_); }
    }
    qosHandle_ = nullptr;
    qosFlowId_ = 0U;
#endif
    if (s != INVALID_SOCKET) { ::closesocket(s); }
    latestAck_.store(0, std::memory_order_release);
    screenHeartbeatEpoch_.store(0, std::memory_order_release);
    latestScreenEpoch_.store(0, std::memory_order_release);
}

void SatelliteClient::setConnectionParams(const std::array<std::uint8_t, 4>& token,
                                          const std::array<std::uint8_t, 32>& key,
                                          int settledProtocolVersion) {
    // Clamped, not trusted: a version outside what this build encodes would pick
    // a frame shape with no encoder behind it. Below the floor falls back to the
    // floor, above the ceiling to the ceiling.
    const int clamped = settledProtocolVersion < proto::kProtocolVersionMin
                            ? proto::kProtocolVersionMin
                        : settledProtocolVersion > proto::kProtocolVersion ? proto::kProtocolVersion
                                                                           : settledProtocolVersion;
    settledProtocolVersion_.store(clamped, std::memory_order_relaxed);
    {
        std::lock_guard<thread::TrackedMutex> lock(materialMtx_);
        const std::uint32_t written = materialSeq_.generation() + 2;
        materialSeq_.beginWrite();
        material_.store(Material{token, key});
        // Safe to restart only because the key rotated with the token; the recv
        // guard resets so the first server packet is accepted.
        sendCounter_.store(1, std::memory_order_release);
        recvMark_.store(std::uint64_t{written} << 32U, std::memory_order_release);
        materialSeq_.endWrite();
    }
    missedAcks_.store(0, std::memory_order_relaxed);
    connectionAlive_.store(true, std::memory_order_relaxed);
    latestAck_.store(0, std::memory_order_release);
    sessionCloseReason_.store(-1, std::memory_order_relaxed);
    pointerRefused_.store(false, std::memory_order_relaxed);
    screenHeartbeatEpoch_.store(0, std::memory_order_release);
    latestScreenEpoch_.store(0, std::memory_order_release);
    // A stale in-flight stamp must not pair with the new session's first ack.
    pingSentUs_.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<thread::TrackedMutex> lock(latencyMtx_);
        drainLatencySamplesLocked();
        latencyWindow_.reset();
    }
}

SatelliteClient::InputFrame
SatelliteClient::encodeInputPayload(int settledVersion, std::uint8_t controllerIndex,
                                    std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                                    std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                    std::int16_t ry, std::uint32_t extButtons) {
    // Explicit LE byte-shifts, like every other encoder here: the receiver decodes
    // the same way and neither side may depend on struct layout.
    InputFrame frame;
    frame.bytes[0] = controllerIndex;
    bits::storeLe16(frame.bytes.data() + 1, buttons);
    frame.bytes[3] = lt;
    frame.bytes[4] = rt;
    bits::storeLe16(frame.bytes.data() + 5, bits::asUint16(lx));
    bits::storeLe16(frame.bytes.data() + 7, bits::asUint16(ly));
    bits::storeLe16(frame.bytes.data() + 9, bits::asUint16(rx));
    bits::storeLe16(frame.bytes.data() + 11, bits::asUint16(ry));
    const std::size_t reportBytes = 1 + static_cast<std::size_t>(proto::kInputPayloadBytes);
    if (!proto::settledCarriesExtendedButtons(settledVersion)) {
        frame.length = reportBytes;
        return frame;
    }
    const std::uint32_t known = extButtons & proto::kExtButtonsKnownMask;
    bits::storeLe32(frame.bytes.data() + reportBytes, known);
    frame.length = kInputFrameMaxBytes;
    return frame;
}

void SatelliteClient::sendReport(int controllerIndex, std::uint16_t buttons, std::uint8_t lt,
                                 std::uint8_t rt, std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                 std::int16_t ry, std::uint32_t extButtons) {
    const int settled = settledProtocolVersion_.load(std::memory_order_relaxed);
    const InputFrame frame = encodeInputPayload(settled, static_cast<std::uint8_t>(controllerIndex),
                                                buttons, lt, rt, lx, ly, rx, ry, extButtons);
    sendEncrypted(kMsgInput, frame.bytes.data(), frame.length);
}

std::array<std::uint8_t, 17> SatelliteClient::encodeMotionPayload(
    std::uint8_t controllerIndex, std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
    std::int16_t accelX, std::int16_t accelY, std::int16_t accelZ, std::uint32_t timestampDeltaUs) {
    // Written as explicit LE byte-shifts, not a struct copy, because the receiver
    // decodes the same way and neither side may depend on struct layout.
    std::array<std::uint8_t, 17> out{};
    out[0] = controllerIndex;
    auto storeLe16 = [&out](int off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    auto storeLe32 = [&out](int off, std::uint32_t v) { bits::storeLe32(out.data() + off, v); };
    storeLe16(1, gyroX);
    storeLe16(3, gyroY);
    storeLe16(5, gyroZ);
    storeLe16(7, accelX);
    storeLe16(9, accelY);
    storeLe16(11, accelZ);
    storeLe32(13, timestampDeltaUs);
    return out;
}

void SatelliteClient::sendMotion(int controllerIndex, std::int16_t gyroX, std::int16_t gyroY,
                                 std::int16_t gyroZ, std::int16_t accelX, std::int16_t accelY,
                                 std::int16_t accelZ, std::uint32_t timestampDeltaUs) {
    const auto payload =
        encodeMotionPayload(static_cast<std::uint8_t>(controllerIndex), gyroX, gyroY, gyroZ, accelX,
                            accelY, accelZ, timestampDeltaUs);
    sendEncrypted(kMsgMotion, payload.data(), payload.size());
}

std::array<std::uint8_t, 3> SatelliteClient::encodeBatteryPayload(std::uint8_t controllerIndex,
                                                                  std::uint8_t level,
                                                                  std::uint8_t status) {
    return {controllerIndex, level, status};
}

void SatelliteClient::sendBattery(int controllerIndex, std::uint8_t level, std::uint8_t status) {
    const auto payload =
        encodeBatteryPayload(static_cast<std::uint8_t>(controllerIndex), level, status);
    sendEncrypted(kMsgBattery, payload.data(), payload.size());
}

std::array<std::uint8_t, 16> SatelliteClient::encodeTouchpadPayload(
    std::uint8_t controllerIndex, bool finger0Active, std::uint8_t finger0Id, std::int16_t finger0X,
    std::int16_t finger0Y, bool finger1Active, std::uint8_t finger1Id, std::int16_t finger1X,
    std::int16_t finger1Y, bool buttonPressed, std::uint32_t eventTimeMs) {
    // The server drops the packet unless the post-ctrlIdx body is the full 15
    // bytes, so the trailing eventTimeMs is mandatory even when unused.
    std::array<std::uint8_t, 16> out{};
    out[0] = controllerIndex;
    std::uint8_t flags = 0;
    if (finger0Active) { flags |= 0x01U; }
    if (finger1Active) { flags |= 0x02U; }
    if (buttonPressed) { flags |= 0x04U; }
    out[1] = flags;
    auto storeLe16 = [&out](int off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    out[2] = finger0Id;
    storeLe16(3, finger0X);
    storeLe16(5, finger0Y);
    out[7] = finger1Id;
    storeLe16(8, finger1X);
    storeLe16(10, finger1Y);
    bits::storeLe32(out.data() + 12, eventTimeMs);
    return out;
}

std::array<std::uint8_t, 19>
SatelliteClient::encodePointerPayload(std::uint8_t controllerIndex,
                                      const reducer::TouchpadForward& f) {
    std::array<std::uint8_t, 19> out{};
    out[0] = controllerIndex;
    out[1] = reducer::pointerFingerFlags(f);
    out[2] = reducer::pointerButtons(f);
    auto storeLe16 = [&out](int off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    out[3] = f.finger0Id;
    storeLe16(4, f.finger0X);
    storeLe16(6, f.finger0Y);
    out[8] = f.finger1Id;
    storeLe16(9, f.finger1X);
    storeLe16(11, f.finger1Y);
    bits::storeLe32(out.data() + 13, f.eventTimeMs);
    storeLe16(17, f.scrollV);
    return out;
}

std::array<std::uint8_t, 18>
SatelliteClient::encodeSessionPointerPayload(const reducer::TouchpadForward& f) {
    std::array<std::uint8_t, 18> out{};
    out[0] = reducer::pointerFingerFlags(f);
    out[1] = reducer::pointerButtons(f);
    auto storeLe16 = [&out](int off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    out[2] = f.finger0Id;
    storeLe16(3, f.finger0X);
    storeLe16(5, f.finger0Y);
    out[7] = f.finger1Id;
    storeLe16(8, f.finger1X);
    storeLe16(10, f.finger1Y);
    bits::storeLe32(out.data() + 12, f.eventTimeMs);
    storeLe16(16, f.scrollV);
    return out;
}

bool SatelliteClient::sendSessionPointer(const reducer::TouchpadForward& f) {
    if (!proto::settledSpeaksSessionPointer(
            settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = encodeSessionPointerPayload(f);
    return sendEncrypted(kMsgPointer, payload.data(), payload.size());
}

void SatelliteClient::sendTouchpad(int controllerIndex, bool finger0Active, std::uint8_t finger0Id,
                                   std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                                   std::uint8_t finger1Id, std::int16_t finger1X,
                                   std::int16_t finger1Y, bool buttonPressed,
                                   std::uint32_t eventTimeMs, bool rightPressed,
                                   std::int16_t scrollV) {
    // The settled version, never this client's own: a v1 satellite decodes only
    // the 16-byte frame and drops anything longer.
    if (proto::settledSpeaksV2(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        reducer::TouchpadForward f = reducer::assembleTouchpadForward(
            finger0Active, finger0Id, finger0X, finger0Y, finger1Active, finger1Id, finger1X,
            finger1Y, buttonPressed, eventTimeMs);
        f.rightPressed = rightPressed;
        f.scrollV = scrollV;
        const auto payload = encodePointerPayload(static_cast<std::uint8_t>(controllerIndex), f);
        sendEncrypted(kMsgTouchpad, payload.data(), payload.size());
        return;
    }
    const auto payload = encodeTouchpadPayload(
        static_cast<std::uint8_t>(controllerIndex), finger0Active, finger0Id, finger0X, finger0Y,
        finger1Active, finger1Id, finger1X, finger1Y, buttonPressed, eventTimeMs);
    sendEncrypted(kMsgTouchpad, payload.data(), payload.size());
}

std::array<std::uint8_t, 3> SatelliteClient::encodeAudioFrameHeader(std::uint8_t controllerIndex,
                                                                    std::uint16_t seq) {
    return {controllerIndex, bits::byteOf(bits::u32(seq), 1U), bits::byteOf(bits::u32(seq), 0U)};
}

bool SatelliteClient::sendMicAudio(int controllerIndex, std::uint16_t seq, const std::uint8_t* opus,
                                   std::size_t opusLen) {
    // An empty packet is malformed by contract, and the satellite would drop
    // it anyway; the upper bound keeps the assembled payload under the
    // datagram ceiling so the refusal happens before the copy, not after.
    if (opus == nullptr || opusLen == 0 || opusLen > proto::kAudioWireMaxOpusBytes) {
        return false;
    }
    std::array<std::uint8_t, proto::kUdpMaxInnerPayloadBytes> payload;
    const auto header = encodeAudioFrameHeader(static_cast<std::uint8_t>(controllerIndex), seq);
    std::memcpy(payload.data(), header.data(), header.size());
    std::memcpy(payload.data() + header.size(), opus, opusLen);
    return sendEncrypted(kMsgMicAudio, payload.data(), header.size() + opusLen);
}

bool SatelliteClient::readMaterial(Material& out, std::uint32_t& generation) const {
    return materialSeq_.readWithGeneration([&] { out = material_.load(); }, generation);
}

void SatelliteClient::startTxLoop() {
    if (txRunning_.exchange(true, std::memory_order_acq_rel)) { return; }
    txStopping_.store(false, std::memory_order_release);
    txThread_ = std::thread([this] { txLoop(); });
}

void SatelliteClient::stopTxLoop() {
    if (!txRunning_.exchange(false, std::memory_order_acq_rel)) { return; }
    txStopping_.store(true, std::memory_order_seq_cst);
    txWake_.notify();
    if (txThread_.joinable()) { txThread_.join(); }
}

void SatelliteClient::txLoop() {
    // Dedicated MMCSS Games sender thread: takes zero TrackedMutexes (verified by Law 3) and
    // serializes counter draws, ChaCha20-Poly1305 AEAD, and non-blocking sendto() with zero
    // cross-thread spinlock contention or priority inversion.
    const thread::ScopedThreadRole role(thread::ThreadRole::Receive);
    const source::ScopedThreadPriority priority(thread::ThreadRole::Receive);
    TxPacket pkt;
    for (;;) {
        txWake_.sleepUnless([this] {
            return txStopping_.load(std::memory_order_seq_cst) ||
                   (txQueue_ != nullptr && !txQueue_->empty());
        });
        while (txQueue_ != nullptr && txQueue_->pop(pkt)) {
            sealAndSendOnTx(pkt.generation, pkt.msgType, pkt.payload.data(), pkt.len);
        }
        if (txStopping_.load(std::memory_order_seq_cst) &&
            (txQueue_ == nullptr || txQueue_->empty())) {
            return;
        }
    }
}

void SatelliteClient::sealAndSendOnTx(std::uint32_t generation, std::uint16_t msgType,
                                      const std::uint8_t* payload, std::size_t len) {
    const SOCKET sock = sock_.load(std::memory_order_acquire);
    if (sock == INVALID_SOCKET) { return; }

    Material m;
    std::uint32_t curGen = 0;
    if (!readMaterial(m, curGen) || curGen != generation) { return; }

    const auto ctr = reducer::wireSendCounter(sendCounter_.fetch_add(1, std::memory_order_acq_rel));
    if (!ctr.has_value() || materialSeq_.generation() != generation) { return; }

    constexpr std::size_t kSmallInnerPayloadMax = 64;
    constexpr std::size_t kSmallPacketBytes =
        kHeaderSize + kInnerHeaderSize + kSmallInnerPayloadMax + kAuthTag;
    const std::uint32_t tokenBe = util::readU32Be(m.token.data());

    auto sealAndSend = [&](std::uint8_t* packetData) {
        std::uint8_t* const inner = packetData + kHeaderSize;
        const std::size_t innerLen = kInnerHeaderSize + len;
        putU16Be(inner, msgType);
        putU16Be(inner + 2, static_cast<std::uint16_t>(len));
        if (len > 0) { std::memcpy(inner + kInnerHeaderSize, payload, len); }
        std::memcpy(packetData, m.token.data(), m.token.size());
        putU32Be(packetData + 4, *ctr);
        unsigned long long cipherLen = 0;
        if (wire::encryptPacket(m.key.data(), wire::kDirClientToServer, *ctr, tokenBe, inner,
                                innerLen, inner, &cipherLen)) {
            const int rc = ::sendto(sock, reinterpret_cast<const char*>(packetData),
                                    static_cast<int>(kHeaderSize + cipherLen), MSG_NOSIGNAL,
                                    reinterpret_cast<const sockaddr*>(&dest_), sizeof(dest_));
            if (rc == SOCKET_ERROR && ::WSAGetLastError() == WSAEWOULDBLOCK) {
                softDrops_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };

    if (len <= kSmallInnerPayloadMax) {
        std::array<std::uint8_t, kSmallPacketBytes> smallPacket;
        sealAndSend(smallPacket.data());
        return;
    }
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> largePacket;
    sealAndSend(largePacket.data());
}

bool SatelliteClient::sendEncrypted(std::uint16_t msgType, const std::uint8_t* payload,
                                    std::size_t len) {
    if (sock_.load(std::memory_order_acquire) == INVALID_SOCKET ||
        !txRunning_.load(std::memory_order_acquire) || txQueue_ == nullptr) {
        return false;
    }
    // Datagram ceiling. Nothing legitimate approaches it — everything but
    // audio sits under 30 bytes, and a real 20 ms Opus packet is ~80-240 — so
    // an oversize payload is a caller bug: refuse it here rather than emit a
    // fragmented datagram the satellite would truncate and fail the AEAD on.
    // Logged once per client, not per frame (see oversizeSendLogged_).
    if (len > proto::kUdpMaxInnerPayloadBytes) {
        if (!oversizeSendLogged_.exchange(true, std::memory_order_relaxed)) {
            qWarning("SatelliteClient: refusing oversize payload (%zu > %zu bytes, msgType 0x%04X)",
                     len, proto::kUdpMaxInnerPayloadBytes, msgType);
        }
        return false;
    }
    if (!reducer::wireSendCounter(sendCounter_.load(std::memory_order_relaxed)).has_value()) {
        return false;
    }
    const std::uint32_t generation = materialSeq_.generation();
    if ((generation & 1U) != 0U) { return false; }

    const bool queued = txQueue_->push([&](TxPacket& pkt) {
        pkt.generation = generation;
        pkt.msgType = msgType;
        pkt.len = static_cast<std::uint16_t>(len);
        if (len > 0) { std::memcpy(pkt.payload.data(), payload, len); }
    });
    if (!queued) {
        softDrops_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    wireCounters_.countSent(msgType);
    txWake_.notify();
    return true;
}

void SatelliteClient::startHeartbeat() {
    if (heartbeatRunning_.exchange(true)) { return; }
    missedAcks_.store(0, std::memory_order_relaxed);
    connectionAlive_.store(true, std::memory_order_relaxed);
    heartbeatThread_ = std::thread([this] { heartbeatLoop(); });
}

void SatelliteClient::stopHeartbeat() {
    if (!heartbeatRunning_.exchange(false, std::memory_order_acq_rel)) { return; }
    heartbeatWake_.notify();
    if (heartbeatThread_.joinable()) { heartbeatThread_.join(); }
}

void SatelliteClient::heartbeatLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Heartbeat);
    while (heartbeatRunning_.load(std::memory_order_acquire)) {
        const std::uint64_t screenPacked = screenHeartbeatEpoch_.load(std::memory_order_acquire);
        const bool sendEpoch =
            proto::settledSpeaksScreen(settledProtocolVersion_.load(std::memory_order_relaxed)) &&
            ((screenPacked & kScreenEpochActiveBit) != 0U);
        if (sendEpoch) {
            const auto payload = encodeScreenHeartbeatPayload(bits::low32(screenPacked));
            sendEncrypted(kMsgHeartbeatPing, payload.data(), payload.size());
        } else {
            sendEncrypted(kMsgHeartbeatPing, nullptr, 0);
        }
        // Arm only when no ping is outstanding, or the outstanding one aged past
        // the loss cap. Overwriting would pair a late ack with the newer ping's
        // stamp and read artificially low.
        const std::int64_t now = nowSteadyUs();
        if (reducer::shouldArmPing(pingSentUs_.load(std::memory_order_relaxed), now)) {
            pingSentUs_.store(now, std::memory_order_relaxed);
        }
        const int missed = missedAcks_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (missed >= kHeartbeatMissMax) {
            connectionAlive_.store(false, std::memory_order_relaxed);
        }
        heartbeatWake_.sleepUnlessFor(
            [this] { return !heartbeatRunning_.load(std::memory_order_acquire); },
            static_cast<std::uint32_t>(kHeartbeatIntervalMs));
    }
}

void SatelliteClient::startReceiveLoop() {
    if (ackRunning_.exchange(true, std::memory_order_acq_rel)) { return; }
    drainRxWake();
    ackThread_ = std::thread([this] { receiveLoop(); });
}

void SatelliteClient::stopReceiveLoop() {
    if (!ackRunning_.exchange(false, std::memory_order_acq_rel)) { return; }
    signalRxWake();
    if (ackThread_.joinable()) { ackThread_.join(); }
}

void SatelliteClient::receiveLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Receive);
    const source::ScopedThreadPriority priority(thread::ThreadRole::Receive);
    // A full datagram, not the 256 bytes of the pre-audio protocol: recvfrom
    // TRUNCATES a UDP datagram to the buffer and a truncated SPEAKER_AUDIO
    // ciphertext then fails the AEAD, so every full-size audio frame would be
    // silently dropped here.
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> buf{};
    while (ackRunning_.load(std::memory_order_acquire)) {
        const SOCKET sock = sock_.load(std::memory_order_acquire);
        if (sock == INVALID_SOCKET) { break; }
        std::array<WSAPOLLFD, 2> fds{};
        fds[0].fd = sock;
        fds[0].events = POLLRDNORM;
        ULONG nfds = 1UL;
        if (rxWakeSock_ != INVALID_SOCKET) {
            fds[1].fd = rxWakeSock_;
            fds[1].events = POLLRDNORM;
            nfds = 2UL;
        }
        if (::WSAPoll(fds.data(), nfds, kReceivePollMs) <= 0) { continue; }
        if (nfds == 2UL && ((static_cast<unsigned int>(fds[1].revents) &
                             static_cast<unsigned int>(POLLRDNORM)) != 0U)) {
            drainRxWake();
            if (!ackRunning_.load(std::memory_order_acquire)) { break; }
        }
        if ((static_cast<unsigned int>(fds[0].revents) & static_cast<unsigned int>(POLLRDNORM)) ==
            0U) {
            continue;
        }
        // Everything queued, then back to the wait: an empty socket answers WSAEWOULDBLOCK, and any
        // other error (an ICMP unreachable reported as WSAECONNRESET) is consumed by its call.
        for (;;) {
            sockaddr_in from{};
            int fl = static_cast<int>(sizeof(from));
            const int n =
                ::recvfrom(sock, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()),
                           0, reinterpret_cast<sockaddr*>(&from), &fl);
            if (n <= 0) { break; }
            processIncomingInPlace(buf.data(), static_cast<std::size_t>(n));
        }
    }
}

namespace {

// A message that did not parse is dropped, and so is one nobody handles.
template <typename Handler, typename Parsed>
void callHandler(const Handler& handler, const std::optional<Parsed>& msg) {
    if (msg && handler) { handler(*msg); }
}

} // namespace

// False for a packet this session cannot read: a foreign token, a replay, a body that does not
// authenticate, or one that arrived while a re-key replaced the key it was read under. Opened in
// place; the plaintext starts kHeaderSize into `buf`.
bool SatelliteClient::decryptIncoming(std::uint8_t* buf, std::size_t n,
                                      unsigned long long& plainLen) {
    Material m;
    std::uint32_t generation = 0;
    if (!readMaterial(m, generation)) { return false; }
    if (std::memcmp(buf, m.token.data(), m.token.size()) != 0) { return false; }

    const std::uint64_t mark = recvMark_.load(std::memory_order_acquire);
    if ((mark >> 32U) != generation) { return false; }
    const auto last = static_cast<std::uint32_t>(mark);
    const std::uint32_t counter = util::readU32Be(buf + 4);
    if (last != 0 && counter <= last) { return false; }

    if (!wire::decryptPacket(m.key.data(), wire::kDirServerToClient, counter,
                             util::readU32Be(m.token.data()), buf + kHeaderSize, n - kHeaderSize,
                             buf + kHeaderSize, &plainLen)) {
        return false;
    }
    std::uint64_t expected = mark;
    return recvMark_.compare_exchange_strong(expected, (std::uint64_t{generation} << 32U) | counter,
                                             std::memory_order_acq_rel, std::memory_order_acquire);
}

// exchange(), so a duplicate ack cannot double-count the same ping. The window drops a sample past
// the loss cap, so a reclaimed ping's late ack never skews the median; a full ring drops it here.
void SatelliteClient::recordAckLatency() {
    const std::int64_t sent = pingSentUs_.exchange(0, std::memory_order_relaxed);
    if (sent == 0) { return; }
    latencySamples_.push(static_cast<double>(nowSteadyUs() - sent) / 1000.0);
}

void SatelliteClient::drainLatencySamplesLocked() const {
    double rttMs = 0.0;
    while (latencySamples_.pop(rttMs)) { latencyWindow_.push(rttMs); }
}

void SatelliteClient::onHeartbeatAck(const std::uint8_t* body, std::size_t bodyLen) {
    recordAckLatency();
    missedAcks_.store(0, std::memory_order_relaxed);
    connectionAlive_.store(true, std::memory_order_relaxed);

    const auto ack = parseHeartbeatAck(body, bodyLen);
    if (!ack) { return; }
    latestAck_.store(proto::packHeartbeatAck(ack->backendAvailable, ack->totalActiveControllers,
                                             ack->epoch, ack->activeBitmap),
                     std::memory_order_release);
    callHandler(handlers_->ack, ack);
}

// Gone server-side already, so the heartbeat death window is skipped.
void SatelliteClient::onSessionClose(const std::uint8_t* body, std::size_t bodyLen) {
    if (bodyLen < 1) { return; }
    const std::uint8_t reason = body[0];
    sessionCloseReason_.store(static_cast<std::int32_t>(reason), std::memory_order_relaxed);
    connectionAlive_.store(false, std::memory_order_relaxed);
    if (handlers_->close) { handlers_->close(reason); }
}

void SatelliteClient::onPointerRefused(const std::uint8_t* body, std::size_t bodyLen) {
    const auto msg = parsePointerRefusedMessage(body, bodyLen);
    if (!msg) { return; }
    pointerRefused_.store(msg->refused, std::memory_order_relaxed);
    callHandler(handlers_->pointerRefused, msg);
}

void SatelliteClient::onScreenState(const std::uint8_t* body, std::size_t bodyLen) {
    const auto msg = parseScreenStateMessage(body, bodyLen);
    if (!msg) { return; }
    latestScreenEpoch_.store(kScreenEpochActiveBit | bits::u64(msg->epoch),
                             std::memory_order_release);
    callHandler(handlers_->screenState, msg);
}

void SatelliteClient::onClipboard(const std::uint8_t* body, std::size_t bodyLen) {
    callHandler(handlers_->clipboard, proto7::decodeClipboardChunk(body, bodyLen));
}

void SatelliteClient::onSessionMode(const std::uint8_t* body, std::size_t bodyLen) {
    callHandler(handlers_->sessionMode, proto7::decodeSessionMode(body, bodyLen));
}

bool SatelliteClient::sendSessionPointerV7(const reducer::TouchpadForward& f, std::int16_t scrollH,
                                           std::uint32_t eventTimeUs) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return sendSessionPointer(f);
    }
    const auto payload = proto7::encodeSessionPointerV7(f, scrollH, eventTimeUs);
    return sendEncrypted(kMsgPointer, payload.data(), payload.size());
}

bool SatelliteClient::sendKeyboard(const proto7::KeyboardEvent& ev) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = proto7::encodeKeyboard(ev);
    return sendEncrypted(kMsgKeyboard, payload.data(), payload.size());
}

bool SatelliteClient::sendText(std::uint16_t seq, const std::uint8_t* utf8, std::size_t utf8Len) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    std::array<std::uint8_t, static_cast<std::size_t>(proto::kTextHeaderBytes) +
                                 static_cast<std::size_t>(proto::kTextMaxUtf8Bytes)>
        buf{};
    const std::size_t n = proto7::encodeText(seq, utf8, utf8Len, buf.data(), buf.size());
    return n > 0U && sendEncrypted(kMsgText, buf.data(), n);
}

bool SatelliteClient::sendPointerAbs(const proto7::PointerAbsEvent& ev) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = proto7::encodePointerAbs(ev);
    return sendEncrypted(kMsgPointerAbs, payload.data(), payload.size());
}

bool SatelliteClient::sendPointerRel(const proto7::PointerRelEvent& ev) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = proto7::encodePointerRel(ev);
    return sendEncrypted(kMsgPointerRel, payload.data(), payload.size());
}

bool SatelliteClient::sendTouch(const proto7::TouchContact* contacts, std::size_t count,
                                std::uint8_t displayTarget) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    std::array<std::uint8_t, static_cast<std::size_t>(proto::kTouchHeaderBytes) +
                                 (static_cast<std::size_t>(proto::kTouchMaxContacts) *
                                  static_cast<std::size_t>(proto::kTouchContactBytes))>
        buf{};
    const std::size_t n =
        proto7::encodeTouch(contacts, count, displayTarget, buf.data(), buf.size());
    return n > 0U && sendEncrypted(kMsgTouch, buf.data(), n);
}

bool SatelliteClient::sendPen(const proto7::PenEvent& ev) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = proto7::encodePen(ev);
    return sendEncrypted(kMsgPen, payload.data(), payload.size());
}

bool SatelliteClient::sendClipboardChunk(const proto7::ClipboardChunk& chunk) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    std::array<std::uint8_t, static_cast<std::size_t>(proto::kClipboardHeaderBytes) +
                                 static_cast<std::size_t>(proto::kClipboardMaxChunkBytes)>
        buf{};
    const std::size_t n = proto7::encodeClipboardChunk(chunk, buf.data(), buf.size());
    return n > 0U && sendEncrypted(kMsgClipboard, buf.data(), n);
}

bool SatelliteClient::sendSessionMode(const proto7::SessionModeMessage& msg) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = proto7::encodeSessionMode(msg);
    return sendEncrypted(kMsgSessionMode, payload.data(), payload.size());
}

void SatelliteClient::dispatchIncoming(std::uint16_t msgType, const std::uint8_t* body,
                                       std::size_t bodyLen) {
    if (auto next = handlersBox_.take()) { handlers_ = std::move(next); }
    wireCounters_.countReceived(msgType);
    const Handlers& h = *handlers_;
    switch (msgType) {
    case kMsgHeartbeatAck:
        onHeartbeatAck(body, bodyLen);
        return;
    case kMsgRumble:
        callHandler(h.rumble, parseRumbleMessage(body, bodyLen));
        return;
    case kMsgLightbar:
        callHandler(h.lightbar, parseLightbarMessage(body, bodyLen));
        return;
    case kMsgTriggerEffects:
        callHandler(h.triggerEffects, parseTriggerEffectsMessage(body, bodyLen));
        return;
    case kMsgPlayerLeds:
        callHandler(h.playerLeds, parsePlayerLedsMessage(body, bodyLen));
        return;
    case kMsgSpeakerAudio:
        // The message borrows the receive buffer: the handler decodes or copies before returning,
        // which is the SpeakerAudioMessage contract.
        callHandler(h.speakerAudio, parseSpeakerAudioMessage(body, bodyLen));
        return;
    case kMsgHapticAudio:
        // Same shape and the same borrowing contract as the speaker frame.
        callHandler(h.hapticAudio, parseSpeakerAudioMessage(body, bodyLen));
        return;
    case kMsgMicLed:
        callHandler(h.micLed, parseMicLedMessage(body, bodyLen));
        return;
    case kMsgSessionClose:
        onSessionClose(body, bodyLen);
        return;
    case kMsgPointerRefused:
        onPointerRefused(body, bodyLen);
        return;
    case kMsgScreenState:
        onScreenState(body, bodyLen);
        return;
    case kMsgClipboard:
        onClipboard(body, bodyLen);
        return;
    case kMsgSessionMode:
        onSessionMode(body, bodyLen);
        return;
    default:
        return;
    }
}

void SatelliteClient::processIncoming(const std::uint8_t* buf, std::size_t n) {
    if (n > proto::kUdpDatagramMaxBytes) { return; }
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> copy;
    std::memcpy(copy.data(), buf, n);
    processIncomingInPlace(copy.data(), n);
}

void SatelliteClient::processIncomingInPlace(std::uint8_t* buf, std::size_t n) {
    if (n < kHeaderSize + kAuthTag) { return; }
    unsigned long long plainLen = 0;
    if (!decryptIncoming(buf, n, plainLen)) { return; }
    if (plainLen < kInnerHeaderSize) { return; }
    const std::uint8_t* plain = buf + kHeaderSize;
    dispatchIncoming(readU16Be(plain), plain + kInnerHeaderSize,
                     static_cast<std::size_t>(plainLen) - kInnerHeaderSize);
}

template <typename Edit> void SatelliteClient::editHandlers(Edit&& edit) {
    std::lock_guard<thread::TrackedMutex> lock(handlersMtx_);
    edit(handlersDraft_);
    handlersBox_.publish(std::make_unique<const Handlers>(handlersDraft_));
}

void SatelliteClient::setRumbleHandler(RumbleHandler handler) {
    editHandlers([&handler](Handlers& h) { h.rumble = std::move(handler); });
}

void SatelliteClient::setLightbarHandler(LightbarHandler handler) {
    editHandlers([&handler](Handlers& h) { h.lightbar = std::move(handler); });
}

void SatelliteClient::setTriggerEffectsHandler(TriggerEffectsHandler handler) {
    editHandlers([&handler](Handlers& h) { h.triggerEffects = std::move(handler); });
}

void SatelliteClient::setPlayerLedsHandler(PlayerLedsHandler handler) {
    editHandlers([&handler](Handlers& h) { h.playerLeds = std::move(handler); });
}

void SatelliteClient::setSpeakerAudioHandler(SpeakerAudioHandler handler) {
    editHandlers([&handler](Handlers& h) { h.speakerAudio = std::move(handler); });
}

void SatelliteClient::setHapticAudioHandler(HapticAudioHandler handler) {
    editHandlers([&handler](Handlers& h) { h.hapticAudio = std::move(handler); });
}

void SatelliteClient::setMicLedHandler(MicLedHandler handler) {
    editHandlers([&handler](Handlers& h) { h.micLed = std::move(handler); });
}

void SatelliteClient::setHeartbeatAckHandler(HeartbeatAckHandler handler) {
    editHandlers([&handler](Handlers& h) { h.ack = std::move(handler); });
}

void SatelliteClient::setCloseHandler(CloseHandler handler) {
    editHandlers([&handler](Handlers& h) { h.close = std::move(handler); });
}

void SatelliteClient::setPointerRefusedHandler(PointerRefusedHandler handler) {
    editHandlers([&handler](Handlers& h) { h.pointerRefused = std::move(handler); });
}

void SatelliteClient::setScreenStateHandler(ScreenStateHandler handler) {
    editHandlers([&handler](Handlers& h) { h.screenState = std::move(handler); });
}

void SatelliteClient::setClipboardHandler(ClipboardHandler handler) {
    editHandlers([&handler](Handlers& h) { h.clipboard = std::move(handler); });
}

void SatelliteClient::setSessionModeHandler(SessionModeHandler handler) {
    editHandlers([&handler](Handlers& h) { h.sessionMode = std::move(handler); });
}

void SatelliteClient::setScreenHeartbeatEpoch(bool carryEpoch, std::uint32_t epoch) {
    const std::uint64_t packed = carryEpoch ? (kScreenEpochActiveBit | bits::u64(epoch)) : 0U;
    screenHeartbeatEpoch_.store(packed, std::memory_order_release);
}

std::optional<std::uint32_t> SatelliteClient::latestScreenEpoch() const {
    const std::uint64_t packed = latestScreenEpoch_.load(std::memory_order_acquire);
    if ((packed & kScreenEpochActiveBit) == 0U) { return std::nullopt; }
    return bits::low32(packed);
}

std::optional<SatelliteClient::ScreenStateMessage>
SatelliteClient::parseScreenStateMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len != kScreenEpochPayloadLen) { return std::nullopt; }
    return ScreenStateMessage{bits::loadBe32(payload)};
}

std::array<std::uint8_t, SatelliteClient::kScreenEpochPayloadLen>
SatelliteClient::encodeScreenHeartbeatPayload(std::uint32_t epoch) {
    std::array<std::uint8_t, kScreenEpochPayloadLen> out{};
    bits::storeBe32(out.data(), epoch);
    return out;
}

std::optional<SatelliteClient::PointerRefusedMessage>
SatelliteClient::parsePointerRefusedMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len != kPointerRefusedPayloadLen) { return std::nullopt; }
    if (payload[0] != proto::kPointerRefusedCleared && payload[0] != proto::kPointerRefusedActive) {
        return std::nullopt;
    }
    return PointerRefusedMessage{payload[0] == proto::kPointerRefusedActive};
}

SatelliteClient::LatencySnapshot SatelliteClient::latencySnapshot() const {
    std::lock_guard<thread::TrackedMutex> lock(latencyMtx_);
    drainLatencySamplesLocked();
    return {latencyWindow_.oneWayP50Ms(), latencyWindow_.count()};
}

reducer::LatencySummary SatelliteClient::latencySummary() const {
    std::lock_guard<thread::TrackedMutex> lock(latencyMtx_);
    drainLatencySamplesLocked();
    return latencyWindow_.summary();
}

std::optional<SatelliteClient::HeartbeatAck>
SatelliteClient::parseHeartbeatAck(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < proto::kHeartbeatAckPayloadBytes) { return std::nullopt; }
    HeartbeatAck a;
    a.backendAvailable = payload[0] != 0;
    a.totalActiveControllers = payload[1];
    a.epoch = readU16Be(payload + 2);
    a.activeBitmap = readU16Be(payload + 4);
    return a;
}

std::optional<SatelliteClient::LightbarMessage>
SatelliteClient::parseLightbarMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < 4) { return std::nullopt; }
    LightbarMessage lm;
    lm.controllerIndex = payload[0];
    lm.r = payload[1];
    lm.g = payload[2];
    lm.b = payload[3];
    return lm;
}

std::optional<SatelliteClient::TriggerEffectsMessage>
SatelliteClient::parseTriggerEffectsMessage(const std::uint8_t* payload, std::size_t len) {
    // Exact length, not a floor: the blocks are replayed verbatim into the pad,
    // so a short frame would ship uninitialised bytes to firmware.
    if (payload == nullptr || len < kTriggerEffectsPayloadLen) { return std::nullopt; }
    TriggerEffectsMessage tm;
    tm.controllerIndex = payload[0];
    constexpr auto kBlock = static_cast<std::size_t>(proto::kTriggerEffectBlockBytes);
    std::memcpy(tm.left.data(), payload + 1, kBlock);
    std::memcpy(tm.right.data(), payload + 1 + kBlock, kBlock);
    return tm;
}

std::optional<SatelliteClient::PlayerLedsMessage>
SatelliteClient::parsePlayerLedsMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < kPlayerLedsPayloadLen) { return std::nullopt; }
    PlayerLedsMessage pm;
    pm.controllerIndex = payload[0];
    pm.ledMask = payload[1];
    return pm;
}

std::optional<SatelliteClient::SpeakerAudioMessage>
SatelliteClient::parseSpeakerAudioMessage(const std::uint8_t* payload, std::size_t len) {
    // Floor, not exact: everything after the 3-byte header IS the Opus packet
    // (Opus packets are self-delimiting), and a header with no Opus byte behind
    // it is malformed — a silence frame is a 1-byte DTX packet, never an empty
    // one.
    if (payload == nullptr || len < kAudioWireMinPayloadLen) { return std::nullopt; }
    SpeakerAudioMessage sm;
    sm.controllerIndex = payload[0];
    sm.seq = readU16Be(payload + 1);
    sm.opus = payload + proto::kAudioWireHeaderBytes;
    sm.opusLen = len - static_cast<std::size_t>(proto::kAudioWireHeaderBytes);
    return sm;
}

std::optional<SatelliteClient::MicLedMessage>
SatelliteClient::parseMicLedMessage(const std::uint8_t* payload, std::size_t len) {
    // Exact length, unlike the floor rules above: the message is a coalesced
    // last-value-wins state, so a longer frame is not a newer server appending
    // fields but a frame this client does not understand at all.
    if (payload == nullptr || len != kMicLedPayloadLen) { return std::nullopt; }
    // An unknown state byte is dropped rather than clamped: rendering "some
    // lamp mode" the game never asked for would be a guess at firmware.
    if (payload[1] >= proto::kMicLedStateCount) { return std::nullopt; }
    MicLedMessage mm;
    mm.controllerIndex = payload[0];
    mm.state = payload[1];
    return mm;
}

std::optional<SatelliteClient::RumbleMessage>
SatelliteClient::parseRumbleMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < kRumblePayloadLen) { return std::nullopt; }
    RumbleMessage rm;
    rm.controllerIndex = payload[0];
    rm.strongMagnitude = readU16Be(payload + 1);
    rm.weakMagnitude = readU16Be(payload + 3);
    rm.durationMs = readU16Be(payload + 5);
    return rm;
}

} // namespace dish::net
