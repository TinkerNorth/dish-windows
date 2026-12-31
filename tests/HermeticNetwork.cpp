// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable that carries Dish's network code (tests/CMakeLists.txt adds
// it). A test talks to listeners of its own, which sit on the loopback ports Windows hands out for
// port 0. RFC 5737's documentation addresses are hosts that never answer: what a test sends there
// is swallowed here, so it neither reaches the router nor depends on what the router does with it.
// Any other address may be somebody's satellite, Moonlight host or TV, and trying one ends the run.
//
// What Dish and Qt can reach a host with, they import: every function the executable and Qt6Network
// take from a network library is judged here, known to reach nobody, or ends the run.

#include "HermeticNetwork.h"

#include "BeforeStaticObjects.h"

#include <winsock2.h>

#include <mswsock.h>
#include <windows.h>
#include <ws2tcpip.h>

#include <QAbstractSocket>
#include <QNetworkProxyFactory>
#include <QString>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <unordered_map>

using dish::test::Reach;

namespace {

constexpr std::uint16_t kFirstPortWindowsHandsOut = 49152;

[[noreturn]] void refuse(const wchar_t* what, const wchar_t* where) {
    std::fwprintf(stderr, L"HermeticNetwork: %ls %ls; a test must not reach a real host\n", what,
                  where);
    // Rather than abort(): Catch2, Qt Test and ASan all answer one of these by naming the test.
    ::RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    std::_Exit(EXIT_FAILURE);
}

bool isDocumentationAddress(std::uint32_t ip) {
    const std::uint32_t network = ip >> 8U;
    return network == 0xC00002U || network == 0xC63364U || network == 0xCB0071U;
}

} // namespace

Reach dish::test::reachOf(const sockaddr* to) {
    if (to == nullptr) { return Reach::OwnListener; }
    IN_ADDR ip{};
    if (to->sa_family == AF_INET) {
        ip = reinterpret_cast<const sockaddr_in*>(to)->sin_addr;
    } else if (to->sa_family == AF_INET6) {
        // Qt's sockets are dual-stack and spell an IPv4 address ::ffff:a.b.c.d.
        const IN6_ADDR& v6 = reinterpret_cast<const sockaddr_in6*>(to)->sin6_addr;
        if (::IN6_IS_ADDR_V4MAPPED(&v6) != FALSE) {
            std::memcpy(&ip, &v6.u.Byte[12], sizeof(ip));
        } else if (::IN6_IS_ADDR_LOOPBACK(&v6) != FALSE) {
            ip.s_addr = htonl(INADDR_LOOPBACK);
        }
    }
    if (isDocumentationAddress(ntohl(ip.s_addr))) { return Reach::NeverAnswers; }
    // Both families keep the port in the same place.
    const std::uint16_t port = ntohs(reinterpret_cast<const sockaddr_in*>(to)->sin_port);
    const bool handedOut = port == 0 || port >= kFirstPortWindowsHandsOut;
    return ip.s_net == 127 && handedOut ? Reach::OwnListener : Reach::OffLimits;
}

