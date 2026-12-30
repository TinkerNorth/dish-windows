// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable that carries Dish's network code (tests/CMakeLists.txt adds
// it). A test talks to listeners of its own, which sit on the loopback ports Windows hands out for
// port 0. RFC 5737's documentation addresses are hosts that never answer: what a test sends there
// is swallowed here, so it neither reaches the router nor depends on what the router does with it.
// Any other address may be somebody's satellite, Moonlight host or TV, and trying one ends the run.
//
// Dish's own sockets and Qt's are reached through the import tables of the executable and of
// Qt6Network. WinHTTP opens its own out of sight, so Qt's proxy search, the one thing here that
// asks it, is off.

#include "HermeticNetwork.h"

#include "BeforeStaticObjects.h"

#include <winsock2.h>

#include <mswsock.h>
#include <windows.h>
#include <ws2tcpip.h>

#include <QAbstractSocket>
#include <QNetworkProxyFactory>
#include <QString>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>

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

// The other ways to a host. Nothing here takes one today, and whoever starts to has to judge the
// address first, as the functions above do.
void refuseUnjudged() { refuse(L"a network call", L"this file does not judge"); }

constexpr std::pair<const wchar_t*, const char*> kUnjudged[] = {
    {L"ws2_32.dll", "WSASendTo"},         {L"ws2_32.dll", "WSAConnectByNameA"},
    {L"ws2_32.dll", "WSAConnectByNameW"}, {L"ws2_32.dll", "WSAConnectByList"},
    {L"ws2_32.dll", "GetAddrInfoW"},      {L"ws2_32.dll", "GetAddrInfoExA"},
    {L"ws2_32.dll", "GetAddrInfoExW"},    {L"ws2_32.dll", "GetNameInfoW"},
    {L"ws2_32.dll", "getnameinfo"},       {L"ws2_32.dll", "gethostbyname"},
    {L"ws2_32.dll", "gethostbyaddr"},     {L"dnsapi.dll", "DnsQueryEx"},
    {L"dnsapi.dll", "DnsQuery_A"},        {L"dnsapi.dll", "DnsQuery_W"},
    {L"winhttp.dll", "WinHttpConnect"},   {L"winhttp.dll", "WinHttpGetProxyForUrl"},
};

// Qt sends every datagram through the WSASendMsg this call hands it.
int WSAAPI guardedIoctl(SOCKET s, DWORD code, LPVOID in, DWORD inSize, LPVOID out, DWORD outSize,
                        LPDWORD returned, LPWSAOVERLAPPED overlapped,
                        LPWSAOVERLAPPED_COMPLETION_ROUTINE done) {
    const auto asksFor = [&](const GUID& extension) {
        return code == SIO_GET_EXTENSION_FUNCTION_POINTER && inSize == sizeof(extension) &&
               std::memcmp(in, &extension, sizeof(extension)) == 0;
    };
    if (asksFor(GUID(WSAID_CONNECTEX))) { refuseUnjudged(); }
    if (asksFor(GUID(WSAID_WSASENDMSG))) {
        *static_cast<LPFN_WSASENDMSG*>(out) = &guardedSendMsg;
        *returned = sizeof(LPFN_WSASENDMSG);
        return 0;
    }
    return realIoctl(s, code, in, inSize, out, outSize, returned, overlapped, done);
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

void replaceImport(HMODULE module, const void* real, void* guarded) {
    auto* base = reinterpret_cast<std::byte*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& table = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT];
    const std::span imports(reinterpret_cast<void**>(base + table.VirtualAddress),
                            table.Size / sizeof(void*));
    DWORD protection = 0;
    ::VirtualProtect(imports.data(), table.Size, PAGE_READWRITE, &protection);
    for (void*& address : imports) {
        if (address == real) { address = guarded; }
    }
    ::VirtualProtect(imports.data(), table.Size, protection, &protection);
}

HMODULE moduleHolding(const void* address) {
    HMODULE module = nullptr;
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCWSTR>(address), &module);
    return module;
}

// Returns the function replaced, null when neither module can have imported it.
FARPROC replaceImports(const wchar_t* library, const char* name, void* guarded) {
    const HMODULE loaded = ::GetModuleHandleW(library);
    const FARPROC real = loaded != nullptr ? ::GetProcAddress(loaded, name) : nullptr;
    if (real == nullptr) { return nullptr; }
    for (HMODULE module :
         {::GetModuleHandleW(nullptr), moduleHolding(&QAbstractSocket::staticMetaObject)}) {
        replaceImport(module, reinterpret_cast<const void*>(real), guarded);
    }
    return real;
}

template <typename Function> void guard(const char* name, Function& real, Function guarded) {
    real = reinterpret_cast<Function>(
        replaceImports(L"ws2_32.dll", name, reinterpret_cast<void*>(guarded)));
}

void guardTheNetwork() {
    QNetworkProxyFactory::setUseSystemConfiguration(false);
    for (const auto& [library, name] : kUnjudged) {
        replaceImports(library, name, reinterpret_cast<void*>(&refuseUnjudged));
    }
    guard("connect", realConnect, &guardedConnect);
    guard("WSAConnect", realWsaConnect, &guardedWsaConnect);
    guard("sendto", realSendTo, &guardedSendTo);
    guard("WSASendMsg", realSendMsg, &guardedSendMsg);
    guard("WSAIoctl", realIoctl, &guardedIoctl);
    guard("getaddrinfo", realGetAddrInfo, &guardedGetAddrInfo);
}

} // namespace

DISH_BEFORE_STATIC_OBJECTS(guardTheNetwork)
