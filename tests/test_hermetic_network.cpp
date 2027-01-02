// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticNetwork.cpp from the inside: what the code under test sends stays in this process, and
// nothing from anywhere else gets in.

#include "HermeticNetwork.h"
#include "InstalledCatalog.h"
#include "Network/ScopedSocket.h"
#include "Network/WinsockInit.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkDatagram>
#include <QNetworkProxyFactory>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>

#include <winsock2.h>
#include <ws2tcpip.h>

// Pulls windows.h, so it stays last: no Win32 macro may reach the Qt headers.
#include <windows.h>

#include <iphlpapi.h>

#include <icmpapi.h>
#include <mswsock.h>
#include <windns.h>
#include <winhttp.h>
#pragma comment(lib, "dnsapi.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "winhttp.lib")

#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>

using dish::test::askedForEveryAddress;
using dish::test::judgementOf;
using dish::test::lastRefusal;
using dish::test::Library;
using dish::test::Reach;
using dish::test::reachOf;

namespace {

SOCKADDR_INET address(const char* ip, std::uint16_t port) {
    SOCKADDR_INET to{};
    const bool v6 = ::inet_pton(AF_INET6, ip, &to.Ipv6.sin6_addr) == 1;
    REQUIRE((v6 || ::inet_pton(AF_INET, ip, &to.Ipv4.sin_addr) == 1));
    to.si_family = v6 ? AF_INET6 : AF_INET;
    to.Ipv4.sin_port = htons(port); // where IPv6 keeps it too
    return to;
}

// What is not a test's own listener. Each attempt is harmless without the guard too: nobody listens
// on port 9 of this PC, and a name of 64 characters is one too long for DNS.
constexpr sockaddr_in kPort9{
    .sin_family = AF_INET, .sin_port = 0x0900, .sin_addr = {.S_un = {.S_un_b = {127, 0, 0, 1}}}};
const auto* const toPort9 = reinterpret_cast<const sockaddr*>(&kPort9);
void sends(SOCKET own) { ::sendto(own, "x", 1, 0, toPort9, sizeof(kPort9)); }
void sendsAsEnetDoes(SOCKET own) {
    sockaddr_in to = kPort9;
    WSAMSG message{};
    message.name = reinterpret_cast<sockaddr*>(&to);
    message.namelen = sizeof(to);
    DWORD sent = 0;
    ::WSASendMsg(own, &message, 0, &sent, nullptr, nullptr);
}
void connects(SOCKET own) { ::connect(own, toPort9, sizeof(kPort9)); }
void listensOnPort9(SOCKET own) { ::bind(own, toPort9, sizeof(kPort9)); }
void listensOnAnotherHost(SOCKET own) {
    const SOCKADDR_INET at = address("192.0.2.1", 0); // which Windows refuses by itself
    ::bind(own, reinterpret_cast<const sockaddr*>(&at), sizeof(at.Ipv4));
}
void looksUpAName(SOCKET /*own*/) {
    static const std::string name(64, 'a');
    ADDRINFOA* found = nullptr;
    if (::getaddrinfo(name.c_str(), nullptr, nullptr, &found) == 0) { ::freeaddrinfo(found); }
}

// The same through calls nothing in Dish makes today, as harmless.
void sendsAnotherWay(SOCKET own) {
    ::WSASendTo(own, nullptr, 0, nullptr, 0, toPort9, sizeof(kPort9), nullptr, nullptr);
}
void asksForConnectEx(SOCKET own) {
    GUID wanted = WSAID_CONNECTEX;
    LPFN_CONNECTEX connectEx = nullptr;
    DWORD size = 0;
    ::WSAIoctl(own, SIO_GET_EXTENSION_FUNCTION_POINTER, &wanted, sizeof(wanted), &connectEx,
               sizeof(connectEx), &size, nullptr, nullptr);
}
void asksForRegisteredIo(SOCKET own) {
    GUID wanted = WSAID_MULTIPLE_RIO;
    RIO_EXTENSION_FUNCTION_TABLE rio{};
    DWORD size = 0;
    ::WSAIoctl(own, SIO_GET_MULTIPLE_EXTENSION_FUNCTION_POINTER, &wanted, sizeof(wanted), &rio,
               sizeof(rio), &size, nullptr, nullptr);
}
void looksUpAWideName(SOCKET /*own*/) {
    static const std::wstring name(64, L'a');
    ADDRINFOW* found = nullptr;
    if (::GetAddrInfoW(name.c_str(), nullptr, nullptr, &found) == 0) { ::FreeAddrInfoW(found); }
}
void looksUpAnAddress(SOCKET /*own*/) {
    std::array<char, NI_MAXHOST> name{};
    ::getnameinfo(toPort9, sizeof(kPort9), name.data(), static_cast<DWORD>(name.size()), nullptr, 0,
                  0);
}
void asksDns(SOCKET /*own*/) { ::DnsQueryEx(nullptr, nullptr, nullptr); }
void browsesTheNetwork(SOCKET /*own*/) { ::DnsServiceBrowse(nullptr, nullptr); }
void pings(SOCKET /*own*/) {
    ::IcmpSendEcho(INVALID_HANDLE_VALUE, 0, nullptr, 0, nullptr, nullptr, 0, 0);
}
template <int level, int option> void sets(SOCKET own) {
    ::setsockopt(own, level, option, nullptr, 0); // Windows refuses an option without a value
}
void searchesForAProxy(SOCKET /*own*/) {
    ::WinHttpGetProxyForUrl(nullptr, nullptr, nullptr, nullptr);
}

// The refusal is a structured exception, so a test can take it before Catch2 ends the run with it.
// A real access violation says which address it hit; the refusal says nothing.
int isTheRefusal(const EXCEPTION_POINTERS* raised) {
    return raised->ExceptionRecord->NumberParameters == 0 ? EXCEPTION_EXECUTE_HANDLER
                                                          : EXCEPTION_CONTINUE_SEARCH;
}
bool endsTheRun(void (*attempt)(SOCKET), SOCKET own) {
    __try {
        attempt(own);
    } __except (isTheRefusal(GetExceptionInformation())) { return true; }
    return false;
}

} // namespace

