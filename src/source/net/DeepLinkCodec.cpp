// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/DeepLinkCodec.h"

#include <QByteArray>
#include <QString>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <charconv>
#include <utility>
#include <vector>

namespace dish::net {

namespace {

std::string_view trimAscii(std::string_view sv) noexcept {
    const auto isWs = [](char c) noexcept {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!sv.empty() && isWs(sv.front())) { sv.remove_prefix(1U); }
    while (!sv.empty() && isWs(sv.back())) { sv.remove_suffix(1U); }
    return sv;
}

bool hasControlChars(std::string_view sv) noexcept {
    return std::any_of(sv.begin(), sv.end(), [](char ch) {
        const auto u = static_cast<unsigned char>(ch);
        return u < 0x20U || u == 0x7FU;
    });
}

std::optional<std::string> decodeComponent(const QByteArray& encoded, bool plusAsSpace) {
    QByteArray prepared = encoded;
    if (plusAsSpace) { prepared.replace('+', ' '); }
    const QByteArray decoded = QByteArray::fromPercentEncoding(prepared);
    const std::string_view view(decoded.constData(), static_cast<std::size_t>(decoded.size()));
    if (hasControlChars(view)) { return std::nullopt; }
    return std::string(view);
}

std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5U) { return std::nullopt; }
    int value = 0;
    const auto [end, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (ec != std::errc{} || end != sv.data() + sv.size() || value < 1 || value > 65535) {
        return std::nullopt;
    }
    return value;
}

std::string combineHostAndPort(std::string_view base, std::string_view port) {
    if (base.empty() || port.empty()) { return std::string(base); }
    if (base.front() == '[') {
        const std::size_t close = base.find(']');
        if (close == std::string_view::npos || close + 1U < base.size()) {
            return std::string(base);
        }
        return std::string(base) + ":" + std::string(port);
    }
    const std::size_t firstColon = base.find(':');
    if (firstColon == std::string_view::npos) {
        return std::string(base) + ":" + std::string(port);
    }
    if (firstColon != base.rfind(':')) {
        if (base.find("://") != std::string_view::npos) { return std::string(base); }
        return "[" + std::string(base) + "]:" + std::string(port);
    }
    return std::string(base);
}

std::string percentEncode(std::string_view text) {
    const QByteArray enc = QUrl::toPercentEncoding(
        QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())));
    return {enc.constData(), static_cast<std::size_t>(enc.size())};
}

} // namespace

