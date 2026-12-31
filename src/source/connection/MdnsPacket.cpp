// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/MdnsPacket.h"

#include "core/Bits.h"

#include <QHostAddress>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace dish::net {

namespace {

constexpr std::uint16_t kTypeA = 1;
constexpr std::uint16_t kTypePtr = 12;
constexpr std::uint16_t kTypeTxt = 16;
constexpr std::uint16_t kTypeSrv = 33;
constexpr std::uint16_t kClassInQu = 0x8001;

// RFC 6762 section 3: labels and their length bytes, the terminating zero not counted.
constexpr std::size_t kMaxNameBytes = 255;

bool isCompressionPointer(std::uint8_t b) { return (bits::u32(b) & 0xC0U) == 0xC0U; }

// RFC 1035 4.1.4 gives the top bits 01 and 10 no meaning: neither a label nor a pointer.
bool isReservedLength(std::uint8_t b) {
    const std::uint32_t topBits = bits::u32(b) & 0xC0U;
    return topBits == 0x40U || topBits == 0x80U;
}

std::size_t compressionTarget(std::uint8_t b, std::uint8_t next) {
    return static_cast<std::size_t>(((bits::u32(b) & 0x3FU) << 8U) | bits::u32(next));
}

std::string asciiLower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && asciiLower(a) == asciiLower(b);
}

bool containsIgnoreCase(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) { return true; }
    return asciiLower(haystack).find(asciiLower(needle)) != std::string::npos;
}

std::string instancePrefix(std::string_view fullName, std::string_view suffix) {
    if (!suffix.empty()) {
        const std::string lowerName = asciiLower(fullName);
        const std::string lowerDotSuffix = "." + asciiLower(suffix);
        if (const std::size_t pos = lowerName.find(lowerDotSuffix); pos != std::string::npos) {
            return std::string(fullName.substr(0U, pos));
        }
    }
    const std::size_t dot = fullName.find('.');
    return std::string(dot == std::string_view::npos ? fullName : fullName.substr(0U, dot));
}

std::string firstLabelLower(std::string_view name) {
    const std::size_t dot = name.find('.');
    return asciiLower(dot == std::string_view::npos ? name : name.substr(0U, dot));
}

struct PtrRecord {
    std::string owner;
    std::string target;
};
struct SrvRecord {
    std::string owner;
    int port = 0;
    std::string target;
};
struct TxtRecord {
    std::string owner;
    QHash<QString, QByteArray> kvs;
};
struct ARecord {
    std::string owner;
    QString ipv4;
};

} // namespace

std::vector<std::uint8_t> buildMdnsPtrQuery(std::initializer_list<const char*> labels) {
    std::vector<std::uint8_t> q{0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}; // qdcount = 1
    for (const char* label : labels) {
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

std::size_t skipMdnsName(const std::uint8_t* p, std::size_t len, std::size_t off) {
    std::size_t consumed = 0;
    std::size_t nameBytes = 0;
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
        if (isReservedLength(b)) { return 0; }
        const std::size_t label = static_cast<std::size_t>(b) + 1U;
        nameBytes += label;
        if (nameBytes > kMaxNameBytes || off + label > len) { return 0; }
        if (!jumped) { consumed += label; }
        off += label;
    }
    return 0;
}

bool readMdnsName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out) {
    out.clear();
    std::size_t nameBytes = 0;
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
        if (isReservedLength(b)) { return false; }
        const std::size_t label = static_cast<std::size_t>(b) + 1U;
        nameBytes += label;
        if (nameBytes > kMaxNameBytes || off + label > len) { return false; }
        if (!out.empty()) { out += '.'; }
        out.append(reinterpret_cast<const char*>(p + off + 1U), b);
        off += label;
    }
    return false;
}

