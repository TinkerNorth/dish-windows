// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenMediaSocket.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>

#ifdef _WIN32
#include <mswsock.h>
#include <windows.h>
#endif

namespace dish::source::screen {

namespace {

#ifdef _WIN32
Q_LOGGING_CATEGORY(lcScreenSocket, "dish.screen.socket")

constexpr std::uint64_t kUsPerMs = 1000ULL;

#ifndef SIO_UDP_CONNRESET
constexpr DWORD kSioUdpConnReset = _WSAIOW(IOC_VENDOR, 12);
#else
constexpr DWORD kSioUdpConnReset = SIO_UDP_CONNRESET;
#endif

// Minimal ABI-exact qwave.dll definitions so qWave loads dynamically from
// System32 without requiring a hard import on qwave.lib.
struct QosVersionAbi {
    USHORT majorVersion = 1U;
    USHORT minorVersion = 0U;
};

using QosFlowId = ULONG;
constexpr int kQosTrafficTypeAudioVideo = 3;
constexpr DWORD kQosNonAdaptiveFlow = 0x00000002UL;

using QosCreateHandleFn = BOOL(WINAPI*)(QosVersionAbi* version, PHANDLE qosHandle);
using QosAddSocketToFlowFn = BOOL(WINAPI*)(HANDLE qosHandle, SOCKET socket, PSOCKADDR destAddr,
                                           int trafficType, DWORD flags, QosFlowId* flowId);
using QosRemoveSocketFromFlowFn = BOOL(WINAPI*)(HANDLE qosHandle, SOCKET socket, QosFlowId flowId,
                                                DWORD reserved);
using QosCloseHandleFn = BOOL(WINAPI*)(HANDLE qosHandle);

template <typename Fn> Fn loadProc(HMODULE module, const char* symbol) noexcept {
    const FARPROC raw = ::GetProcAddress(module, symbol);
    if (raw == nullptr) { return nullptr; }
    static_assert(sizeof(Fn) == sizeof(FARPROC),
                  "qWave function pointer and FARPROC must be the same width to copy between them");
    Fn fn = nullptr;
    std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
    return fn;
}

sockaddr_in toSockAddr(MediaEndpoint endpoint) noexcept {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = endpoint.ipv4NetworkOrder;
    addr.sin_port = htons(endpoint.portHostOrder);
    return addr;
}
#endif

} // namespace

ScreenMediaSocket::~ScreenMediaSocket() { close(); }

bool ScreenMediaSocket::open() {
#ifdef _WIN32
    if (sock_ != INVALID_SOCKET) { return true; }

    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        qCWarning(lcScreenSocket) << "media socket() failed, WSA error" << ::WSAGetLastError();
        return false;
    }

    u_long nonBlocking = 1UL;
    if (::ioctlsocket(s, FIONBIO, &nonBlocking) != 0) {
        qCWarning(lcScreenSocket) << "media FIONBIO failed, WSA error" << ::WSAGetLastError();
        ::closesocket(s);
        return false;
    }

    // Prevent ICMP Port Unreachable responses from poisoning subsequent recvfrom calls.
    BOOL connReset = FALSE;
    DWORD bytesReturned = 0UL;
    if (::WSAIoctl(s, kSioUdpConnReset, &connReset, sizeof(connReset), nullptr, 0UL, &bytesReturned,
                   nullptr, nullptr) == SOCKET_ERROR) {
        qCDebug(lcScreenSocket) << "SIO_UDP_CONNRESET disable refused, WSA error"
                                << ::WSAGetLastError();
    }

    DWORD dontFragment = 1UL;
    if (::setsockopt(s, IPPROTO_IP, IP_DONTFRAGMENT, reinterpret_cast<const char*>(&dontFragment),
                     sizeof(dontFragment)) != 0) {
        qCDebug(lcScreenSocket) << "IP_DONTFRAGMENT refused, WSA error" << ::WSAGetLastError();
    }

    const int recvBuf = kMediaReceiveBufferBytes;
    if (::setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&recvBuf),
                     sizeof(recvBuf)) != 0) {
        qCDebug(lcScreenSocket) << "SO_RCVBUF refused, WSA error" << ::WSAGetLastError();
    }

    // Best-effort CS5 DSCP fallback when qWave is unavailable.
    DWORD tos = kMediaDscpCs5Tos;
    ::setsockopt(s, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&tos), sizeof(tos));

    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    any.sin_port = 0U;
    if (::bind(s, reinterpret_cast<const sockaddr*>(&any), static_cast<int>(sizeof(any))) != 0) {
        qCWarning(lcScreenSocket) << "media bind() failed, WSA error" << ::WSAGetLastError();
        ::closesocket(s);
        return false;
    }

    sockaddr_in bound{};
    int boundLen = static_cast<int>(sizeof(bound));
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &boundLen) != 0 ||
        bound.sin_port == 0U) {
        qCWarning(lcScreenSocket) << "media getsockname() failed, WSA error" << ::WSAGetLastError();
        ::closesocket(s);
        return false;
    }

    if (!initWakeSocket()) {
        qCWarning(lcScreenSocket) << "media wake socket init failed, WSA error"
                                  << ::WSAGetLastError();
        ::closesocket(s);
        return false;
    }

    sock_ = s;
    localPort_ = ntohs(bound.sin_port);
    return true;