std::optional<DishDeepLink> parseDishDeepLink(std::string_view raw) {
    const std::string_view trimmed = trimAscii(raw);
    if (trimmed.size() < 8U || trimmed.size() > kMaxDeepLinkLength || hasControlChars(trimmed)) {
        return std::nullopt;
    }
    const std::string_view scheme = trimmed.substr(0U, 7U);
    if (QString::fromLatin1(scheme.data(), static_cast<qsizetype>(scheme.size()))
            .compare(QLatin1String("dish://"), Qt::CaseInsensitive) != 0) {
        return std::nullopt;
    }

    // Reject authority userinfo ('@') and explicit ports (':') before QUrl normalizes empties.
    const std::string_view afterScheme = trimmed.substr(7U);
    const std::size_t authEnd = afterScheme.find_first_of("/?#");
    const std::string_view rawAuthority =
        authEnd == std::string_view::npos ? afterScheme : afterScheme.substr(0U, authEnd);
    if (rawAuthority.empty() || rawAuthority.find('@') != std::string_view::npos ||
        rawAuthority.find(':') != std::string_view::npos) {
        return std::nullopt;
    }

    const QUrl url = QUrl::fromEncoded(
        QByteArray(trimmed.data(), static_cast<qsizetype>(trimmed.size())), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("dish") || !url.userInfo().isEmpty() ||
        url.port() != -1) {
        return std::nullopt;
    }

    const std::string route = url.host().toLower().toStdString();
    if (route.empty()) { return std::nullopt; }

    QByteArray rawPath = url.path(QUrl::FullyEncoded).toUtf8();
    while (!rawPath.isEmpty() && rawPath.endsWith('/')) { rawPath.chop(1); }
    std::optional<std::string> pathId;
    if (!rawPath.isEmpty()) {
        if (!rawPath.startsWith('/')) { return std::nullopt; }
        rawPath.remove(0, 1);
        if (rawPath.isEmpty() || rawPath.contains('/')) { return std::nullopt; }
        pathId = decodeComponent(rawPath, /*plusAsSpace=*/false);
        if (!pathId.has_value() || !isSafeDeepLinkEntityId(*pathId)) { return std::nullopt; }
    }

    std::vector<std::pair<std::string, std::string>> params;
    const QUrlQuery query(url);
    for (const auto& [rawKey, rawVal] : query.queryItems(QUrl::FullyEncoded)) {
        const auto k = decodeComponent(rawKey.toUtf8(), /*plusAsSpace=*/true);
        const auto v = decodeComponent(rawVal.toUtf8(), /*plusAsSpace=*/true);
        if (!k.has_value() || !v.has_value()) { return std::nullopt; }
        params.emplace_back(QString::fromStdString(*k).toLower().toStdString(), *v);
    }

    const auto simple = [](DeepLinkTarget target) {
        DishDeepLink link;
        link.target = target;
        return link;
    };

    if (!pathId.has_value()) {
        if (route == "home") { return simple(DeepLinkTarget::Home); }
        if (route == "controllers") { return simple(DeepLinkTarget::Controllers); }
        if (route == "connections") { return simple(DeepLinkTarget::Connections); }
        if (route == "settings") { return simple(DeepLinkTarget::Settings); }
        if (route == "diagnostics") { return simple(DeepLinkTarget::Diagnostics); }
        if (route == "scan") { return simple(DeepLinkTarget::Scan); }
        if (route == "setup") {
            DishDeepLink link = simple(DeepLinkTarget::Setup);
            for (const auto& [k, v] : params) {
                if (k == "slot" && isSafeDeepLinkEntityId(v)) { link.id = v; }
            }
            return link;
        }
        if (route == "custom-connection") {
            DishDeepLink link = simple(DeepLinkTarget::CustomConnection);
            link.transport = "satellite";
            std::string host;
            std::string port;
            for (const auto& [k, v] : params) {
                if (k == "transport" || k == "protocol") {
                    const std::string lower = QString::fromStdString(v).toLower().toStdString();
                    if (lower == "moonlight" || lower == "satellite") { link.transport = lower; }
                } else if (k == "address" && v.size() <= kMaxDeepLinkFieldLength) {
                    link.address = v;
                } else if (k == "host" && v.size() <= kMaxDeepLinkFieldLength) {
                    host = v;
                } else if (k == "port") {
                    if (const auto p = parseStrictPort(v)) { port = std::to_string(*p); }
                } else if (k == "udp" || k == "udpport") {
                    if (const auto p = parseStrictPort(v)) { link.udpPort = *p; }
                } else if (k == "name" && v.size() <= kMaxDeepLinkFieldLength) {
                    link.name = v;
                }
            }
            if (link.transport != "satellite") { link.udpPort = 0; }
            if (link.address.empty() && !host.empty()) { link.address = std::move(host); }
            if (!link.address.empty() && !port.empty()) {
                std::string combined = combineHostAndPort(link.address, port);
                if (combined.size() <= kMaxDeepLinkFieldLength) {
                    link.address = std::move(combined);
                }
            }
            return link;
        }
        if (route == "pair-relay") {
            DishDeepLink link = simple(DeepLinkTarget::PairRelay);
            for (const auto& [k, v] : params) {
                if ((k == "pin" || k == "code") && v.size() <= kMaxDeepLinkFieldLength) {
                    link.code = v;
                } else if ((k == "host" || k == "address") && v.size() <= kMaxDeepLinkFieldLength) {
                    link.host = v;
                } else if ((k == "name" || k == "pc") && v.size() <= kMaxDeepLinkFieldLength) {
                    link.name = v;
                }
            }
            if (link.code.empty() && link.host.empty()) { return std::nullopt; }
            return link;
        }
        return std::nullopt;
    }

    if (route == "binding" || route == "bindings") {
        DishDeepLink link = simple(DeepLinkTarget::BindingDetail);
        link.id = std::move(*pathId);
        return link;
    }
    if (route == "controller" || route == "controllers") {
        DishDeepLink link = simple(DeepLinkTarget::ControllerDetail);
        link.id = std::move(*pathId);
        return link;
    }
    if (route == "pc" || route == "connections") {
        DishDeepLink link = simple(DeepLinkTarget::PcDetail);
        link.id = std::move(*pathId);
        return link;
    }
    return std::nullopt;
}

std::string formatDishDeepLink(const DishDeepLink& link) {
    const auto withQuery =
        [](std::string base,
           std::initializer_list<std::pair<std::string_view, std::string_view>> fields) {
            char sep = '?';
            for (const auto& [key, value] : fields) {
                if (value.empty()) { continue; }
                base.push_back(sep);
                sep = '&';
                base.append(key);
                base.push_back('=');
                base.append(percentEncode(value));
            }
            return base;
        };

    switch (link.target) {
    case DeepLinkTarget::Home:
        return "dish://home";
    case DeepLinkTarget::BindingDetail:
        return "dish://binding/" + percentEncode(link.id);
    case DeepLinkTarget::Controllers:
        return "dish://controllers";
    case DeepLinkTarget::ControllerDetail:
        return "dish://controller/" + percentEncode(link.id);
    case DeepLinkTarget::Connections:
        return "dish://connections";
    case DeepLinkTarget::PcDetail:
        return "dish://pc/" + percentEncode(link.id);
    case DeepLinkTarget::Settings:
        return "dish://settings";
    case DeepLinkTarget::Diagnostics:
        return "dish://diagnostics";
    case DeepLinkTarget::Setup:
        return link.id.empty() ? "dish://setup" : "dish://setup?slot=" + percentEncode(link.id);
    case DeepLinkTarget::Scan:
        return "dish://scan";
    case DeepLinkTarget::CustomConnection: {
        const std::string udp = (link.udpPort >= 1 && link.udpPort <= 65535 &&
                                 (link.transport.empty() || link.transport == "satellite"))
                                    ? std::to_string(link.udpPort)
                                    : std::string();
        return withQuery("dish://custom-connection", {{"transport", link.transport},
                                                      {"address", link.address},
                                                      {"name", link.name},
                                                      {"udp", udp}});
    }
    case DeepLinkTarget::PairRelay:
        return withQuery("dish://pair-relay",
                         {{"code", link.code}, {"host", link.host}, {"name", link.name}});
    }
    return "dish://home";
}

} // namespace dish::net
