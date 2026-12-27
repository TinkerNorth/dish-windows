// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/PunktfunkDiscovery.h"

#include "core/Bits.h"
#include "source/connection/MdnsScan.h"
#include "source/connection/NvstreamDiscovery.h"

#include <QSet>

#include <charconv>
#include <cstring>
#include <string_view>
#include <vector>

namespace dish::net {

namespace {

constexpr std::uint16_t kTypeA = 1;
constexpr std::uint16_t kTypePtr = 12;
constexpr std::uint16_t kTypeTxt = 16;
constexpr std::uint16_t kTypeSrv = 33;
constexpr std::uint16_t kClassInQu = 0x8001;

std::vector<std::uint8_t> buildPunktfunkQuery() {
    std::vector<std::uint8_t> q;
    const std::uint8_t header[12] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    q.insert(q.end(), header, header + 12);
    for (const char* label : {"_punktfunk", "_udp", "local"}) {
        const auto n = static_cast<std::uint8_t>(std::strlen(label));
        q.push_back(n);
        q.insert(q.end(), label, label + n);
    }
    q.push_back(0);
    q.push_back(bits::byteOf(bits::u32(kTypePtr), 1U));
    q.push_back(bits::byteOf(bits::u32(kTypePtr), 0U));
    q.push_back(bits::byteOf(bits::u32(kClassInQu), 1U));
    q.push_back(bits::byteOf(bits::u32(kClassInQu), 0U));
    return q;
}

} // namespace

namespace punktfunk_detail {

std::optional<models::MoonlightHost> parseResponse(const std::uint8_t* p, std::size_t len) {
    if (p == nullptr || len < 12) { return std::nullopt; }
    const std::uint16_t qdCount = bits::loadBe16(p + 4);
    const std::uint16_t anCount = bits::loadBe16(p + 6);
    const std::uint16_t nsCount = bits::loadBe16(p + 8);
    const std::uint16_t arCount = bits::loadBe16(p + 10);
    const std::size_t totalRr = static_cast<std::size_t>(anCount) + nsCount + arCount;
    if (totalRr == 0U) { return std::nullopt; }

    std::size_t off = 12;
    for (std::uint16_t i = 0; i < qdCount; ++i) {
        const std::size_t skipped = nvstream_detail::skipName(p, len, off);
        if (skipped == 0 || off + skipped + 4 > len) { return std::nullopt; }
        off += skipped + 4;
    }

    std::string instance;
    std::string mac;
    std::string ip;
    int httpPort = models::kMoonlightHttpPort;

    for (std::size_t i = 0; i < totalRr && off < len; ++i) {
        std::string rrName;
        if (!nvstream_detail::readName(p, len, off, rrName)) { break; }
        const std::size_t skipped = nvstream_detail::skipName(p, len, off);
        if (skipped == 0 || off + skipped + 10 > len) { break; }
        off += skipped;
        const std::uint16_t rrType = bits::loadBe16(p + off);
        const std::uint16_t rdLen = bits::loadBe16(p + off + 8);
        off += 10;
        if (off + rdLen > len) { break; }

        if (rrType == kTypePtr && rrName.find("_punktfunk._udp") != std::string::npos) {
            std::string target;
            if (nvstream_detail::readName(p, len, off, target)) {
                const auto dot = target.find("._punktfunk._udp");
                instance = (dot != std::string::npos) ? target.substr(0, dot) : target;
            }
        } else if (rrType == kTypeSrv && rdLen >= 6 &&
                   rrName.find("_punktfunk._udp") != std::string::npos) {
            if (instance.empty()) {
                const auto dot = rrName.find("._punktfunk._udp");
                instance = (dot != std::string::npos) ? rrName.substr(0, dot) : rrName;
            }
        } else if (rrType == kTypeTxt && rrName.find("_punktfunk._udp") != std::string::npos) {
            std::size_t t = off;
            const std::size_t tEnd = off + rdLen;
            while (t < tEnd) {
                const std::size_t sLen = p[t++];
                if (t + sLen > tEnd) { break; }
                const std::string entry(reinterpret_cast<const char*>(p + t), sLen);
                t += sLen;
                if (entry.rfind("mac=", 0) == 0) {
                    mac = entry.substr(4);
                } else if (entry.rfind("gs_port=", 0) == 0) {
                    const std::string_view portSv = std::string_view(entry).substr(8U);
                    int parsed = 0;
                    const auto [end, ec] =
                        std::from_chars(portSv.data(), portSv.data() + portSv.size(), parsed);
                    if (ec == std::errc{} && end == portSv.data() + portSv.size() && parsed > 0 &&
                        parsed <= 65535) {
                        httpPort = parsed;
                    }
                }
            }
        } else if (rrType == kTypeA && rdLen == 4) {
            ip = std::to_string(p[off]) + "." + std::to_string(p[off + 1]) + "." +
                 std::to_string(p[off + 2]) + "." + std::to_string(p[off + 3]);
        }
        off += rdLen;
    }

    if (instance.empty() || ip.empty()) { return std::nullopt; }
    models::MoonlightHost host{};
    host.name = QString::fromStdString(instance);
    host.ip = QString::fromStdString(ip);
    host.httpPort = httpPort;
    host.httpsPort = models::kMoonlightHttpsPort;
    host.discovered = true;
    host.vendorToken = QStringLiteral("punktfunk");
    host.macAddress = QString::fromStdString(mac);
    host.maxControllers = 16;
    return host;
}

} // namespace punktfunk_detail

QList<models::MoonlightHost> PunktfunkDiscovery::discover(int timeoutMs,
                                                          const std::atomic<bool>* cancelled) {
    QList<models::MoonlightHost> found;
    QSet<QString> seenIps;
    const auto query = buildPunktfunkQuery();
    mdnsScan(
        query, timeoutMs,
        [&](const std::uint8_t* data, std::size_t len) {
            const auto host = punktfunk_detail::parseResponse(data, len);
            if (!host.has_value() || seenIps.contains(host->ip)) { return false; }
            seenIps.insert(host->ip);
            found.append(*host);
            return true;
        },
        cancelled);
    return found;
}

} // namespace dish::net