namespace {

// True when the call goes through, false when it is swallowed.
bool answers(const sockaddr* to, int size) {
    const Reach reach = dish::test::reachOf(to);
    if (reach == Reach::OffLimits) {
        std::array<wchar_t, 64> where{};
        auto length = static_cast<DWORD>(where.size());
        ::WSAAddressToStringW(const_cast<sockaddr*>(to), static_cast<DWORD>(size), nullptr,
                              where.data(), &length);
        refuse(L"a packet to", where.data());
    }
    return reach == Reach::OwnListener;
}

decltype(&::connect) realConnect = nullptr;
decltype(&::WSAConnect) realWsaConnect = nullptr;
decltype(&::sendto) realSendTo = nullptr;
decltype(&::WSASendMsg) realSendMsg = nullptr;
decltype(&::WSAIoctl) realIoctl = nullptr;
decltype(&::setsockopt) realSetSockOpt = nullptr;
decltype(&::getaddrinfo) realGetAddrInfo = nullptr;

int neverAnswers() {
    ::WSASetLastError(WSAEWOULDBLOCK);
    return SOCKET_ERROR;
}

int WSAAPI guardedConnect(SOCKET s, const sockaddr* to, int size) {
    return answers(to, size) ? realConnect(s, to, size) : neverAnswers();
}

int WSAAPI guardedWsaConnect(SOCKET s, const sockaddr* to, int size, LPWSABUF callerData,
                             LPWSABUF calleeData, LPQOS sendQos, LPQOS groupQos) {
    return answers(to, size)
               ? realWsaConnect(s, to, size, callerData, calleeData, sendQos, groupQos)
               : neverAnswers();
}

int WSAAPI guardedSendTo(SOCKET s, const char* data, int size, int flags, const sockaddr* to,
                         int toSize) {
    return answers(to, toSize) ? realSendTo(s, data, size, flags, to, toSize) : size;
}

int WSAAPI guardedSendMsg(SOCKET s, LPWSAMSG message, DWORD flags, LPDWORD sent,
                          LPWSAOVERLAPPED overlapped, LPWSAOVERLAPPED_COMPLETION_ROUTINE done) {
    if (answers(message->name, message->namelen)) {
        return realSendMsg(s, message, flags, sent, overlapped, done);
    }
    *sent = 0;
    for (const WSABUF& buffer : std::span(message->lpBuffers, message->dwBufferCount)) {
        *sent += buffer.len;
    }
    return 0;
}

void refuseUnjudged() { refuse(L"a network call", L"this file does not judge"); }

// Hands out functions no import table names. Qt sends every datagram through one of them.
int WSAAPI guardedIoctl(SOCKET s, DWORD code, LPVOID in, DWORD inSize, LPVOID out, DWORD outSize,
                        LPDWORD returned, LPWSAOVERLAPPED overlapped,
                        LPWSAOVERLAPPED_COMPLETION_ROUTINE done) {
    const auto asksFor = [&](const GUID& extension) {
        return inSize == sizeof(extension) && std::memcmp(in, &extension, sizeof(extension)) == 0;
    };
    const bool asksForOne = code == SIO_GET_EXTENSION_FUNCTION_POINTER;
    if (asksForOne && asksFor(GUID(WSAID_WSASENDMSG))) {
        *static_cast<LPFN_WSASENDMSG*>(out) = &guardedSendMsg;
        *returned = sizeof(LPFN_WSASENDMSG);
        return 0;
    }
    if ((asksForOne && !asksFor(GUID(WSAID_WSARECVMSG))) ||
        code == SIO_GET_MULTIPLE_EXTENSION_FUNCTION_POINTER) {
        refuseUnjudged();
    }
    return realIoctl(s, code, in, inSize, out, outSize, returned, overlapped, done);
}

// Whoever joins a multicast group tells the router.
int WSAAPI guardedSetSockOpt(SOCKET s, int level, int option, const char* value, int size) {
    static_assert(IP_ADD_MEMBERSHIP == IPV6_ADD_MEMBERSHIP);
    const bool joins = option == IP_ADD_MEMBERSHIP || option == IP_ADD_SOURCE_MEMBERSHIP ||
                       option == MCAST_JOIN_GROUP || option == MCAST_JOIN_SOURCE_GROUP;
    if (joins && (level == IPPROTO_IP || level == IPPROTO_IPV6)) {
        refuse(L"joining", L"a multicast group");
    }
    return realSetSockOpt(s, level, option, value, size);
}

int WSAAPI guardedGetAddrInfo(PCSTR name, PCSTR service, const ADDRINFOA* hints,
                              PADDRINFOA* found) {
    IN6_ADDR literal{};
    const bool asksNobody = name == nullptr || ::_stricmp(name, "localhost") == 0 ||
                            ::inet_pton(AF_INET, name, &literal) == 1 ||
                            ::inet_pton(AF_INET6, name, &literal) == 1;
    if (!asksNobody) {
        refuse(L"a name lookup of", QString::fromLatin1(name).toStdWString().c_str());
    }
    return realGetAddrInfo(name, service, hints, found);
}

// The libraries Dish and Qt can reach a host through.
constexpr const char* kNetworkLibraries[] = {"ws2_32.dll", "dnsapi.dll", "winhttp.dll",
                                             "iphlpapi.dll"};

// Of their functions, the ones in use that reach nobody, or nobody a judged one has not reached
// before, all of them Winsock's. Whoever starts to use another has to judge it first.
constexpr const char* kReachNobody[] = {
    "__WSAFDIsSet", "accept",          "bind",        "closesocket",
    "freeaddrinfo", "getpeername",     "getsockname", "getsockopt",
    "htonl",        "htons",           "inet_ntop",   "inet_pton",
    "ioctlsocket",  "listen",          "ntohl",       "ntohs",
    "recv",         "recvfrom",        "select",      "send",
    "shutdown",     "socket",          "WSAAccept",   "WSAAddressToStringW",
    "WSACleanup",   "WSAGetLastError", "WSAHtonl",    "WSANtohl",
    "WSANtohs",     "WSAPoll",         "WSARecv",     "WSARecvFrom",
    "WSASend",      "WSASetLastError", "WSASocketW",  "WSAStartup"};

void* winsock(const char* name) {
    return reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ws2_32.dll"), name));
}

// What takes the place of an import, by the function imported. Any other ends the run.
using StandIns = std::unordered_map<const void*, void*>;

template <typename Function>
void judge(StandIns& standIns, const char* name, Function& real, Function guarded) {
    void* const function = winsock(name);
    real = reinterpret_cast<Function>(function);
    standIns[function] = reinterpret_cast<void*>(guarded);
}

void guardImports(HMODULE module, const StandIns& standIns) {
    auto* const base = reinterpret_cast<std::byte*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& table = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const auto* from =
        reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + table.VirtualAddress);
    for (; from->Name != 0; ++from) {
        const auto* const library = reinterpret_cast<const char*>(base + from->Name);
        const auto isIt = [library](const char* one) { return ::_stricmp(one, library) == 0; };
        if (std::ranges::none_of(kNetworkLibraries, isIt)) { continue; }
        auto** function = reinterpret_cast<void**>(base + from->FirstThunk);
        for (; *function != nullptr; ++function) {
            const auto standIn = standIns.find(*function);
            DWORD protection = 0;
            ::VirtualProtect(function, sizeof(*function), PAGE_READWRITE, &protection);
            *function = standIn != standIns.end() ? standIn->second
                                                  : reinterpret_cast<void*>(&refuseUnjudged);
            ::VirtualProtect(function, sizeof(*function), protection, &protection);
        }
    }
}

HMODULE moduleHolding(const void* address) {
    HMODULE module = nullptr;
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCWSTR>(address), &module);
    return module;
}

void guardTheNetwork() {
    // Qt's proxy search would end the run at the first connection to another host.
    QNetworkProxyFactory::setUseSystemConfiguration(false);
    StandIns standIns;
    for (const char* name : kReachNobody) { standIns[winsock(name)] = winsock(name); }
    judge(standIns, "connect", realConnect, &guardedConnect);
    judge(standIns, "WSAConnect", realWsaConnect, &guardedWsaConnect);
    judge(standIns, "sendto", realSendTo, &guardedSendTo);
    judge(standIns, "WSASendMsg", realSendMsg, &guardedSendMsg);
    judge(standIns, "WSAIoctl", realIoctl, &guardedIoctl);
    judge(standIns, "setsockopt", realSetSockOpt, &guardedSetSockOpt);
    judge(standIns, "getaddrinfo", realGetAddrInfo, &guardedGetAddrInfo);
    guardImports(::GetModuleHandleW(nullptr), standIns);
    guardImports(moduleHolding(&QAbstractSocket::staticMetaObject), standIns);
}

} // namespace

DISH_BEFORE_STATIC_OBJECTS(guardTheNetwork)
