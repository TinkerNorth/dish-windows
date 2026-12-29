// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared one-shot mDNS wire query builder and RFC 1035/6762 response parser
// used by Satellite (_satellite._udp), GameStream (_nvstream._tcp), and
// Punktfunk (_punktfunk._udp) discovery. Walks AN + NS + AR sections and
// correlates PTR -> SRV -> A by case-insensitive owner name.

#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::net {

struct MdnsResolvedService {
    std::string instance;
    std::string serviceName;
    std::string targetHost;
    QString ipv4;
    int srvPort = 0;
    bool hasSrv = false;
    bool hasTxt = false;
    QHash<QString, QByteArray> txt;
};

// Builds a unicast-response (QU) PTR query for the given DNS labels (e.g.
// {"_satellite", "_udp", "local"}).
std::vector<std::uint8_t> buildMdnsPtrQuery(std::initializer_list<const char*> labels);

// Bytes consumed at `off`, following 0xC0 backward compression pointers (a
// pointer counts as 2), or 0 on malformed/looping input.
std::size_t skipMdnsName(const std::uint8_t* p, std::size_t len, std::size_t off);

// Decodes a dot-separated DNS name (no trailing dot). False on malformed/looping input.
bool readMdnsName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out);

// Parses all Answer, Authority, and Additional records (AN + NS + AR) and
// correlates PTR -> SRV/TXT -> A by case-insensitive owner name. Returns
// std::nullopt if the packet header or any record is structurally malformed.
std::optional<std::vector<MdnsResolvedService>>
parseMdnsServices(const std::uint8_t* p, std::size_t len, std::string_view serviceSuffix = {});

} // namespace dish::net
