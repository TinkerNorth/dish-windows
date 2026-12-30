// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticProcess.cpp, HermeticPads.cpp and HermeticNetwork.cpp from the inside: what the code
// under test saves or sends stays in this process, and no controller of this PC gets into it.

#include "InstalledCatalog.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "Network/ScopedSocket.h"
#include "Network/WinsockInit.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkProxyFactory>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QTcpSocket>
#include <QUdpSocket>

#include <SDL_hints.h>

#include <winsock2.h>
#include <ws2tcpip.h>

// Pulls windows.h, so it stays last: no Win32 macro may reach the Qt headers.
#include <windows.h>

#include <mswsock.h>
#include <shlobj.h>
#include <windns.h>
#include <winhttp.h>
#pragma comment(lib, "dnsapi.lib")
#pragma comment(lib, "winhttp.lib")

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

bool hasValue(HKEY user, const std::wstring& subkey, const wchar_t* name) {
    return ::RegGetValueW(user, subkey.c_str(), name, RRF_RT_ANY, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

// HermeticProcess.cpp leaves this mark in the hive it makes, and nowhere else.
bool inThePrivateHive() {
    return hasValue(HKEY_CURRENT_USER, L"Software\\DishTests", L"PrivateHive");
}

// Stands for a QSettings or a store at namespace scope in any test file: made before main, and
// gone after it.
struct StaticObject {
    const bool madeInThePrivateHive = inThePrivateHive();
    ~StaticObject() {
        if (inThePrivateHive()) { return; }
        std::fputs("a static object outlived the private hive\n", stderr);
        std::_Exit(EXIT_FAILURE);
    }
};
const StaticObject staticObject;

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

TEST_CASE("A static object in a test file never sees the person's registry", "[hermetic]") {
    CHECK(staticObject.madeInThePrivateHive); // its destructor checks the way out
}

TEST_CASE("What the code under test saves stays out of the person's registry", "[hermetic]") {
    REQUIRE(inThePrivateHive()); // without it the case ends before it writes anything

    HKEY person = nullptr; // the real hive, whatever HKEY_CURRENT_USER stands for here
    REQUIRE(::RegOpenCurrentUser(KEY_READ, &person) == ERROR_SUCCESS);
    for (const QString organization : {QStringLiteral("Dish"), QStringLiteral("TinkerNorth")}) {
        QSettings(organization, QStringLiteral("Dish")).setValue(QStringLiteral("probe"), 1);
        const std::wstring subkey = L"Software\\" + organization.toStdWString() + L"\\Dish";
        CHECK(hasValue(HKEY_CURRENT_USER, subkey, L"probe"));
        CHECK_FALSE(hasValue(person, subkey, L"probe"));
    }
    ::RegCloseKey(person);
}

TEST_CASE("The code under test looks for its files outside the person's profile", "[hermetic]") {
    PWSTR person = nullptr;
    REQUIRE(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &person) == S_OK);
    CHECK(qEnvironmentVariable("LOCALAPPDATA") != QString::fromWCharArray(person));
    ::CoTaskMemFree(person);
    CHECK(QStandardPaths::isTestModeEnabled());
}

TEST_CASE("No driver of SDL's looks for the controllers of this PC", "[hermetic]") {
    dish::test::ensureApp();
    dish::input::GamepadInputProcessor processor;
    dish::input::SDLGamepadBridge bridge(&processor);
    bridge.start();
    bridge.stop(); // by now its thread has set the hints Dish wants
    for (const char* driver :
         {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_WGI,
          SDL_HINT_XINPUT_ENABLED, SDL_HINT_DIRECTINPUT_ENABLED}) {
        CAPTURE(driver);
        CHECK(SDL_GetHintBoolean(driver, SDL_TRUE) == SDL_FALSE); // as the driver itself asks
    }
}

TEST_CASE("No test asks the network for a proxy", "[hermetic]") {
    // Qt would, at its first connection to another host: Windows then searches over DHCP and DNS.
    CHECK_FALSE(QNetworkProxyFactory::usesSystemConfiguration());
}

TEST_CASE("Another host never hears from a test and never answers it", "[hermetic]") {
    // Windows refuses all three by itself, so nothing leaves this PC with or without the guard.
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
}

TEST_CASE("Whatever is not a test's own listener ends the run", "[hermetic]") {
    const dish::net::WinsockInit winsock;
    const dish::net::ScopedSocket own;
    CHECK(endsTheRun(&sends, own.get()));
    CHECK(endsTheRun(&sendsAsEnetDoes, own.get()));
    CHECK(endsTheRun(&connects, own.get()));
    CHECK(endsTheRun(&looksUpAName, own.get()));
}

TEST_CASE("A network call the guard does not judge ends the run too", "[hermetic]") {
    const dish::net::WinsockInit winsock;
    const dish::net::ScopedSocket own;
    CHECK(endsTheRun(&sendsAnotherWay, own.get()));
    CHECK(endsTheRun(&asksForConnectEx, own.get()));
    CHECK(endsTheRun(&looksUpAWideName, own.get()));
    CHECK(endsTheRun(&looksUpAnAddress, own.get()));
    CHECK(endsTheRun(&asksDns, own.get()));
    CHECK(endsTheRun(&searchesForAProxy, own.get()));
}
