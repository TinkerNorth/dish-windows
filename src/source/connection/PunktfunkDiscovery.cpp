// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/PunktfunkDiscovery.h"

#include "source/connection/MdnsDiscovery.h"
#include "source/connection/MdnsPacket.h"
#include "source/connection/MdnsScan.h"

#include <QSet>

namespace dish::net {

namespace {

std::optional<models::MoonlightHost> serviceToPunktfunkHost(const MdnsResolvedService& svc) {
    if (svc.instance.empty() || svc.ipv4.isEmpty()) { return std::nullopt; }
    int httpPort = models::kMoonlightHttpPort;
    if (const auto gsPort = mdnsTxtInt(svc.txt, QStringLiteral("gs_port"));
        gsPort.has_value() && *gsPort > 0 && *gsPort <= 65535) {
        httpPort = *gsPort;
    }
    models::MoonlightHost host{};
    host.name = QString::fromStdString(svc.instance);
    host.ip = svc.ipv4;
    host.httpPort = httpPort;
    host.httpsPort = models::kMoonlightHttpsPort;
    host.discovered = true;
    host.vendorToken = QStringLiteral("punktfunk");
    host.macAddress = mdnsTxtString(svc.txt, QStringLiteral("mac")).value_or(QString());
    host.maxControllers = 16;
    return host;
}

} // namespace

namespace punktfunk_detail {

std::optional<models::MoonlightHost> parseResponse(const std::uint8_t* p, std::size_t len) {
    const auto services = parseMdnsServices(p, len, "_punktfunk._udp");
    if (!services.has_value()) { return std::nullopt; }
    for (const auto& svc : *services) {
        if (auto host = serviceToPunktfunkHost(svc)) { return host; }
    }
    return std::nullopt;
}

} // namespace punktfunk_detail

QList<models::MoonlightHost> PunktfunkDiscovery::discover(int timeoutMs,
                                                          const std::atomic<bool>* cancelled) {
    QList<models::MoonlightHost> found;
    QSet<QString> seenIps;
    mdnsScan(
        buildMdnsPtrQuery({"_punktfunk", "_udp", "local"}), timeoutMs,
        [&](const std::uint8_t* data, std::size_t len) {
            const auto services = parseMdnsServices(data, len, "_punktfunk._udp");
            if (!services.has_value()) { return false; }
            bool added = false;
            for (const auto& svc : *services) {
                const auto host = serviceToPunktfunkHost(svc);
                if (!host.has_value() || seenIps.contains(host->ip)) { continue; }
                seenIps.insert(host->ip);
                found.append(*host);
                added = true;
            }
            return added;
        },
        cancelled);
    return found;
}

} // namespace dish::net
