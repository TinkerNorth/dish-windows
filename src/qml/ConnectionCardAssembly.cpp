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
#include "qml/UserNoticeCopy.h"

#include <QSet>

#include <algorithm>

namespace dish::qml {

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
                    b[QStringLiteral("name")] = slotDisplayName(s);
                    b[QStringLiteral("emulateName")] = s.emulateName;
                    b[QStringLiteral("usbDirect")] = s.usbDirect;
                    b[QStringLiteral("bluetooth")] = s.bluetooth;
                    in.boundControllers.append(b);
                }
            }
            in.webUiUrl = ctx.webUiUrl ? ctx.webUiUrl(row.id) : QString();
            in.macAddress = ctx.macAddress ? ctx.macAddress(row.id) : QString();
            in.canWake = ctx.canWake && ctx.canWake(row.id);
            in.wakePhase = ctx.wakePhase ? ctx.wakePhase(row.id) : QStringLiteral("idle");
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
                    b[QStringLiteral("name")] = slotDisplayName(s);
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
            in.pairing = ctx.wifi->isPairingInFlight(pcId);
            in.macAddress = ctx.macAddress ? ctx.macAddress(pcId) : QString();
            in.canWake = ctx.canWake && ctx.canWake(pcId);
            in.wakePhase = ctx.wakePhase ? ctx.wakePhase(pcId) : QStringLiteral("idle");
            return buildSatellitePcDetail(in);
        }
        if (const auto target = ctx.wifi->resolveServerTarget(pcId); target.has_value()) {
            return buildDiscoveredSatellitePcDetail(
                pcId, *target, ctx.macAddress ? ctx.macAddress(pcId) : QString(),
                ctx.canWake && ctx.canWake(pcId));
        }
    }
    return {};
}

QVariantList buildUnifiedPcCardsFor(const PcDetailLookupContext& ctx) {
    std::vector<reducer::DiscoveredEndpoint> raw;
    if (ctx.connections != nullptr && ctx.wifi != nullptr) {
        for (const auto& r : ctx.connections->connections().value()) {
            if (r.trust == reducer::SatelliteTrust::NotPaired) { continue; }
            const QString id = QString::fromStdString(r.id);
            reducer::DiscoveredEndpoint ep{};
            ep.id = r.id;
            ep.name = r.label;
            ep.ipv4 = r.ip;
            ep.macAddress = ctx.macAddress ? ctx.macAddress(id).toStdString() : std::string{};
            ep.protocol = net::HostProtocolKind::Satellite;
            ep.vendor = moonlight::HostVendor::Satellite;
            ep.paired = r.trust == reducer::SatelliteTrust::Paired;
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
            ep.online = mRow.discovered || mRow.probeAnswered;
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
    const ConnectionListModel& connectionModel, const net::MoonlightManager* moonlight,
    const std::function<QString(const QString&, const QString&)>& moonlightSessionState,
    bool availableOnly, const std::function<QString(const QString&)>& wakePhaseForPc) {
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
        if (row.value(QStringLiteral("trust")).toString() == QLatin1String("notPaired")) {
            continue;
        }
        row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
        row[QStringLiteral("kind")] = QStringLiteral("satellite");
        row[QStringLiteral("wakePhase")] =
            wakePhaseForPc ? wakePhaseForPc(id) : QStringLiteral("idle");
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
            const bool ready =
                (host.discovered || host.probeAnswered) && state != QLatin1String("dropped");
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
            row[QStringLiteral("wakePhase")] =
                wakePhaseForPc ? wakePhaseForPc(host.id) : QStringLiteral("idle");
            cards.append({row, live, ready, static_cast<int>(active), 0,
                          reducer::kMoonlightMaxControllers, busy});
        }
    }
    return connectionCards(std::move(cards), availableOnly);
}

} // namespace dish::qml