TEST_CASE("No test asks the network for a proxy", "[hermetic]") {
    // Qt would, at its first connection to another host: Windows then searches over DHCP and DNS.
    CHECK_FALSE(QNetworkProxyFactory::usesSystemConfiguration());
}

TEST_CASE("An address is a test's own, one that never answers, or off limits", "[hermetic]") {
    struct Row {
        const char* ip;
        std::uint16_t port;
        Reach reach;
    };
    for (const auto& [ip, port, reach] : std::initializer_list<Row>{
             {"127.0.0.1", 0, Reach::OwnListener},
             {"127.0.0.1", 49152, Reach::OwnListener},
             {"127.255.255.255", 65535, Reach::OwnListener},
             {"::1", 49152, Reach::OwnListener},
             {"::ffff:127.0.0.1", 49152, Reach::OwnListener}, // how Qt's sockets spell it
             // The services of this PC, an installed Satellite's among them.
             {"127.0.0.1", 49151, Reach::OffLimits},
             {"::1", 49151, Reach::OffLimits},
             {"::ffff:127.0.0.1", 9877, Reach::OffLimits},
             // The three networks of RFC 5737, on any port, and what lies beside them.
             {"192.0.2.0", 1, Reach::NeverAnswers},
             {"192.0.2.255", 65535, Reach::NeverAnswers},
             {"198.51.100.1", 47989, Reach::NeverAnswers},
             {"203.0.113.1", 50000, Reach::NeverAnswers},
             {"::ffff:198.51.100.1", 50000, Reach::NeverAnswers},
             {"192.0.1.255", 50000, Reach::OffLimits},
             {"192.0.3.0", 50000, Reach::OffLimits},
             // Anybody, on a port that would be a test's own on this PC.
             {"10.0.0.1", 50000, Reach::OffLimits},
             {"224.0.0.251", 50000, Reach::OffLimits},
             {"255.255.255.255", 50000, Reach::OffLimits},
             {"0.0.0.0", 50000, Reach::OffLimits},
             {"::", 50000, Reach::OffLimits},
             {"fe80::1", 50000, Reach::OffLimits},
             {"::ffff:10.0.0.1", 50000, Reach::OffLimits}}) {
        CAPTURE(ip, port);
        const SOCKADDR_INET to = address(ip, port);
        CHECK(reachOf(reinterpret_cast<const sockaddr*>(&to)) == reach);
    }
    SOCKADDR_INET notAnIp = address("127.0.0.1", 50000);
    notAnIp.si_family = AF_UNIX;
    CHECK(reachOf(reinterpret_cast<const sockaddr*>(&notAnIp)) == Reach::OffLimits);
    CHECK(reachOf(nullptr) == Reach::OwnListener);
}

