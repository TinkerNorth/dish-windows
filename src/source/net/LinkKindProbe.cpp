// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

#include "source/net/LinkKindProbe.h"

#include <QByteArray>

#include <cstring>

namespace dish::source::net {

QString probeLinkKindForTargetIp(const QString& targetIp) {
#ifdef _WIN32
    if (targetIp.isEmpty()) { return QStringLiteral("wifi"); }
    struct sockaddr_in destAddr{};
    destAddr.sin_family = AF_INET;
    const QByteArray ipUtf8 = targetIp.toUtf8();
    if (::inet_pton(AF_INET, ipUtf8.constData(), &destAddr.sin_addr) != 1) {
        return QStringLiteral("wifi");
    }
    const HMODULE mod = ::LoadLibraryExW(L"iphlpapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (mod == nullptr) { return QStringLiteral("wifi"); }

    using GetBestInterfaceExFn = DWORD(WINAPI*)(struct sockaddr*, PDWORD);
    using GetIfEntry2Fn = NETIO_STATUS(NETIOAPI_API_*)(PMIB_IF_ROW2);
    const auto getBestIf =
        reinterpret_cast<GetBestInterfaceExFn>(::GetProcAddress(mod, "GetBestInterfaceEx"));
    const auto getIfEntry2 = reinterpret_cast<GetIfEntry2Fn>(::GetProcAddress(mod, "GetIfEntry2"));

    QString link = QStringLiteral("wifi");
    if (getBestIf != nullptr && getIfEntry2 != nullptr) {
        DWORD bestIdx = 0U;
        if (getBestIf(reinterpret_cast<struct sockaddr*>(&destAddr), &bestIdx) == NO_ERROR &&
            bestIdx != 0U) {
            MIB_IF_ROW2 row;
            std::memset(&row, 0, sizeof(row));
            row.InterfaceIndex = bestIdx;
            if (getIfEntry2(&row) == NO_ERROR) {
                if (row.Type == IF_TYPE_ETHERNET_CSMACD) {
                    link = QStringLiteral("ethernet");
                } else if (row.Type == IF_TYPE_IEEE80211) {
                    link = QStringLiteral("wifi");
                }
            }
        }
    }
    ::FreeLibrary(mod);
    return link;
#else
    (void)targetIp;
    return QStringLiteral("wifi");
#endif
}

} // namespace dish::source::net
