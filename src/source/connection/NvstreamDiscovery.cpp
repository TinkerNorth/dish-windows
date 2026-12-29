// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/NvstreamDiscovery.h"

#include "source/connection/MdnsPacket.h"
#include "source/connection/MdnsScan.h"

#include <QSet>

namespace dish::net {

namespace nvstream_detail {

std::size_t skipName(const std::uint8_t* p, std::size_t len, std::size_t off) {
    return skipMdnsName(p, len, off);
}

bool readName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out) {
    return readMdnsName(p, len, off, out);
}

std::optional<models::MoonlightHost> parseResponse(const std::uint8_t* p, std::size_t len) {
    const auto services = parseMdnsServices(p, len);
    if (!services.has_value()) { return std::nullopt; }
    for (const auto& svc : *services) {
        if (!svc.hasSrv) { continue; }
        if (auto host = nvstreamServiceToHost(QString::fromStdString(svc.instance), svc.ipv4)) {
            return host;
        }
    }
    return std::nullopt;
}

} // namespace nvstream_detail

std::optional<models::MoonlightHost> nvstreamServiceToHost(const QString& instanceName,
                                                           const QString& hostAddress) {
    if (hostAddress.isEmpty()) { return std::nullopt; }
    models::MoonlightHost h;
    h.name = instanceName.isEmpty() ? hostAddress : instanceName;
    h.ip = hostAddress;
    h.httpPort = models::kMoonlightHttpPort;
    h.httpsPort = models::kMoonlightHttpsPort;
    h.discovered = true;
    return h;
}

QList<models::MoonlightHost> NvstreamDiscovery::discover(int timeoutMs,
                                                         const std::atomic<bool>* cancelled) {
    QList<models::MoonlightHost> result;
    QSet<QString> seen;
    mdnsScan(
        buildMdnsPtrQuery({"_nvstream", "_tcp", "local"}), timeoutMs,
        [&](const std::uint8_t* p, std::size_t n) {
            const auto services = parseMdnsServices(p, n);
            if (!services.has_value()) { return false; }
            bool added = false;
            for (const auto& svc : *services) {
                if (!svc.hasSrv) { continue; }
                const auto host =
                    nvstreamServiceToHost(QString::fromStdString(svc.instance), svc.ipv4);
                if (!host || seen.contains(host->ip)) { continue; }
                seen.insert(host->ip);
                result.append(*host);
                added = true;
            }
            return added;
        },
        cancelled);
    return result;
}

} // namespace dish::net