TEST_CASE("A test may look up what nobody has to be asked for", "[hermetic]") {
    const dish::net::WinsockInit winsock;
    for (const char* name :
         std::initializer_list<const char*>{nullptr, "localhost", "127.0.0.1", "::1"}) {
        ADDRINFOA* found = nullptr;
        CHECK(::getaddrinfo(name, "50000", nullptr, &found) == 0);
        if (found != nullptr) { ::freeaddrinfo(found); }
    }
}

TEST_CASE("A test talks to its own listeners, through Qt and through Winsock", "[hermetic]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    const QHostAddress here(QHostAddress::LocalHost);

    QTcpServer tcp;
    REQUIRE(tcp.listen(here));
    QTcpSocket caller;
    caller.connectToHost(here, tcp.serverPort());
    CHECK(caller.waitForConnected());

    QUdpSocket udp;
    REQUIRE(udp.bind(here));
    CHECK(QUdpSocket().writeDatagram("by Qt", here, udp.localPort()) == 5);
    const dish::net::ScopedSocket own;
    const SOCKADDR_INET to = address("127.0.0.1", udp.localPort());
    CHECK(::connect(own.get(), reinterpret_cast<const sockaddr*>(&to), sizeof(to.Ipv4)) == 0);
    CHECK(::sendto(own.get(), "by Winsock", 10, 0, nullptr, 0) == 10);
    REQUIRE(udp.waitForReadyRead());
    CHECK(udp.receiveDatagram().data() == "by Qt");
    REQUIRE((udp.hasPendingDatagrams() || udp.waitForReadyRead()));
    CHECK(udp.receiveDatagram().data() == "by Winsock");
}

TEST_CASE("A socket that asks for every address of the PC hears this PC alone", "[hermetic]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    for (const char* every : {"0.0.0.0", "::"}) {
        CAPTURE(every);
        SOCKADDR_INET at = address(every, 0);
        auto* const where = reinterpret_cast<sockaddr*>(&at);
        int size = sizeof(at);
        const SOCKET own = ::socket(at.si_family, SOCK_DGRAM, IPPROTO_UDP);
        CHECK(::bind(own, where, size) == 0);
        CHECK(::getsockname(own, where, &size) == 0);
        ::closesocket(own);
        CHECK(QHostAddress(where).isLoopback());
        CHECK(askedForEveryAddress(ntohs(at.Ipv4.sin_port)));
    }

    QTcpServer tcp; // a socket for both versions
    REQUIRE(tcp.listen(QHostAddress::Any));
    CHECK(tcp.serverAddress().isLoopback());
    CHECK(askedForEveryAddress(tcp.serverPort()));
    QTcpSocket caller;
    caller.connectToHost(QHostAddress::LocalHost, tcp.serverPort());
    CHECK(caller.waitForConnected());

    // What a socket asked for is kept, for a test that has to know.
    QUdpSocket quiet;
    REQUIRE(quiet.bind(QHostAddress::LocalHost));
    CHECK_FALSE(askedForEveryAddress(quiet.localPort()));
}

TEST_CASE("A test listens again on a port it has had", "[hermetic]") {
    dish::test::ensureApp();
    quint16 port = 0;
    {
        QUdpSocket first;
        REQUIRE(first.bind(QHostAddress::LocalHost));
        port = first.localPort();
    }
    CHECK(QUdpSocket().bind(QHostAddress::AnyIPv4, port));
    CHECK(askedForEveryAddress(port));
}

