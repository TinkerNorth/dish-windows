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

namespace {

// Shared baseline schema for every PC detail page (Moonlight, paired/remembered
// Satellite, and discovered unpaired Satellite) so no PC page can silently omit
// fields like macAddress, canWake, or retrying (WIN-32).
QVariantMap basePcDetail(const QString& id, const QString& kind) {
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("label"), QString()},
        {QStringLiteral("ip"), QString()},
        {QStringLiteral("hostname"), QString()},
        {QStringLiteral("httpPort"), 0},
        {QStringLiteral("remembered"), false},
        {QStringLiteral("udpPort"), 0},
        {QStringLiteral("linkState"), QString()},
        {QStringLiteral("trust"), QString()},
        {QStringLiteral("pairing"), false},
        {QStringLiteral("chip"), QString()},
        {QStringLiteral("liveLink"), false},
        {QStringLiteral("latencyText"), QString()},
        {QStringLiteral("latencySamples"), 0},
        {QStringLiteral("maxControllers"), 0},
        {QStringLiteral("ownSlots"), 0},
        {QStringLiteral("otherSlots"), 0},
        {QStringLiteral("settledProtocol"), 0},
        {QStringLiteral("compat"), QStringLiteral("current")},
        {QStringLiteral("mouseControlStatus"), QStringLiteral("notSupported")},
        {QStringLiteral("pointerRefused"), false},
        {QStringLiteral("serverBusy"), false},
        {QStringLiteral("backendAvailable"), true},
        {QStringLiteral("lastCloseReason"), -1},
        {QStringLiteral("serverVersion"), QString()},
        {QStringLiteral("backendName"), QString()},
        {QStringLiteral("hostMic"), false},
        {QStringLiteral("hostSpeaker"), false},
        {QStringLiteral("hostHapticAudio"), false},
        {QStringLiteral("moonlightSessionState"), QString()},
        {QStringLiteral("moonlightTrust"), QString()},
        {QStringLiteral("moonlightAppName"), QString()},
        {QStringLiteral("moonlightRunningApp"), QString()},
        {QStringLiteral("moonlightRefusal"), QString()},
        {QStringLiteral("discovered"), false},
        {QStringLiteral("paired"), false},
        {QStringLiteral("retrying"), false},
        {QStringLiteral("boundControllers"), QVariantList{}},
        {QStringLiteral("vendorToken"), QStringLiteral("satellite")},
        {QStringLiteral("vendorDisplayName"), QStringLiteral("Dish Satellite")},
        {QStringLiteral("webUiUrl"), QString()},
        {QStringLiteral("macAddress"), QString()},
        {QStringLiteral("canWake"), false},
        {QStringLiteral("wakePhase"), QStringLiteral("idle")},
        {QStringLiteral("supportsOtpPairing"), false},
        {QStringLiteral("viewOnlyPermission"), false},
        {QStringLiteral("hostSleepAllowed"), false},
    };
}

} // namespace