std::optional<std::vector<MdnsResolvedService>>
parseMdnsServices(const std::uint8_t* p, std::size_t len, std::string_view serviceSuffix) {
    if (p == nullptr || len < 12U) { return std::nullopt; }
    const std::uint16_t qd = bits::loadBe16(p + 4);
    const std::uint32_t totalRr = static_cast<std::uint32_t>(bits::loadBe16(p + 6)) +
                                  static_cast<std::uint32_t>(bits::loadBe16(p + 8)) +
                                  static_cast<std::uint32_t>(bits::loadBe16(p + 10));

    std::size_t pos = 12U;
    for (std::uint16_t i = 0; i < qd; ++i) {
        const std::size_t skipped = skipMdnsName(p, len, pos);
        if (skipped == 0 || pos + skipped + 4U > len) { return std::nullopt; }
        pos += skipped + 4U;
    }

    std::vector<PtrRecord> ptrs;
    std::vector<SrvRecord> srvs;
    std::vector<TxtRecord> txts;
    std::vector<ARecord> aRecords;

    for (std::uint32_t i = 0U; i < totalRr; ++i) {
        std::string owner;
        if (!readMdnsName(p, len, pos, owner)) { return std::nullopt; }
        const std::size_t nameLen = skipMdnsName(p, len, pos);
        if (nameLen == 0 || pos + nameLen + 10U > len) { return std::nullopt; }
        pos += nameLen;
        const std::uint16_t type = bits::loadBe16(p + pos);
        const std::uint16_t rdlen = bits::loadBe16(p + pos + 8);
        const std::size_t rdata = pos + 10U;
        if (rdata + rdlen > len) { return std::nullopt; }

        if (type == kTypePtr) {
            std::string target;
            if (readMdnsName(p, len, rdata, target)) {
                ptrs.push_back(PtrRecord{std::move(owner), std::move(target)});
            }
        } else if (type == kTypeSrv && rdlen >= 7U) {
            std::string target;
            if (readMdnsName(p, len, rdata + 6U, target)) {
                srvs.push_back(
                    SrvRecord{std::move(owner), bits::loadBe16(p + rdata + 4U), std::move(target)});
            }
        } else if (type == kTypeTxt) {
            TxtRecord rec{std::move(owner), {}};
            std::size_t t = rdata;
            const std::size_t end = rdata + rdlen;
            while (t < end) {
                const std::uint8_t slen = p[t];
                if (t + 1U + slen > end) { break; }
                const std::string_view entry(reinterpret_cast<const char*>(p + t + 1U), slen);
                if (const std::size_t eq = entry.find('='); eq != std::string_view::npos) {
                    const std::string_view k = entry.substr(0U, eq);
                    const std::string_view v = entry.substr(eq + 1U);
                    rec.kvs.insert(QString::fromUtf8(k.data(), static_cast<qsizetype>(k.size())),
                                   QByteArray(v.data(), static_cast<qsizetype>(v.size())));
                }
                t += 1U + slen;
            }
            txts.push_back(std::move(rec));
        } else if (type == kTypeA && rdlen == 4U) {
            aRecords.push_back(
                ARecord{std::move(owner), QHostAddress(bits::loadBe32(p + rdata)).toString()});
        }
        pos = rdata + rdlen;
    }

    struct Candidate {
        std::string serviceName;
        std::string instance;
    };
    std::vector<Candidate> candidates;
    const auto addCandidate = [&](const std::string& svcName, const std::string& inst) {
        for (auto& existing : candidates) {
            if (equalsIgnoreCase(existing.serviceName, svcName)) {
                if (existing.instance.empty() && !inst.empty()) { existing.instance = inst; }
                return;
            }
        }
        candidates.push_back(Candidate{svcName, inst});
    };

    for (const auto& ptr : ptrs) {
        if (containsIgnoreCase(ptr.owner, serviceSuffix) ||
            containsIgnoreCase(ptr.target, serviceSuffix)) {
            addCandidate(ptr.target, instancePrefix(ptr.target, serviceSuffix));
        }
    }
    for (const auto& srv : srvs) {
        if (containsIgnoreCase(srv.owner, serviceSuffix)) {
            addCandidate(srv.owner, serviceSuffix.empty()
                                        ? std::string()
                                        : instancePrefix(srv.owner, serviceSuffix));
        }
    }
    for (const auto& txt : txts) {
        if (containsIgnoreCase(txt.owner, serviceSuffix)) {
            addCandidate(txt.owner, serviceSuffix.empty()
                                        ? std::string()
                                        : instancePrefix(txt.owner, serviceSuffix));
        }
    }

    std::vector<MdnsResolvedService> resolved;
    for (const auto& cand : candidates) {
        MdnsResolvedService svc;
        svc.serviceName = cand.serviceName;
        svc.instance = cand.instance;
        for (const auto& srv : srvs) {
            if (equalsIgnoreCase(srv.owner, cand.serviceName)) {
                svc.hasSrv = true;
                svc.srvPort = srv.port;
                svc.targetHost = srv.target;
                break;
            }
        }
        for (const auto& txt : txts) {
            if (equalsIgnoreCase(txt.owner, cand.serviceName)) {
                svc.hasTxt = true;
                for (auto it = txt.kvs.constBegin(); it != txt.kvs.constEnd(); ++it) {
                    svc.txt.insert(it.key(), it.value());
                }
            }
        }
        if (svc.hasSrv) {
            for (const auto& a : aRecords) {
                if (equalsIgnoreCase(a.owner, svc.targetHost)) {
                    svc.ipv4 = a.ipv4;
                    break;
                }
            }
        } else {
            const std::string wantLabel = firstLabelLower(cand.serviceName);
            for (const auto& a : aRecords) {
                if (!wantLabel.empty() && firstLabelLower(a.owner) == wantLabel) {
                    svc.ipv4 = a.ipv4;
                    break;
                }
            }
            if (svc.ipv4.isEmpty() && aRecords.size() == 1U) { svc.ipv4 = aRecords.front().ipv4; }
        }
        if (!svc.ipv4.isEmpty()) { resolved.push_back(std::move(svc)); }
    }
    return resolved;
}

} // namespace dish::net