TEST_CASE("Another host never hears from a test and never answers it", "[hermetic]") {
    // Without the guard nothing leaves this PC either: Windows refuses all but the last by itself,
    // and connecting a datagram socket sends nothing.
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    const QHostAddress anotherHost(QStringLiteral("192.0.2.1"));

    QTcpSocket tcp;
    tcp.connectToHost(anotherHost, 0);
    CHECK(tcp.state() == QAbstractSocket::ConnectingState);

    const QByteArray tooBig(70'000, 'x'); // for any datagram
    QUdpSocket qt;
    CHECK(qt.writeDatagram(tooBig, anotherHost, 9) == tooBig.size());

    const dish::net::ScopedSocket own;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(anotherHost.toIPv4Address());
    to.sin_port = htons(9);
    CHECK(::sendto(own.get(), tooBig.constData(), static_cast<int>(tooBig.size()), 0,
                   reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == tooBig.size());
    const int answer = ::connect(own.get(), reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    const int why = ::WSAGetLastError();
    CHECK(answer == SOCKET_ERROR);
    CHECK(why == WSAEWOULDBLOCK); // as from a connection still being made
}

TEST_CASE("Whatever is not a test's own listener ends the run", "[hermetic]") {
    const dish::net::WinsockInit winsock;
    const dish::net::ScopedSocket own;
    CHECK(endsTheRun(&sends, own.get()));
    CHECK(std::wstring(lastRefusal()).find(L" a packet to 127.0.0.1:9;") != std::wstring::npos);
    CHECK(endsTheRun(&sendsAsEnetDoes, own.get()));
    CHECK(endsTheRun(&connects, own.get()));
    CHECK(endsTheRun(&looksUpAName, own.get()));
    CHECK(endsTheRun(&listensOnPort9, own.get())); // a port Windows did not pick for this process
    CHECK(std::wstring(lastRefusal()).find(L" listening on 127.0.0.1:9;") != std::wstring::npos);
    CHECK(endsTheRun(&listensOnAnotherHost, own.get()));
}

TEST_CASE("A network call the guard does not judge ends the run too, and is named", "[hermetic]") {
    const dish::net::WinsockInit winsock;
    const dish::net::ScopedSocket own;
    struct Row {
        void (*attempt)(SOCKET);
        const wchar_t* named;
    };
    for (const auto& [attempt, named] : std::initializer_list<Row>{
             {&sendsAnotherWay, L" WSASendTo "}, // imported by name
             {&looksUpAWideName, L" GetAddrInfoW "},
             {&looksUpAnAddress, L" getnameinfo "},
             {&asksDns, L" DnsQueryEx "},
             {&browsesTheNetwork, L" DnsServiceBrowse "},
             {&pings, L" IcmpSendEcho "},
             {&searchesForAProxy, L" WinHttpGetProxyForUrl "},
             {&asksForConnectEx, L" an extension function of Winsock "},
             {&asksForRegisteredIo, L" an extension function of Winsock "}}) {
        CHECK(endsTheRun(attempt, own.get()));
        const std::wstring said = lastRefusal();
        CAPTURE(said, std::wstring(named));
        CHECK(said.find(named) != std::wstring::npos);
    }
}

TEST_CASE("A library is watched, known to reach nobody, or not judged", "[hermetic]") {
    struct Row {
        const char* library;
        Library judgement;
    };
    for (const auto& [library, judgement] :
         std::initializer_list<Row>{{"WS2_32.dll", Library::Watched},
                                    {"dnsapi.dll", Library::Watched},
                                    {"KERNEL32.dll", Library::Harmless},
                                    {"POWRPROF.dll", Library::Harmless},
                                    {"Qt6Cored.dll", Library::Harmless},
                                    {"api-ms-win-crt-heap-l1-1-0.dll", Library::Harmless},
                                    // Ways to a host nothing here uses today.
                                    {"mswsock.dll", Library::Unjudged},
                                    {"WININET.dll", Library::Unjudged},
                                    {"urlmon.dll", Library::Unjudged},
                                    {"rasapi32.dll", Library::Unjudged},
                                    {"libcurl.dll", Library::Unjudged},
                                    {"", Library::Unjudged}}) {
        CAPTURE(library);
        CHECK(judgementOf(library) == judgement);
    }
}

TEST_CASE("Joining a multicast group ends the run, whichever way it is asked for", "[hermetic]") {
    const dish::net::WinsockInit winsock;
    const dish::net::ScopedSocket own;
    CHECK(endsTheRun(&sets<IPPROTO_IP, IP_ADD_MEMBERSHIP>, own.get()));
    CHECK(endsTheRun(&sets<IPPROTO_IP, IP_ADD_SOURCE_MEMBERSHIP>, own.get()));
    CHECK(endsTheRun(&sets<IPPROTO_IP, MCAST_JOIN_GROUP>, own.get()));
    CHECK(endsTheRun(&sets<IPPROTO_IP, MCAST_JOIN_SOURCE_GROUP>, own.get()));
    CHECK(endsTheRun(&sets<IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP>, own.get()));
    CHECK(endsTheRun(&sets<IPPROTO_IPV6, MCAST_JOIN_GROUP>, own.get()));
    CHECK(endsTheRun(&sets<IPPROTO_IPV6, MCAST_JOIN_SOURCE_GROUP>, own.get()));

    // The same number is another option on another level.
    STATIC_REQUIRE(TCP_FASTOPEN == IP_ADD_SOURCE_MEMBERSHIP);
    CHECK_FALSE(endsTheRun(&sets<IPPROTO_TCP, TCP_FASTOPEN>, own.get()));
}