QVariantMap buildMoonlightPcDetail(const MoonlightPcDetailInput& in) {
    QVariantMap m = basePcDetail(in.row.id, QStringLiteral("moonlight"));
    const bool isLive = isMoonlightRowLive(in.sessionToken, in.row);
    m[QStringLiteral("label")] = in.row.name.isEmpty() ? in.row.ip : in.row.name;
    m[QStringLiteral("ip")] = in.row.ip;
    m[QStringLiteral("httpPort")] =
        in.remembered.has_value() ? in.remembered->httpPort : models::kMoonlightHttpPort;
    m[QStringLiteral("remembered")] = in.remembered.has_value();
    m[QStringLiteral("udpPort")] = 47989;
    m[QStringLiteral("linkState")] = normalizedMoonlightLinkState(isLive, in.row);
    m[QStringLiteral("liveLink")] = isLive;
    m[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
    m[QStringLiteral("ownSlots")] = in.ownSlots;
    m[QStringLiteral("serverBusy")] = in.sessionToken == QLatin1String("busyOther");
    m[QStringLiteral("backendName")] = QStringLiteral("moonlight");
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
    m[QStringLiteral("wakePhase")] = in.wakePhase.isEmpty() ? QStringLiteral("idle") : in.wakePhase;
    m[QStringLiteral("supportsOtpPairing")] = in.row.supportsOtpPairing;
    m[QStringLiteral("viewOnlyPermission")] = in.row.viewOnlyPermission;
    return m;
}

QVariantMap buildSatellitePcDetail(const SatellitePcDetailInput& in) {
    const auto& r = in.row;
    const QString pcId = QString::fromStdString(r.id);
    QVariantMap m = basePcDetail(pcId, QStringLiteral("satellite"));
    const auto mouseSv = reducer::mouseControlStatusToken(r.mouseControlStatus);
    m[QStringLiteral("label")] = QString::fromStdString(r.label);
    m[QStringLiteral("ip")] = QString::fromStdString(r.ip);
    m[QStringLiteral("hostname")] = in.rememberedHostname;
    m[QStringLiteral("httpPort")] = in.rememberedHttpPort;
    m[QStringLiteral("remembered")] = in.isRemembered || r.remembered;
    m[QStringLiteral("udpPort")] = r.udpPort;
    m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
    m[QStringLiteral("trust")] = tokens::satelliteTrustToken(r.trust);
    m[QStringLiteral("pairing")] = in.pairing;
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
    m[QStringLiteral("discovered")] = r.discovered;
    m[QStringLiteral("paired")] = r.trust == reducer::SatelliteTrust::Paired;
    m[QStringLiteral("retrying")] = r.retrying;
    m[QStringLiteral("boundControllers")] = in.boundControllers;
    m[QStringLiteral("macAddress")] = in.macAddress;
    m[QStringLiteral("canWake")] = in.canWake;
    m[QStringLiteral("wakePhase")] = in.wakePhase.isEmpty() ? QStringLiteral("idle") : in.wakePhase;
    return m;
}

QVariantMap buildDiscoveredSatellitePcDetail(const QString& pcId,
                                             const models::DiscoveredServer& target,
                                             const QString& macAddress, bool canWake) {
    QVariantMap m = basePcDetail(pcId, QStringLiteral("satellite"));
    m[QStringLiteral("label")] = target.name.isEmpty() ? target.ip : target.name;
    m[QStringLiteral("ip")] = target.ip;
    m[QStringLiteral("hostname")] = target.hostname;
    m[QStringLiteral("httpPort")] = target.httpPort;
    m[QStringLiteral("udpPort")] = target.udpPort;
    m[QStringLiteral("linkState")] = QStringLiteral("found");
    m[QStringLiteral("trust")] = QStringLiteral("notPaired");
    m[QStringLiteral("chip")] = QStringLiteral("found");
    m[QStringLiteral("maxControllers")] = reducer::kDefaultSatelliteMaxControllers;
    m[QStringLiteral("discovered")] = true;
    m[QStringLiteral("macAddress")] = macAddress;
    m[QStringLiteral("canWake")] = canWake;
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
                    pc.value(QStringLiteral("retrying")).toBool() ||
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

QVariantList
buildDiscoveredServerRows(const QList<models::DiscoveredServer>& discovered,
                          const QSet<QString>& pairedRowIds,
                          const std::vector<composer::ConnectionRow>& rememberedUnpaired,
                          const QSet<QString>& pairingIds, const QSet<QString>& rememberedIds) {
    QVariantList out;
    QSet<QString> seen;
    for (const auto& s : reducer::serversVisibleInFound(discovered, pairedRowIds)) {
        const QString id = s.id();
        seen.insert(id);
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("ip")] = s.ip;
        m[QStringLiteral("udpPort")] = s.udpPort;
        m[QStringLiteral("pairPort")] = s.pairPort;
        m[QStringLiteral("httpPort")] = s.httpPort;
        m[QStringLiteral("machineId")] = s.machineId;
        m[QStringLiteral("source")] = discoverySourceLabel(s.source);
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Satellite));
        m[QStringLiteral("discovered")] = true;
        m[QStringLiteral("remembered")] = rememberedIds.contains(id);
        m[QStringLiteral("pairing")] = pairingIds.contains(id);
        out.append(m);
    }
    for (const auto& row : rememberedUnpaired) {
        if (!row.remembered || row.trust != reducer::SatelliteTrust::NotPaired) { continue; }
        const QString id = QString::fromStdString(row.id);
        if (pairedRowIds.contains(id) || seen.contains(id)) { continue; }
        seen.insert(id);
        QVariantMap m;
        m[QStringLiteral("name")] = QString::fromStdString(row.label);
        m[QStringLiteral("ip")] = QString::fromStdString(row.ip);
        m[QStringLiteral("udpPort")] = row.udpPort;
        m[QStringLiteral("pairPort")] = models::kDefaultPairPort;
        m[QStringLiteral("httpPort")] = models::kDefaultHttpPort;
        m[QStringLiteral("machineId")] = QString();
        m[QStringLiteral("source")] = QString();
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("tier")] = tokens::tierToken(row.tier);
        m[QStringLiteral("discovered")] = false;
        m[QStringLiteral("remembered")] = true;
        m[QStringLiteral("pairing")] =
            pairingIds.contains(id) || row.live == reducer::UiLinkState::Connecting;
        out.append(m);
    }
    return out;
}

} // namespace dish::qml