#else
    return false;
#endif
}

void ScreenMediaSocket::close() noexcept {
#ifdef _WIN32
    detachHostQos();
    closeWakeSocket();
    if (sock_ != INVALID_SOCKET) {
        ::closesocket(sock_);
        sock_ = INVALID_SOCKET;
    }
    if (qwaveModule_ != nullptr) {
        ::FreeLibrary(static_cast<HMODULE>(qwaveModule_));
        qwaveModule_ = nullptr;
    }
#endif
    localPort_ = 0U;
    wakePending_.store(false, std::memory_order_release);
    wakeGen_.store(0ULL, std::memory_order_release);
}

bool ScreenMediaSocket::isOpen() const noexcept {
#ifdef _WIN32
    return sock_ != INVALID_SOCKET;
#else
    return false;
#endif
}

void ScreenMediaSocket::attachHostQos(MediaEndpoint host) noexcept {
#ifdef _WIN32
    detachHostQos();
    if (sock_ == INVALID_SOCKET || !host.valid()) { return; }

    if (qwaveModule_ == nullptr) {
        qwaveModule_ = ::LoadLibraryExW(L"qwave.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (qwaveModule_ == nullptr) { return; }

    auto* const module = static_cast<HMODULE>(qwaveModule_);
    const auto createHandle = loadProc<QosCreateHandleFn>(module, "QOSCreateHandle");
    const auto addFlow = loadProc<QosAddSocketToFlowFn>(module, "QOSAddSocketToFlow");
    const auto closeHandle = loadProc<QosCloseHandleFn>(module, "QOSCloseHandle");
    if (createHandle == nullptr || addFlow == nullptr || closeHandle == nullptr) { return; }

    QosVersionAbi version{};
    HANDLE handle = nullptr;
    if (createHandle(&version, &handle) == FALSE || handle == nullptr) { return; }

    sockaddr_in dest = toSockAddr(host);
    QosFlowId flowId = 0UL;
    if (addFlow(handle, sock_, reinterpret_cast<PSOCKADDR>(&dest), kQosTrafficTypeAudioVideo,
                kQosNonAdaptiveFlow, &flowId) == FALSE) {
        closeHandle(handle);
        return;
    }

    qosHandle_ = handle;
    qosFlowId_ = static_cast<std::uint32_t>(flowId);
#else
    static_cast<void>(host);
#endif
}

void ScreenMediaSocket::detachHostQos() noexcept {
#ifdef _WIN32
    if (qosHandle_ == nullptr) { return; }
    if (qwaveModule_ != nullptr) {
        auto* const module = static_cast<HMODULE>(qwaveModule_);
        if (qosFlowId_ != 0U && sock_ != INVALID_SOCKET) {
            const auto removeFlow =
                loadProc<QosRemoveSocketFromFlowFn>(module, "QOSRemoveSocketFromFlow");
            if (removeFlow != nullptr) {
                removeFlow(qosHandle_, sock_, static_cast<QosFlowId>(qosFlowId_), 0UL);
            }
        }
        const auto closeHandle = loadProc<QosCloseHandleFn>(module, "QOSCloseHandle");
        if (closeHandle != nullptr) { closeHandle(qosHandle_); }
    }
    qosHandle_ = nullptr;
    qosFlowId_ = 0U;
#endif
}

std::size_t ScreenMediaSocket::receiveBatch(DatagramBatch& out) noexcept {
#ifdef _WIN32
    if (sock_ == INVALID_SOCKET) {
        out.setCount(0U);
        return 0U;
    }

    std::size_t received = 0U;
    while (received < DatagramBatch::kCapacity) {
        sockaddr_in from{};
        int fromLen = static_cast<int>(sizeof(from));
        const int n = ::recvfrom(sock_, reinterpret_cast<char*>(out.bytes(received)),
                                 static_cast<int>(DatagramBatch::kSlotBytes), 0,
                                 reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n == SOCKET_ERROR) {
            const int err = ::WSAGetLastError();
            if (err == WSAEMSGSIZE) {
                // Datagram exceeded kSlotBytes; report oversized so LaneReceiver rejects it.
                out.setLength(received, DatagramBatch::kSlotBytes);
                out.setSender(received, MediaEndpoint{from.sin_addr.s_addr, ntohs(from.sin_port)});
                ++received;
                continue;
            }
            if (err == WSAEWOULDBLOCK || err == WSAEINTR) { break; }
            break;
        }
        if (n < 0) { break; }
        out.setLength(received, static_cast<std::size_t>(n));
        out.setSender(received, MediaEndpoint{from.sin_addr.s_addr, ntohs(from.sin_port)});
        ++received;
    }
    out.setCount(received);
    return received;
#else
    out.setCount(0U);
    return 0U;
#endif
}

bool ScreenMediaSocket::sendTo(MediaEndpoint dest, const std::uint8_t* data,
                               std::size_t len) noexcept {
#ifdef _WIN32
    if (sock_ == INVALID_SOCKET || !dest.valid() || data == nullptr || len == 0U ||
        len > dish::screen::kMediaDatagramMaxBytes) {
        return false;
    }
    const sockaddr_in addr = toSockAddr(dest);
    const int sent =
        ::sendto(sock_, reinterpret_cast<const char*>(data), static_cast<int>(len), 0,
                 reinterpret_cast<const sockaddr*>(&addr), static_cast<int>(sizeof(addr)));
    return sent == static_cast<int>(len);
#else
    static_cast<void>(dest);
    static_cast<void>(data);
    static_cast<void>(len);
    return false;
#endif
}

bool ScreenMediaSocket::wait(std::uint64_t waitUs) noexcept {
#ifdef _WIN32
    if (sock_ == INVALID_SOCKET) { return false; }

    std::array<WSAPOLLFD, 2> fds{};
    fds[0].fd = sock_;
    fds[0].events = POLLRDNORM;
    ULONG nfds = 1UL;
    if (wakeSock_ != INVALID_SOCKET) {
        fds[1].fd = wakeSock_;
        fds[1].events = POLLRDNORM;
        nfds = 2UL;
    }

    int timeoutMs = -1;
    if (waitUs != UINT64_MAX) {
        const std::uint64_t roundedMs = (waitUs + kUsPerMs - 1ULL) / kUsPerMs;
        const std::uint64_t capped =
            std::min<std::uint64_t>(roundedMs, static_cast<std::uint64_t>(INT_MAX));
        timeoutMs = static_cast<int>(capped);
    }
    constexpr int kFallbackPollCapMs = 50;
    if (wakeSock_ == INVALID_SOCKET && (timeoutMs < 0 || timeoutMs > kFallbackPollCapMs)) {
        timeoutMs = kFallbackPollCapMs;
    }

    const int rc = ::WSAPoll(fds.data(), nfds, timeoutMs);
    if (rc <= 0) { return false; }

    if (nfds == 2UL &&
        (static_cast<unsigned int>(fds[1].revents) & static_cast<unsigned int>(POLLRDNORM)) != 0U) {
        drainWakeSocket();
        return true;
    }
    return false;
#else
    static_cast<void>(waitUs);
    return false;
#endif
}

void ScreenMediaSocket::wake() noexcept {
#ifdef _WIN32
    if (wakeSock_ == INVALID_SOCKET) { return; }
    wakeGen_.fetch_add(1ULL, std::memory_order_seq_cst);
    if (wakePending_.exchange(true, std::memory_order_seq_cst)) { return; }
    const char byte = 1;
    if (::send(wakeSock_, &byte, 1, 0) == SOCKET_ERROR) {
        wakePending_.store(false, std::memory_order_release);
    }
#endif
}

MediaEndpoint ScreenMediaSocket::parseIpv4(const char* ipLiteral,
                                           std::uint16_t portHostOrder) noexcept {
#ifdef _WIN32
    if (ipLiteral == nullptr || portHostOrder == 0U) { return {}; }
    in_addr parsed{};
    if (::inet_pton(AF_INET, ipLiteral, &parsed) != 1) { return {}; }
    return MediaEndpoint{parsed.s_addr, portHostOrder};
#else
    static_cast<void>(ipLiteral);
    static_cast<void>(portHostOrder);
    return {};
#endif
}

bool ScreenMediaSocket::initWakeSocket() noexcept {
#ifdef _WIN32
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { return false; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    int len = static_cast<int>(sizeof(addr));
    u_long nonBlocking = 1UL;
    if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), len) != 0 ||
        ::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0 ||
        ::connect(s, reinterpret_cast<const sockaddr*>(&addr), len) != 0 ||
        ::ioctlsocket(s, FIONBIO, &nonBlocking) != 0) {
        ::closesocket(s);
        return false;
    }
    wakeSock_ = s;
    return true;
#else
    return false;
#endif
}

void ScreenMediaSocket::closeWakeSocket() noexcept {
#ifdef _WIN32
    if (wakeSock_ != INVALID_SOCKET) {
        ::closesocket(wakeSock_);
        wakeSock_ = INVALID_SOCKET;
    }
#endif
}

void ScreenMediaSocket::drainWakeSocket() noexcept {
#ifdef _WIN32
    if (wakeSock_ == INVALID_SOCKET) { return; }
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

} // namespace dish::source::screen
