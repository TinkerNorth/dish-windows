// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/NvstreamDiscovery.h"

#include "core/Bits.h"
#include "source/connection/MdnsScan.h"

#include <ws2tcpip.h>

#include <QSet>

#include <cstring>

namespace dish::net {

namespace {

constexpr std::uint16_t kTypeA = 1;
constexpr std::uint16_t kTypePtr = 12;
constexpr std::uint16_t kTypeSrv = 33;
constexpr std::uint16_t kClassInQu = 0x8001;

// RFC 1035 4.1.4: a label byte with its top two bits set starts a two-byte pointer to an earlier
// name, whose offset is the low 14 bits of the pair.
bool isCompressionPointer(std::uint8_t b) { return (bits::u32(b) & 0xC0U) == 0xC0U; }

std::size_t compressionTarget(std::uint8_t b, std::uint8_t next) {
    return static_cast<std::size_t>(((bits::u32(b) & 0x3FU) << 8U) | bits::u32(next));
}

std::uint16_t read16(const std::uint8_t* p) { return bits::loadBe16(p); }

// The PTR query for `_nvstream._tcp.local.`.
std::vector<std::uint8_t> buildQuery() {
    std::vector<std::uint8_t> q;
    const std::uint8_t header[12] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    q.insert(q.end(), header, header + 12);
    for (const char* label : {"_nvstream", "_tcp", "local"}) {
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

namespace nvstream_detail {

std::size_t skipName(const std::uint8_t* p, std::size_t len, std::size_t off) {
    std::size_t consumed = 0;
    bool jumped = false;
    std::size_t guard = 0;
    while (off < len) {
        if (++guard > len) { return 0; }
        const std::uint8_t b = p[off];
        if (b == 0) {
            if (!jumped) { consumed += 1; }
            return consumed;
        }
        if (isCompressionPointer(b)) {
            if (off + 1 >= len) { return 0; }
            if (!jumped) { consumed += 2; }
            const std::size_t target = compressionTarget(b, p[off + 1]);
            if (target >= off) { return 0; }
            off = target;
            jumped = true;
            continue;
        }
        const std::size_t label = b + 1;
        if (off + label > len) { return 0; }
        if (!jumped) { consumed += label; }
        off += label;
    }
    return 0;
}

bool readName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out) {
    out.clear();
    std::size_t guard = 0;
    while (off < len) {
        if (++guard > len) { return false; }
        const std::uint8_t b = p[off];
        if (b == 0) { return true; }
        if (isCompressionPointer(b)) {
            if (off + 1 >= len) { return false; }
            const std::size_t target = compressionTarget(b, p[off + 1]);
            if (target >= off) { return false; }
            off = target;
            continue;
        }
        if (off + 1 + b > len) { return false; }
        if (!out.empty()) { out += '.'; }
        out.append(reinterpret_cast<const char*>(p + off + 1), b);
        off += b + 1;
    }
    return false;
}

// One pass over one mDNS answer, questions skipped then records read, with the cursor as the
// state; the three record kinds are read where the cursor stands, and a reader per kind would
// have to re-derive it.
std::optional<models::MoonlightHost> parseResponse(const std::uint8_t* p, std::size_t len) {
    if (len < 12) { return std::nullopt; }
    const std::uint16_t qd = read16(p + 4);
    const std::uint16_t an = read16(p + 6);
    const std::uint16_t ns = read16(p + 8);
    const std::uint16_t ar = read16(p + 10);
    const std::uint32_t totalRecords = static_cast<std::uint32_t>(an) +
                                       static_cast<std::uint32_t>(ns) +
                                       static_cast<std::uint32_t>(ar);
    std::size_t pos = 12;

    for (std::uint16_t i = 0; i < qd; ++i) {
        const std::size_t consumed = skipName(p, len, pos);
        if (consumed == 0) { return std::nullopt; }
        pos += consumed + 4;
        if (pos > len) { return std::nullopt; }
    }

    std::string ip;
    std::string instance;
    bool haveSrv = false;

    for (std::uint32_t i = 0U; i < totalRecords; ++i) {
        const std::size_t nameLen = skipName(p, len, pos);
        if (nameLen == 0) { return std::nullopt; }
        pos += nameLen;
        if (pos + 10 > len) { return std::nullopt; }
        const std::uint16_t type = read16(p + pos);
        const std::uint16_t rdlen = read16(p + pos + 8);
        const std::size_t rdata = pos + 10;
        if (rdata + rdlen > len) { return std::nullopt; }

        if (type == kTypeA && rdlen == 4) {
            char buf[INET_ADDRSTRLEN] = {};
            in_addr a{};
            std::memcpy(&a, p + rdata, 4);
            if (::inet_ntop(AF_INET, &a, buf, sizeof(buf)) != nullptr) { ip = buf; }
        } else if (type == kTypeSrv && rdlen >= 7) {
            haveSrv = true;
        } else if (type == kTypePtr && instance.empty()) {
            std::string n;
            if (readName(p, len, rdata, n)) { instance = n.substr(0, n.find('.')); }
        }
        pos = rdata + rdlen;
    }

    if (ip.empty() || !haveSrv) { return std::nullopt; }
    return nvstreamServiceToHost(QString::fromStdString(instance), QString::fromStdString(ip));
}

} // namespace nvstream_detail

std::optional<models::MoonlightHost> nvstreamServiceToHost(const QString& instanceName,
                                                           const QString& hostAddress) {
    if (hostAddress.isEmpty()) { return std::nullopt; }
    models::MoonlightHost h;
    h.name = instanceName.isEmpty() ? hostAddress : instanceName;
    h.ip = hostAddress;
    // The two Moonlight ports are fixed; everything else is learned at runtime.
    h.httpPort = models::kMoonlightHttpPort;
    h.httpsPort = models::kMoonlightHttpsPort;
    h.discovered = true;
    return h;
}

QList<models::MoonlightHost> NvstreamDiscovery::discover(int timeoutMs,
                                                         const std::atomic<bool>* cancelled) {
    QList<models::MoonlightHost> result;
    QSet<QString> seen;
    // Keyed on the address alone: a Moonlight host serves one session, whatever ports it names.
    mdnsScan(
        buildQuery(), timeoutMs,
        [&](const std::uint8_t* p, std::size_t n) {
            const auto host = nvstream_detail::parseResponse(p, n);
            if (!host) { return false; }
            if (seen.contains(host->ip)) { return false; }
            seen.insert(host->ip);
            result.append(*host);
            return true;
        },
        cancelled);
    return result;
}

} // namespace dish::net
