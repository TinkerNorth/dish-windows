// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ConnectionMaps.h"

#include "Models/CoreAdapters.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "composer/ConnectionCoordinator.h"
#include "core/moonlight/HostVendor.h"
#include "core/reducer/CardContextMenu.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostDeduplication.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/SlotOccupancy.h"
#include "qml/AppSettingsMaps.h"
#include "qml/ConnectionListModel.h"
#include "qml/DiagnosticsMaps.h"
#include "qml/HomeCards.h"
#include "qml/MultiStreamMaps.h"
#include "qml/RenderTokens.h"

#include <QSet>

#include <algorithm>

namespace dish::qml {

namespace {

reducer::UiLinkState toUiLinkState(models::LinkState s) {
    return static_cast<reducer::UiLinkState>(s);
}

} // namespace

QString dotColorToken(models::LinkState s) {
    switch (reducer::dotColorForState(toUiLinkState(s))) {
    case reducer::DotColor::Success:
        return QStringLiteral("success");
    case reducer::DotColor::Primary:
        return QStringLiteral("primary");
    case reducer::DotColor::Warning:
        return QStringLiteral("warning");
    case reducer::DotColor::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

QString glyphToken(models::LinkState s) {
    switch (reducer::glyphForConnection(reducer::ConnectionKind::Satellite, toUiLinkState(s))) {
    case reducer::ConnectionGlyph::SatelliteBase:
        return QStringLiteral("satelliteBase");
    case reducer::ConnectionGlyph::SatelliteConnected:
        return QStringLiteral("satelliteConnected");
    case reducer::ConnectionGlyph::SatelliteOff:
        return QStringLiteral("satelliteOff");
    }
    return {};
}

bool isMoonlightRowLive(const QString& sessionToken, const net::MoonlightHostRow& row) {
    return sessionToken == QLatin1String("live") || row.phaseToken == QLatin1String("streaming") ||
           row.phaseToken == QLatin1String("faltering");
}

QString normalizedMoonlightLinkState(bool isLive, const net::MoonlightHostRow& row) {
    if (isLive) { return QStringLiteral("connected"); }
    if (row.phaseToken == QLatin1String("launching")) { return QStringLiteral("connecting"); }
    return row.phaseToken;
}

QString moonlightHostLabel(const QList<net::MoonlightHostRow>& rows, const QString& hostId) {
    for (const auto& row : rows) {
        if (row.id == hostId) { return row.name.isEmpty() ? row.ip : row.name; }
    }
    return hostId;
}

QVariantMap buildMoonlightPcDetail(const MoonlightPcDetailInput& in) {
    QVariantMap m;
    const bool isLive = isMoonlightRowLive(in.sessionToken, in.row);
    const QString normalizedLinkState = normalizedMoonlightLinkState(isLive, in.row);
    m[QStringLiteral("id")] = in.row.id;
    m[QStringLiteral("kind")] = QStringLiteral("moonlight");
    m[QStringLiteral("label")] = in.row.name.isEmpty() ? in.row.ip : in.row.name;
    m[QStringLiteral("ip")] = in.row.ip;
    m[QStringLiteral("hostname")] = QString();
    m[QStringLiteral("httpPort")] =
        in.remembered.has_value() ? in.remembered->httpPort : models::kMoonlightHttpPort;
    m[QStringLiteral("remembered")] = in.remembered.has_value();
    m[QStringLiteral("udpPort")] = 47989;
    m[QStringLiteral("linkState")] = normalizedLinkState;
    m[QStringLiteral("liveLink")] = isLive;
    m[QStringLiteral("latencyText")] = QString();
    m[QStringLiteral("latencySamples")] = 0;
    m[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
    m[QStringLiteral("ownSlots")] = in.ownSlots;
    m[QStringLiteral("otherSlots")] = 0;
    m[QStringLiteral("settledProtocol")] = 0;
    m[QStringLiteral("compat")] = QStringLiteral("current");
    m[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
    m[QStringLiteral("pointerRefused")] = false;
    m[QStringLiteral("serverBusy")] = in.sessionToken == QLatin1String("busyOther");
    m[QStringLiteral("backendAvailable")] = true;
    m[QStringLiteral("lastCloseReason")] = -1;
    m[QStringLiteral("serverVersion")] = QString();
    m[QStringLiteral("backendName")] = QStringLiteral("moonlight");
    m[QStringLiteral("hostMic")] = false;
    m[QStringLiteral("hostSpeaker")] = false;
    m[QStringLiteral("hostHapticAudio")] = false;
    m[QStringLiteral("moonlightSessionState")] = in.sessionToken;
    m[QStringLiteral("moonlightTrust")] = in.trustToken;
    m[QStringLiteral("moonlightAppName")] = in.row.appName;
    m[QStringLiteral("moonlightRunningApp")] = in.runningAppName;
    m[QStringLiteral("moonlightRefusal")] = in.refusalMessage;
    m[QStringLiteral("discovered")] = in.row.discovered;
    m[QStringLiteral("paired")] = in.row.paired;
    m[QStringLiteral("boundControllers")] = in.boundControllers;
    const auto vendorEnum = dish::moonlight::parseVendorWireToken(in.row.vendorToken.toStdString());
    m[QStringLiteral("vendorToken")] =
        in.row.vendorToken.isEmpty() ? QStringLiteral("sunshine") : in.row.vendorToken;
    m[QStringLiteral("vendorDisplayName")] =
        QString::fromUtf8(dish::moonlight::vendorDisplayName(vendorEnum).data());
    m[QStringLiteral("webUiUrl")] = in.webUiUrl;
    m[QStringLiteral("macAddress")] = in.macAddress;
    m[QStringLiteral("canWake")] = in.canWake;
    m[QStringLiteral("supportsOtpPairing")] = in.row.supportsOtpPairing;
    m[QStringLiteral("viewOnlyPermission")] = in.row.viewOnlyPermission;
    m[QStringLiteral("hostSleepAllowed")] = false;
    return m;
}

QVariantMap buildSatellitePcDetail(const SatellitePcDetailInput& in) {
    QVariantMap m;
    const auto& r = in.row;
    const QString pcId = QString::fromStdString(r.id);
    const auto mouseSv = reducer::mouseControlStatusToken(r.mouseControlStatus);
    m[QStringLiteral("id")] = pcId;
    m[QStringLiteral("kind")] = QStringLiteral("satellite");
    m[QStringLiteral("label")] = QString::fromStdString(r.label);
    m[QStringLiteral("ip")] = QString::fromStdString(r.ip);
    m[QStringLiteral("hostname")] = in.rememberedHostname;
    m[QStringLiteral("httpPort")] = in.rememberedHttpPort;
    m[QStringLiteral("remembered")] = in.isRemembered;
    m[QStringLiteral("udpPort")] = r.udpPort;
    m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
    m[QStringLiteral("chip")] = tokens::chipToken(r.chip);
    m[QStringLiteral("liveLink")] = reducer::isLiveLink(r.live);
    m[QStringLiteral("latencyText")] =
        r.latencySamples > 0 ? QString::fromStdString(reducer::formatLatencyMs(r.latencyOneWayMs))
                             : QString();
    m[QStringLiteral("latencySamples")] = r.latencySamples;
    m[QStringLiteral("maxControllers")] = r.maxControllers;
    m[QStringLiteral("ownSlots")] = in.ownSlots;
    m[QStringLiteral("otherSlots")] = r.otherSlots;
    m[QStringLiteral("settledProtocol")] = r.settledProtocol;
    m[QStringLiteral("compat")] = tokens::compatToken(r.compat);
    m[QStringLiteral("mouseControlStatus")] =
        QString::fromUtf8(mouseSv.data(), static_cast<qsizetype>(mouseSv.size()));
    m[QStringLiteral("pointerRefused")] = r.pointerRefused;
    m[QStringLiteral("serverBusy")] = r.serverBusy;
    m[QStringLiteral("backendAvailable")] = r.backendAvailable;
    m[QStringLiteral("lastCloseReason")] = r.lastCloseReason;
    m[QStringLiteral("serverVersion")] = QString::fromStdString(r.serverVersion);
    m[QStringLiteral("backendName")] = QString::fromStdString(r.backendName);
    m[QStringLiteral("hostMic")] = in.hostMic;
    m[QStringLiteral("hostSpeaker")] = in.hostSpeaker;
    m[QStringLiteral("hostHapticAudio")] = in.hostHapticAudio;
    m[QStringLiteral("moonlightSessionState")] = QString();
    m[QStringLiteral("moonlightTrust")] = QString();
    m[QStringLiteral("moonlightAppName")] = QString();
    m[QStringLiteral("moonlightRunningApp")] = QString();
    m[QStringLiteral("moonlightRefusal")] = QString();
    m[QStringLiteral("discovered")] = true;
    m[QStringLiteral("paired")] = r.live != reducer::UiLinkState::Stale &&
                                  r.live != reducer::UiLinkState::Found && in.hasPersistedPairing;
    m[QStringLiteral("boundControllers")] = in.boundControllers;
    m[QStringLiteral("vendorToken")] = QStringLiteral("satellite");
    m[QStringLiteral("vendorDisplayName")] = QStringLiteral("Dish Satellite");
    m[QStringLiteral("webUiUrl")] = QString();
    m[QStringLiteral("macAddress")] = in.macAddress;
    m[QStringLiteral("canWake")] = in.canWake;
    m[QStringLiteral("supportsOtpPairing")] = false;
    m[QStringLiteral("viewOnlyPermission")] = false;
    m[QStringLiteral("hostSleepAllowed")] = false;
    return m;
}

QVariantMap buildDiscoveredSatellitePcDetail(const QString& pcId,
                                             const models::DiscoveredServer& target) {
    QVariantMap m;
    m[QStringLiteral("id")] = pcId;
    m[QStringLiteral("kind")] = QStringLiteral("satellite");
    m[QStringLiteral("label")] = target.name.isEmpty() ? target.ip : target.name;
    m[QStringLiteral("ip")] = target.ip;
    m[QStringLiteral("hostname")] = target.hostname;
    m[QStringLiteral("httpPort")] = target.httpPort;
    m[QStringLiteral("remembered")] = false;
    m[QStringLiteral("udpPort")] = target.udpPort;
    m[QStringLiteral("linkState")] = QStringLiteral("found");
    m[QStringLiteral("chip")] = QStringLiteral("found");
    m[QStringLiteral("liveLink")] = false;
    m[QStringLiteral("latencyText")] = QString();
    m[QStringLiteral("latencySamples")] = 0;
    m[QStringLiteral("maxControllers")] = reducer::kDefaultSatelliteMaxControllers;
    m[QStringLiteral("ownSlots")] = 0;
    m[QStringLiteral("otherSlots")] = 0;
    m[QStringLiteral("settledProtocol")] = 0;
    m[QStringLiteral("compat")] = QStringLiteral("current");
    m[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
    m[QStringLiteral("pointerRefused")] = false;
    m[QStringLiteral("serverBusy")] = false;
    m[QStringLiteral("backendAvailable")] = true;
    m[QStringLiteral("lastCloseReason")] = -1;
    m[QStringLiteral("serverVersion")] = QString();
    m[QStringLiteral("backendName")] = QString();
    m[QStringLiteral("hostMic")] = false;
    m[QStringLiteral("hostSpeaker")] = false;
    m[QStringLiteral("hostHapticAudio")] = false;
    m[QStringLiteral("moonlightSessionState")] = QString();
    m[QStringLiteral("moonlightTrust")] = QString();
    m[QStringLiteral("moonlightAppName")] = QString();
    m[QStringLiteral("moonlightRunningApp")] = QString();
    m[QStringLiteral("moonlightRefusal")] = QString();
    m[QStringLiteral("discovered")] = true;
    m[QStringLiteral("paired")] = false;
    m[QStringLiteral("boundControllers")] = QVariantList{};
    return m;
}

QVariantMap buildMoonlightPcTelemetry(const net::MoonlightHostRow& row, const QString& sessionToken,
                                      int boundSlots, const QString& appVersion) {
    QVariantMap out;
    const bool isLive = isMoonlightRowLive(sessionToken, row);
    out[QStringLiteral("id")] = row.id;
    out[QStringLiteral("kind")] = QStringLiteral("moonlight");
    out[QStringLiteral("live")] = isLive;
    out[QStringLiteral("phase")] = row.phaseToken;
    out[QStringLiteral("boundSlots")] = boundSlots;
    out[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
    out[QStringLiteral("appVersion")] = appVersion;
    return out;
}

QVariantMap buildSatellitePcTelemetry(const net::WifiConnection& conn) {
    QVariantMap out = hostDiagnosticsRow(hostSessionFactsOf(conn));
    out[QStringLiteral("kind")] = QStringLiteral("satellite");
    if (const auto& caps = conn.lastCapabilities()) {
        out[QStringLiteral("backendName")] = caps->backendId;
        out[QStringLiteral("serverVersion")] = caps->serverVersion;
    } else {
        out[QStringLiteral("backendName")] = QString();
        out[QStringLiteral("serverVersion")] = QString();
    }
    qulonglong wireSent = 0;
    qulonglong wireRecv = 0;
    if (const auto client = conn.client()) {
        const auto counts = client->wireCounts();
        for (const std::uint64_t n : counts.sent) { wireSent += static_cast<qulonglong>(n); }
        for (const std::uint64_t n : counts.received) { wireRecv += static_cast<qulonglong>(n); }
    }
    out[QStringLiteral("wireSent")] = wireSent;
    out[QStringLiteral("wireRecv")] = wireRecv;
    return out;
}

QVariantMap buildSessionHeaderSummary(const QVariantList& pcs, int streamingSlotCount,
                                      bool hasActiveMoonlightSession,
                                      const QString& keepAwakeReach) {
    int liveCount = 0;
    int pairedCount = 0;
    int connectingCount = 0;
    int warningCount = 0;
    int errorCount = 0;
    QString firstLiveLabel;
    QString firstPairedLabel;
    QVariantList liveEntries;
    for (const QVariant& v : pcs) {
        const QVariantMap pc = v.toMap();
        const QString state = pc.value(QStringLiteral("linkState")).toString();
        const bool isLive = pc.value(QStringLiteral("liveLink")).toBool();
        const bool isPaired = pc.value(QStringLiteral("paired")).toBool();
        const bool busy = pc.value(QStringLiteral("serverBusy")).toBool();
        const bool backendOk = pc.value(QStringLiteral("backendAvailable"), true).toBool();
        if (isPaired) {
            ++pairedCount;
            if (firstPairedLabel.isEmpty()) {
                firstPairedLabel = pc.value(QStringLiteral("label")).toString();
            }
        }
        if (isLive) {
            ++liveCount;
            if (firstLiveLabel.isEmpty()) {
                firstLiveLabel = pc.value(QStringLiteral("label")).toString();
            }
            if (state == QLatin1String("unstable") || !backendOk) { ++warningCount; }
            liveEntries.append(pc);
        } else if (state == QLatin1String("connecting")) {
            ++connectingCount;
            liveEntries.append(pc);
        } else if ((state == QLatin1String("stale") || busy ||
                    pc.value(QStringLiteral("moonlightSessionState")) ==
                        QStringLiteral("dropped")) &&
                   !pc.value(QStringLiteral("boundControllers")).toList().isEmpty()) {
            liveEntries.append(pc);
            ++errorCount;
        }
    }

    QString stateToken = QStringLiteral("idle");
    if (errorCount > 0) {
        stateToken = QStringLiteral("error");
    } else if (liveCount > 0 && warningCount > 0) {
        stateToken = QStringLiteral("warning");
    } else if (liveCount > 1) {
        stateToken = QStringLiteral("multiLive");
    } else if (liveCount == 1) {
        stateToken =
            streamingSlotCount > 0 ? QStringLiteral("streaming") : QStringLiteral("connectedIdle");
    } else if (connectingCount > 0) {
        stateToken = QStringLiteral("connecting");
    }

    QVariantMap out;
    out[QStringLiteral("stateToken")] = stateToken;
    out[QStringLiteral("liveCount")] = liveCount;
    out[QStringLiteral("pairedCount")] = pairedCount;
    out[QStringLiteral("totalCount")] = static_cast<int>(pcs.size());
    out[QStringLiteral("streamingCount")] = streamingSlotCount;
    out[QStringLiteral("hasActiveStream")] = streamingSlotCount > 0 || hasActiveMoonlightSession;
    out[QStringLiteral("activeLabel")] = firstLiveLabel;
    out[QStringLiteral("firstPairedLabel")] = firstPairedLabel;
    out[QStringLiteral("hasWarning")] = warningCount > 0;
    out[QStringLiteral("hasError")] = errorCount > 0;
    out[QStringLiteral("keepAwakeReach")] = keepAwakeReach;
    out[QStringLiteral("entries")] = liveEntries;
    return out;
}

namespace {

QString pcActionToken(reducer::PcContextAction action) {
    switch (action) {
    case reducer::PcContextAction::Open:
        return QStringLiteral("open");
    case reducer::PcContextAction::Connect:
        return QStringLiteral("connect");
    case reducer::PcContextAction::Disconnect:
        return QStringLiteral("disconnect");
    case reducer::PcContextAction::Cancel:
        return QStringLiteral("cancel");
    case reducer::PcContextAction::Retry:
        return QStringLiteral("retry");
    case reducer::PcContextAction::Pair:
        return QStringLiteral("pair");
    case reducer::PcContextAction::PairAgain:
        return QStringLiteral("pairAgain");
    case reducer::PcContextAction::Forget:
        return QStringLiteral("forget");
    }
    return {};
}

} // namespace

QVariantList buildPcContextMenuItems(bool paired, bool liveLink, bool connecting, bool pairing,
                                     bool needsPairing, bool serverBusy, bool isMoonlight,
                                     bool canOpenDetail) {
    reducer::PcMenuState st;
    st.paired = paired;
    st.liveLink = liveLink;
    st.connecting = connecting;
    st.pairing = pairing;
    st.needsPairing = needsPairing;
    st.serverBusy = serverBusy;
    st.isMoonlight = isMoonlight;
    st.canOpenDetail = canOpenDetail;
    const auto items = reducer::derivePcContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = pcActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList buildMoonlightHostRows(const QList<net::MoonlightHostRow>& rows) {
    QVariantList out;
    out.reserve(rows.size());
    for (const auto& row : rows) {
        QVariantMap m;
        m[QStringLiteral("id")] = row.id;
        m[QStringLiteral("name")] = row.name;
        m[QStringLiteral("ip")] = row.ip;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("phase")] = row.phaseToken;
        m[QStringLiteral("appName")] = row.appName;
        m[QStringLiteral("deviceType")] = row.deviceType;
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
        out.append(m);
    }
    return out;
}

QVariantList buildDiscoveredServerRows(const QList<models::DiscoveredServer>& discovered,
                                       const QSet<QString>& persistedRowIds) {
    QVariantList out;
    for (const auto& s : reducer::serversVisibleInFound(discovered, persistedRowIds)) {
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("ip")] = s.ip;
        m[QStringLiteral("udpPort")] = s.udpPort;
        m[QStringLiteral("pairPort")] = s.pairPort;
        m[QStringLiteral("httpPort")] = s.httpPort;
        m[QStringLiteral("machineId")] = s.machineId;
        m[QStringLiteral("source")] = discoverySourceLabel(s.source);
        m[QStringLiteral("id")] = s.id();
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Satellite));
        out.append(m);
    }
    return out;
}

QVariantMap buildPcDetailFor(const QString& pcId, const PcDetailLookupContext& ctx) {
    if (pcId.isEmpty()) { return {}; }
    if (ctx.moonlight != nullptr) {
        for (const auto& row : ctx.moonlight->hostRows()) {
            if (row.id != pcId) { continue; }
            MoonlightPcDetailInput in;
            in.row = row;
            in.sessionToken = ctx.moonlightSessionState ? ctx.moonlightSessionState(pcId, QString())
                                                        : QStringLiteral("notPaired");
            in.trustToken =
                ctx.moonlightTrust ? ctx.moonlightTrust(pcId) : QStringLiteral("notPaired");
            in.runningAppName =
                ctx.moonlightRunningAppName ? ctx.moonlightRunningAppName(pcId) : QString();
            in.refusalMessage =
                ctx.moonlightRefusalMessage ? ctx.moonlightRefusalMessage(pcId) : QString();
            in.ownSlots = ctx.moonlight->boundSlotCount(pcId);
            in.remembered = ctx.moonlight->rememberedHostInfo(pcId);
            for (const auto& s : ctx.slotList) {
                if (ctx.moonlight->boundHostFor(s.id) == pcId) {
                    QVariantMap b;
                    b[QStringLiteral("slotId")] = s.id;
                    b[QStringLiteral("name")] = s.name;
                    b[QStringLiteral("emulateName")] = s.emulateName;
                    b[QStringLiteral("usbDirect")] = s.usbDirect;
                    b[QStringLiteral("bluetooth")] = s.bluetooth;
                    in.boundControllers.append(b);
                }
            }
            in.webUiUrl = ctx.webUiUrl ? ctx.webUiUrl(row.id) : QString();
            in.macAddress = ctx.macAddress ? ctx.macAddress(row.id) : QString();
            in.canWake = ctx.canWake && ctx.canWake(row.id);
            return buildMoonlightPcDetail(in);
        }
    }
    if (ctx.connections != nullptr && ctx.wifi != nullptr) {
        for (const auto& r : ctx.connections->connections().value()) {
            if (QString::fromStdString(r.id) != pcId) { continue; }
            const auto* conn = ctx.wifi->get(pcId);
            SatellitePcDetailInput in;
            in.row = r;
            in.ownSlots = ctx.hostBoundSlotCount ? ctx.hostBoundSlotCount(pcId) : 0;
            for (const auto& s : ctx.slotList) {
                if (s.boundConnectionId.has_value() && *s.boundConnectionId == pcId) {
                    QVariantMap b;
                    b[QStringLiteral("slotId")] = s.id;
                    b[QStringLiteral("name")] = s.name;
                    b[QStringLiteral("emulateName")] = s.emulateName;
                    b[QStringLiteral("usbDirect")] = s.usbDirect;
                    b[QStringLiteral("bluetooth")] = s.bluetooth;
                    in.boundControllers.append(b);
                }
            }
            for (const auto& rem : ctx.wifi->remembered()) {
                if (rem.id == pcId) {
                    in.isRemembered = true;
                    in.rememberedHostname = rem.hostname;
                    in.rememberedHttpPort = rem.httpPort;
                    break;
                }
            }
            in.hostMic = conn != nullptr && conn->hostMicAvailable();
            in.hostSpeaker = conn != nullptr && conn->hostSpeakerAvailable();
            in.hostHapticAudio = conn != nullptr && conn->hostHapticAudioAvailable();
            in.hasPersistedPairing = ctx.wifi->hasPersistedPairing(pcId);
            in.macAddress = ctx.macAddress ? ctx.macAddress(pcId) : QString();
            in.canWake = ctx.canWake && ctx.canWake(pcId);
            return buildSatellitePcDetail(in);
        }
        if (const auto target = ctx.wifi->resolveServerTarget(pcId); target.has_value()) {
            return buildDiscoveredSatellitePcDetail(pcId, *target);
        }
    }
    return {};
}

QVariantList buildUnifiedPcCardsFor(const PcDetailLookupContext& ctx) {
    std::vector<reducer::DiscoveredEndpoint> raw;
    if (ctx.connections != nullptr && ctx.wifi != nullptr) {
        for (const auto& r : ctx.connections->connections().value()) {
            const QString id = QString::fromStdString(r.id);
            if (!ctx.wifi->hasPersistedPairing(id)) { continue; }
            reducer::DiscoveredEndpoint ep{};
            ep.id = r.id;
            ep.name = r.label;
            ep.ipv4 = r.ip;
            ep.macAddress = ctx.macAddress ? ctx.macAddress(id).toStdString() : std::string{};
            ep.protocol = net::HostProtocolKind::Satellite;
            ep.vendor = moonlight::HostVendor::Satellite;
            ep.paired = true;
            ep.online =
                (r.live != reducer::UiLinkState::Saved && r.live != reducer::UiLinkState::Stale);
            raw.push_back(std::move(ep));
        }
    }
    if (ctx.moonlight != nullptr) {
        for (const auto& mRow : ctx.moonlight->hostRows()) {
            reducer::DiscoveredEndpoint ep{};
            ep.id = mRow.id.toStdString();
            ep.name = mRow.name.toStdString();
            ep.ipv4 = mRow.ip.toStdString();
            ep.macAddress = ctx.macAddress ? ctx.macAddress(mRow.id).toStdString() : std::string{};
            ep.vendor = moonlight::parseVendorWireToken(mRow.vendorToken.toStdString());
            ep.protocol = ep.vendor == moonlight::HostVendor::Punktfunk
                              ? net::HostProtocolKind::Punktfunk
                              : net::HostProtocolKind::GameStream;
            ep.paired = mRow.paired;
            ep.online = mRow.discovered;
            raw.push_back(std::move(ep));
        }
    }
    const auto unified = reducer::deduplicateHosts(raw);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(unified.size()));
    for (const auto& card : unified) {
        QVariantMap detail = buildPcDetailFor(QString::fromStdString(card.primaryId), ctx);
        if (detail.isEmpty()) { continue; }
        detail[QStringLiteral("hasMultipleProtocols")] = card.hasMultipleProtocols();
        QStringList altIds;
        for (const auto& ep : card.endpoints) {
            if (ep.id != card.primaryId) { altIds.append(QString::fromStdString(ep.id)); }
        }
        detail[QStringLiteral("alternateHostIds")] = altIds;
        out.append(std::move(detail));
    }
    return out;
}

QVariantList buildSavedConnectionCardsFor(
    const ConnectionListModel& connectionModel, const net::WifiConnectionManager* wifi,
    const net::MoonlightManager* moonlight,
    const std::function<QString(const QString&, const QString&)>& moonlightSessionState,
    bool availableOnly) {
    QList<ConnectionCard> cards;
    const auto names = connectionModel.roleNames();
    for (int i = 0; i < connectionModel.count(); ++i) {
        const auto index = connectionModel.index(i);
        QVariantMap row;
        for (auto role = names.cbegin(); role != names.cend(); ++role) {
            row.insert(QString::fromLatin1(role.value()), connectionModel.data(index, role.key()));
        }
        const auto link = row.value(QStringLiteral("linkState")).toString();
        const auto id = row.value(QStringLiteral("connectionId")).toString();
        if (link == QLatin1String("found") || wifi == nullptr || !wifi->hasPersistedPairing(id)) {
            continue;
        }
        row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
        row[QStringLiteral("kind")] = QStringLiteral("satellite");
        cards.append({row, row.value(QStringLiteral("liveLink")).toBool(),
                      link == QLatin1String("ready"), row.value(QStringLiteral("ownSlots")).toInt(),
                      row.value(QStringLiteral("otherSlots")).toInt(),
                      row.value(QStringLiteral("maxControllers")).toInt(),
                      row.value(QStringLiteral("serverBusy")).toBool()});
    }
    if (moonlight != nullptr) {
        const auto bindings = moonlight->activeBindings();
        for (const auto& host : moonlight->hostRows()) {
            if (!host.paired) { continue; }
            const QString state = moonlightSessionState ? moonlightSessionState(host.id, QString())
                                                        : QStringLiteral("notPaired");
            const bool live = isMoonlightRowLive(state, host);
            const bool ready = host.discovered && state != QLatin1String("dropped");
            const bool busy =
                state == QLatin1String("busyOther") || state == QLatin1String("hostFull");
            const auto hostId = host.id.toStdString();
            const auto active =
                std::count_if(bindings.begin(), bindings.end(),
                              [&hostId](const auto& binding) { return binding.hostId == hostId; });
            QVariantMap row;
            row[QStringLiteral("connectionId")] = host.id;
            row[QStringLiteral("pcKey")] = QStringLiteral("moonlight:") + host.id;
            row[QStringLiteral("kind")] = QStringLiteral("moonlight");
            row[QStringLiteral("label")] = host.name.isEmpty() ? host.ip : host.name;
            row[QStringLiteral("ip")] = host.ip;
            row[QStringLiteral("liveLink")] = live;
            row[QStringLiteral("linkState")] = normalizedMoonlightLinkState(live, host);
            row[QStringLiteral("moonlightSessionState")] = state;
            row[QStringLiteral("ownSlots")] = moonlight->boundSlotCount(host.id);
            row[QStringLiteral("otherSlots")] = 0;
            row[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
            row[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
            row[QStringLiteral("serverBusy")] = busy;
            cards.append({row, live, ready, static_cast<int>(active), 0,
                          reducer::kMoonlightMaxControllers, busy});
        }
    }
    return connectionCards(std::move(cards), availableOnly);
}

} // namespace dish::qml
