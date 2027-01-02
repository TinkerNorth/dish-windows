// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ConnectionsViewModel.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "qml/AppSettingsMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/RenderTokens.h"

#include <QPointer>

#include <utility>

namespace dish::qml {

ConnectionsViewModel::ConnectionsViewModel(ConnectionsPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)), connectionModel_(this) {
    QObject::connect(&connectionModel_, &ConnectionListModel::nonLatencyChanged, this, [this] {
        if (ports_.onNonLatencyChanged) { ports_.onNonLatencyChanged(); }
    });

    if (ports_.connections != nullptr) {
        QObject::connect(ports_.connections, &composer::ConnectionCoordinator::connectionsChanged,
                         this, &ConnectionsViewModel::onConnectionsChanged);
        QObject::connect(ports_.connections,
                         &composer::ConnectionCoordinator::customConnectionChanged, this,
                         &ConnectionsViewModel::customConnectionChanged);
        QObject::connect(
            ports_.connections, &composer::ConnectionCoordinator::customConnectionFinished, this,
            [this](bool ok, const QString& transport, const QString& targetId,
                   const QString& targetLabel, bool needsPairing,
                   composer::CustomConnectionErrorKind errorKind,
                   const QString& transportErrorMessage) {
                QString err = transportErrorMessage;
                if (errorKind == composer::CustomConnectionErrorKind::InvalidAddress) {
                    err = tr("Enter an IP address or host name.");
                } else if (errorKind == composer::CustomConnectionErrorKind::UnreachableAll) {
                    err = tr("Could not reach Dish Satellite, Sunshine, Apollo, or Punktfunk at "
                             "that address.");
                }
                emit customConnectionFinished(ok, transport, targetId, targetLabel, needsPairing,
                                              err);
            });
    }

    if (ports_.wifi != nullptr) {
        QObject::connect(ports_.wifi, &net::WifiConnectionManager::discoveredChanged, this,
                         &ConnectionsViewModel::discoveredChanged);
        QObject::connect(ports_.wifi, &net::WifiConnectionManager::scanningChanged, this,
                         &ConnectionsViewModel::scanningChanged);
        QObject::connect(ports_.wifi, &net::WifiConnectionManager::reversePairingChanged, this,
                         &ConnectionsViewModel::reversePairingChanged);
        QObject::connect(ports_.wifi, &net::WifiConnectionManager::pairingInFlightChanged, this,
                         [this] {
                             emit discoveredChanged();
                             emit stateChanged();
                         });
    }

    if (ports_.moonlight != nullptr) {
        QObject::connect(ports_.moonlight, &net::MoonlightManager::hostsChanged, this, [this] {
            if (ports_.onMoonlightChanged) { ports_.onMoonlightChanged(false); }
            emit moonlightHostsChanged();
        });
        QObject::connect(ports_.moonlight, &net::MoonlightManager::routesChanged, this, [this] {
            if (ports_.onMoonlightChanged) { ports_.onMoonlightChanged(true); }
            emit moonlightHostsChanged();
        });
        QObject::connect(ports_.moonlight, &net::MoonlightManager::scanningChanged, this,
                         &ConnectionsViewModel::moonlightScanningChanged);
        QObject::connect(ports_.moonlight, &net::MoonlightManager::pairingFinished, this,
                         &ConnectionsViewModel::moonlightPairingFinished);
        QObject::connect(
            ports_.moonlight, &net::MoonlightManager::appListReady, this,
            [this](const QString& id, const QStringList& ids, const QStringList& titles) {
                if (ports_.onMoonlightAppListReady) {
                    ports_.onMoonlightAppListReady(id, ids, titles);
                }
                emit moonlightAppsChanged(id);
            });
    }

    if (ports_.powerBridge != nullptr) {
        QObject::connect(ports_.powerBridge, &composer::PowerLifecycleBridge::wakeStateChanged,
                         this, [this](const QString&) {
                             emit stateChanged();
                             emit moonlightHostsChanged();
                             if (ports_.onNonLatencyChanged) { ports_.onNonLatencyChanged(); }
                         });
        QObject::connect(
            ports_.powerBridge, &composer::PowerLifecycleBridge::wakeTimedOut, this,
            [this](const QString& pcId) {
                if (!ports_.postErrorMessage) { return; }
                const QVariantMap detail = pcDetail(pcId);
                const QString label = detail.value(QStringLiteral("label")).toString();
                const QString pcName = label.isEmpty() ? pcId : label;
                ports_.postErrorMessage(
                    tr("%1 didn't wake up. Check Wake-on-LAN in BIOS or Windows network settings.")
                        .arg(pcName));
            });
    }

    onConnectionsChanged();
}

void ConnectionsViewModel::onModelStateChanged(
    const QList<models::ConnectionSummary>& connections,
    const std::optional<models::DiscoveredServer>& pairingTarget) {
    int live = 0;
    int paired = 0;
    QString firstLabel;
    for (const auto& c : connections) {
        if (c.trust != reducer::SatelliteTrust::NotPaired) { ++paired; }
        if (c.live != models::LinkState::Connected) { continue; }
        ++live;
        if (firstLabel.isEmpty()) { firstLabel = c.label; }
    }
    onlineCount_ = live;
    connectionCount_ = paired;
    firstOnlineName_ = std::move(firstLabel);

    pairingActive_ = pairingTarget.has_value();
    pairingServerName_ = pairingActive_ ? pairingTarget->name : QString();
    pairingServerId_ = pairingActive_ ? pairingTarget->id() : QString();

    if (live > lastOnlineCount_) { emit pairingSucceeded(); }
    lastOnlineCount_ = live;
    emit stateChanged();
}

std::vector<composer::ConnectionRow> ConnectionsViewModel::listedRows() const {
    auto rows = ports_.connections->connections().value();
    std::erase_if(rows, [](const composer::ConnectionRow& row) {
        return row.trust == reducer::SatelliteTrust::NotPaired;
    });
    return rows;
}

QSet<QString> ConnectionsViewModel::pairedRowIds() const {
    QSet<QString> ids;
    for (const auto& row : listedRows()) { ids.insert(QString::fromStdString(row.id)); }
    return ids;
}

void ConnectionsViewModel::onConnectionsChanged() {
    if (ports_.connections == nullptr) { return; }
    const auto allRows = ports_.connections->connections().value();
    connectionModel_.setRows(listedRows());
    if (ports_.onSatelliteRowsUpdated) { ports_.onSatelliteRowsUpdated(allRows); }

    QSet<QString> pairedIds = pairedRowIds();
    std::vector<composer::ConnectionRow> unpaired;
    for (const auto& row : allRows) {
        if (row.trust == reducer::SatelliteTrust::NotPaired) { unpaired.push_back(row); }
    }
    if (pairedIds != pairedRowIds_ || unpaired != unpairedRows_) {
        pairedRowIds_ = std::move(pairedIds);
        unpairedRows_ = std::move(unpaired);
        emit discoveredChanged();
    }
}

int ConnectionsViewModel::foundCount() const {
    return static_cast<int>(discoveredServers().size());
}

QVariantList ConnectionsViewModel::discoveredServers() const {
    if (ports_.wifi == nullptr || ports_.connections == nullptr) { return {}; }
    const auto allRows = ports_.connections->connections().value();
    QSet<QString> pairingIds;
    QSet<QString> rememberedIds;
    std::vector<composer::ConnectionRow> rememberedUnpaired;
    for (const auto& row : allRows) {
        const QString id = QString::fromStdString(row.id);
        if (row.remembered) { rememberedIds.insert(id); }
        if (row.trust != reducer::SatelliteTrust::NotPaired) { continue; }
        if (ports_.wifi->isPairingInFlight(id) || row.live == reducer::UiLinkState::Connecting) {
            pairingIds.insert(id);
        }
        if (row.remembered) { rememberedUnpaired.push_back(row); }
    }
    const QString reverseId = ports_.wifi->reversePairingServerId();
    if (!reverseId.isEmpty() &&
        ports_.wifi->reversePairingPhase() == net::ReversePairingPhase::AwaitingApproval) {
        pairingIds.insert(reverseId);
    }
    return buildDiscoveredServerRows(ports_.wifi->discoveredServers(), pairedRowIds(),
                                     rememberedUnpaired, pairingIds, rememberedIds);
}

bool ConnectionsViewModel::isScanning() const {
    return ports_.wifi != nullptr && ports_.wifi->isScanning();
}

bool ConnectionsViewModel::discoveryActive() const {
    return ports_.isDiscoveryActive && ports_.isDiscoveryActive();
}

bool ConnectionsViewModel::moonlightScanning() const {
    return ports_.moonlight != nullptr && ports_.moonlight->isScanning();
}

QVariantList ConnectionsViewModel::moonlightHosts() const {
    return ports_.moonlight != nullptr ? buildMoonlightHostRows(ports_.moonlight->hostRows())
                                       : QVariantList{};
}

int ConnectionsViewModel::moonlightMaxControllers() const {
    return static_cast<int>(moonlight::kMaxPads);
}

bool ConnectionsViewModel::customConnectionBusy() const {
    return ports_.connections != nullptr && ports_.connections->customConnectionBusy();
}

QString ConnectionsViewModel::reversePairingPhase() const {
    return ports_.wifi != nullptr ? reversePairingPhaseToken(ports_.wifi->reversePairingPhase())
                                  : QStringLiteral("idle");
}

QString ConnectionsViewModel::reversePairingPin() const {
    return ports_.wifi != nullptr ? ports_.wifi->reversePairingPin() : QString();
}

QString ConnectionsViewModel::reversePairingServerName() const {
    return ports_.wifi != nullptr ? ports_.wifi->reversePairingServerName() : QString();
}

QString ConnectionsViewModel::reversePairingServerId() const {
    return ports_.wifi != nullptr ? ports_.wifi->reversePairingServerId() : QString();
}

int ConnectionsViewModel::reversePairingRemainingSec() const {
    return ports_.wifi != nullptr ? ports_.wifi->reversePairingRemainingSec() : 0;
}

int ConnectionsViewModel::reversePairingRetryAfterSec() const {
    return ports_.wifi != nullptr ? ports_.wifi->reversePairingRetryAfterSec() : 0;
}

void ConnectionsViewModel::startDiscovery() {
    if (ports_.wifi != nullptr) { ports_.wifi->startDiscovery(); }
}

void ConnectionsViewModel::setPriorityDiscoveryActive(bool active) {
    if (ports_.setPriorityDiscoveryActive) { ports_.setPriorityDiscoveryActive(active); }
}

void ConnectionsViewModel::rescanAll() {
    if (ports_.rescanAll) { ports_.rescanAll(); }
}

void ConnectionsViewModel::startMoonlightDiscovery() {
    if (ports_.moonlight != nullptr) { ports_.moonlight->startDiscovery(); }
}

void ConnectionsViewModel::pairMoonlightHost(const QString& id, const QString& pin) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->pairHost(id, pin); }
}

void ConnectionsViewModel::pairMoonlightHostWithOtp(const QString& id, const QString& otp,
                                                    const QString& passphrase) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->pairHostWithOtp(id, otp, passphrase); }
}

void ConnectionsViewModel::cancelMoonlightPairing(const QString& id) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->cancelPairing(id); }
}

void ConnectionsViewModel::connectMoonlightHost(const QString& id, const QString& appId) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->connectHost(id, appId); }
}

void ConnectionsViewModel::disconnectMoonlightHost(const QString& id) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->disconnectHost(id); }
}

void ConnectionsViewModel::forgetMoonlightHost(const QString& id) {
    if (ports_.onConnectionForgotten) { ports_.onConnectionForgotten(id); }
    if (ports_.moonlight != nullptr) { ports_.moonlight->forgetHost(id); }
}

void ConnectionsViewModel::refreshMoonlightApps(const QString& id) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->refreshApps(id); }
}

void ConnectionsViewModel::setMoonlightApp(const QString& id, const QString& appId,
                                           const QString& appName) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->setHostApp(id, appId, appName); }
}

bool ConnectionsViewModel::isMoonlightHost(const QString& connectionId) const {
    if (connectionId.isEmpty() || ports_.moonlight == nullptr) { return false; }
    for (const auto& row : ports_.moonlight->hostRows()) {
        if (row.id == connectionId) { return true; }
    }
    return false;
}

void ConnectionsViewModel::probeMoonlightHost(const QString& id) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->probeHost(id); }
}

QString ConnectionsViewModel::moonlightTrust(const QString& id) const {
    if (ports_.moonlight == nullptr) { return QStringLiteral("notPaired"); }
    return tokens::moonlightTrustToken(
        moonlight::trustFor(ports_.moonlight->sessionUiInputs(id, QString())));
}

QString ConnectionsViewModel::moonlightPairingPin() const { return net::generateMoonlightPin(); }

void ConnectionsViewModel::quitMoonlightApp(const QString& id) {
    if (ports_.moonlight != nullptr) { ports_.moonlight->cancelHostApp(id); }
}

void ConnectionsViewModel::forgetConnection(const QString& connectionId) {
    if (ports_.onConnectionForgotten) { ports_.onConnectionForgotten(connectionId); }
    if (ports_.connections != nullptr) { ports_.connections->forgetConnection(connectionId); }
}

void ConnectionsViewModel::reconnectConnection(const QString& connectionId) {
    if (ports_.connections != nullptr) { ports_.connections->reconnectConnection(connectionId); }
}

void ConnectionsViewModel::disconnectConnection(const QString& connectionId) {
    if (ports_.connections != nullptr) { ports_.connections->disconnectConnection(connectionId); }
}

void ConnectionsViewModel::pairByServerId(const QString& serverId, const QString& pin) {
    if (ports_.wifi == nullptr) { return; }
    if (const auto target = ports_.wifi->resolveServerTarget(serverId)) {
        ports_.wifi->pairWithPin(*target, pin);
    }
}

void ConnectionsViewModel::clearPairingTarget() {
    if (ports_.clearPairingTarget) { ports_.clearPairingTarget(); }
}

void ConnectionsViewModel::requestReversePairing(const QString& serverId) {
    if (ports_.wifi == nullptr) { return; }
    if (const auto target = ports_.wifi->resolveServerTarget(serverId)) {
        ports_.wifi->requestReversePairing(*target);
    }
}

void ConnectionsViewModel::cancelReversePairing() {
    if (ports_.wifi != nullptr) { ports_.wifi->cancelReversePairing(); }
}

void ConnectionsViewModel::abandonPairing(const QString& serverId) {
    if (ports_.wifi != nullptr) { ports_.wifi->abandonPairing(serverId); }
}

QString ConnectionsViewModel::macAddressForPc(const QString& pcId) const {
    return ports_.powerBridge != nullptr ? ports_.powerBridge->macAddressForPc(pcId) : QString();
}

bool ConnectionsViewModel::canWakePc(const QString& pcId) const {
    return ports_.powerBridge != nullptr && ports_.powerBridge->canWakePc(pcId);
}

QString ConnectionsViewModel::wakePhaseForPc(const QString& pcId) const {
    if (ports_.powerBridge == nullptr) { return QStringLiteral("idle"); }
    const auto tok = dish::net::wakePhaseToken(ports_.powerBridge->wakePhase(pcId));
    return QString::fromLatin1(tok.data(), static_cast<qsizetype>(tok.size()));
}

bool ConnectionsViewModel::wakePc(const QString& pcId) {
    return ports_.powerBridge != nullptr && ports_.powerBridge->wakePc(pcId);
}

void ConnectionsViewModel::cancelWakePc(const QString& pcId) {
    if (ports_.powerBridge != nullptr) { ports_.powerBridge->cancelWakePc(pcId); }
}

void ConnectionsViewModel::putPcToSleep(const QString& pcId) {
    if (ports_.powerBridge == nullptr) { return; }
    QPointer<ConnectionsViewModel> self(this);
    ports_.powerBridge->putPcToSleep(pcId, [self](bool ok) {
        if (self == nullptr || ok) { return; }
        if (self->ports_.postErrorMessage) {
            self->ports_.postErrorMessage(tr("Could not put the PC to sleep."));
        }
    });
}

QString ConnectionsViewModel::pcWebUiUrl(const QString& pcId) const {
    if (ports_.moonlight == nullptr) { return {}; }
    for (const auto& row : ports_.moonlight->hostRows()) {
        if (row.id == pcId && !row.ip.isEmpty()) {
            return QStringLiteral("https://%1:47990").arg(row.ip);
        }
    }
    return {};
}

QVariantMap ConnectionsViewModel::pcTelemetry(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    if (isMoonlightHost(pcId) && ports_.moonlight != nullptr) {
        for (const auto& row : ports_.moonlight->hostRows()) {
            if (row.id != pcId) { continue; }
            const QString session = ports_.moonlightSessionState
                                        ? ports_.moonlightSessionState(pcId, QString())
                                        : QStringLiteral("notPaired");
            return buildMoonlightPcTelemetry(row, session, ports_.moonlight->boundSlotCount(pcId),
                                             ports_.moonlight->serverAppVersion(pcId));
        }
        return {};
    }
    const auto* conn = ports_.wifi != nullptr ? ports_.wifi->get(pcId) : nullptr;
    return conn != nullptr ? buildSatellitePcTelemetry(*conn) : QVariantMap{};
}

QVariantMap ConnectionsViewModel::editConnectionAddress(const QString& pcId, const QString& address,
                                                        int udpPort) {
    QVariantMap out;
    if (pcId.isEmpty()) {
        out[QStringLiteral("ok")] = false;
        out[QStringLiteral("newId")] = QString();
        out[QStringLiteral("errorToken")] = QStringLiteral("notFound");
        return out;
    }
    if (isMoonlightHost(pcId) && ports_.moonlight != nullptr) {
        const QPointer<ConnectionsViewModel> self(this);
        auto onFinished = [self, pcId](const net::MoonlightManager::EditAddressResult& res) {
            if (self == nullptr) { return; }
            if (self->editAddressBusy_) {
                self->editAddressBusy_ = false;
                emit self->editAddressBusyChanged();
            }
            if (res.ok) {
                if (!res.newId.isEmpty() && res.newId != pcId &&
                    self->ports_.migrateAvSettingsPcId) {
                    self->ports_.migrateAvSettingsPcId(pcId, res.newId);
                }
                if (self->ports_.reattachMoonlightBindings) {
                    self->ports_.reattachMoonlightBindings();
                }
            }
            emit self->editAddressFinished(res.ok, pcId, res.newId, res.errorToken);
        };
        const auto res = ports_.moonlight->editHostAddress(pcId, address, std::move(onFinished));
        if (res.pending) {
            if (!editAddressBusy_) {
                editAddressBusy_ = true;
                emit editAddressBusyChanged();
            }
            out[QStringLiteral("ok")] = false;
            out[QStringLiteral("pending")] = true;
            out[QStringLiteral("newId")] = pcId;
            out[QStringLiteral("errorToken")] = QString();
            return out;
        }
        if (editAddressBusy_) {
            editAddressBusy_ = false;
            emit editAddressBusyChanged();
        }
        if (res.ok) {
            if (!res.newId.isEmpty() && res.newId != pcId && ports_.migrateAvSettingsPcId) {
                ports_.migrateAvSettingsPcId(pcId, res.newId);
            }
            if (ports_.reattachMoonlightBindings) { ports_.reattachMoonlightBindings(); }
        }
        out[QStringLiteral("ok")] = res.ok;
        out[QStringLiteral("pending")] = false;
        out[QStringLiteral("newId")] = res.newId;
        out[QStringLiteral("errorToken")] = res.errorToken;
        return out;
    }
    if (ports_.wifi == nullptr) {
        out[QStringLiteral("ok")] = false;
        out[QStringLiteral("newId")] = QString();
        out[QStringLiteral("errorToken")] = QStringLiteral("notFound");
        return out;
    }
    QStringList boundSlots;
    if (ports_.satelliteBindings) {
        const auto currentBindings = ports_.satelliteBindings();
        for (auto it = currentBindings.cbegin(); it != currentBindings.cend(); ++it) {
            if (it.value() == pcId) { boundSlots.append(it.key()); }
        }
    }
    const auto res = ports_.wifi->editRememberedAddress(pcId, address, udpPort);
    if (res.ok && !res.newId.isEmpty() && res.newId != pcId) {
        if (ports_.bindSatellite) {
            for (const QString& slotId : boundSlots) { ports_.bindSatellite(slotId, res.newId); }
        }
        if (ports_.migrateAvSettingsPcId) { ports_.migrateAvSettingsPcId(pcId, res.newId); }
    }
    out[QStringLiteral("ok")] = res.ok;
    out[QStringLiteral("pending")] = false;
    out[QStringLiteral("newId")] = res.newId;
    out[QStringLiteral("errorToken")] = res.errorToken;
    return out;
}

void ConnectionsViewModel::cancelEditConnectionAddress() {
    if (ports_.moonlight != nullptr) { ports_.moonlight->cancelEditHostAddress(); }
    if (editAddressBusy_) {
        editAddressBusy_ = false;
        emit editAddressBusyChanged();
    }
}

QVariantMap ConnectionsViewModel::pcDetail(const QString& pcId) const {
    return buildPcDetailFor(pcId, makeDetailContext());
}

QVariantList ConnectionsViewModel::unifiedPcCards() const {
    return buildUnifiedPcCardsFor(makeDetailContext());
}

PcDetailLookupContext ConnectionsViewModel::makeDetailContext() const {
    PcDetailLookupContext ctx;
    ctx.connections = ports_.connections;
    ctx.wifi = ports_.wifi;
    ctx.moonlight = ports_.moonlight;
    ctx.slotList = ports_.allSlots ? ports_.allSlots() : QList<models::ControllerSlot>{};
    ctx.moonlightSessionState = ports_.moonlightSessionState;
    ctx.moonlightTrust = [this](const QString& id) { return moonlightTrust(id); };
    ctx.moonlightRunningAppName = ports_.moonlightRunningAppName;
    ctx.moonlightRefusalMessage = ports_.moonlightRefusalMessage;
    ctx.hostBoundSlotCount = ports_.hostBoundSlotCount;
    ctx.webUiUrl = [this](const QString& id) { return pcWebUiUrl(id); };
    ctx.macAddress = [this](const QString& id) { return macAddressForPc(id); };
    ctx.canWake = [this](const QString& id) { return canWakePc(id); };
    ctx.wakePhase = [this](const QString& id) { return wakePhaseForPc(id); };
    return ctx;
}

QVariantMap ConnectionsViewModel::sessionHeaderSummary() const {
    const int streaming = ports_.streamingSlotCount ? ports_.streamingSlotCount() : 0;
    const bool moonLive = ports_.moonlight != nullptr && ports_.moonlight->hasActiveSession();
    const QString reach = ports_.keepAwakeReach ? ports_.keepAwakeReach() : QStringLiteral("off");
    return buildSessionHeaderSummary(unifiedPcCards(), streaming, moonLive, reach);
}

bool ConnectionsViewModel::addCustomConnectionAuto(const QString& address, const QString& name,
                                                   const QString& protocolOverride, int udpPort) {
    return ports_.connections != nullptr &&
           ports_.connections->addCustomConnectionAuto(address, name, protocolOverride, udpPort);
}

bool ConnectionsViewModel::addCustomConnection(const QString& transport, const QString& address,
                                               const QString& name, int udpPort) {
    return ports_.connections != nullptr &&
           ports_.connections->addCustomConnection(transport, address, name, udpPort);
}

bool ConnectionsViewModel::addManualSatellite(const QString& ip, const QString& name, int udpPort) {
    return addCustomConnection(QStringLiteral("satellite"), ip, name, udpPort);
}

void ConnectionsViewModel::cancelCustomConnection() {
    if (ports_.connections != nullptr) { ports_.connections->cancelCustomConnection(); }
}

QVariantList ConnectionsViewModel::savedConnectionCards(bool availableOnly) const {
    return buildSavedConnectionCardsFor(connectionModel_, ports_.moonlight,
                                        ports_.moonlightSessionState, availableOnly,
                                        [this](const QString& id) { return wakePhaseForPc(id); });
}

bool ConnectionsViewModel::submitPairRelay(const QString& host, const QString& code,
                                           const QString& name) {
    const QString trimmedHost = host.trimmed();
    const QString trimmedCode = code.trimmed();
    if (trimmedHost.isEmpty()) { return false; }
    if (!trimmedCode.isEmpty() && ports_.wifi != nullptr) {
        for (const auto& s : ports_.wifi->discoveredServers()) {
            if (s.ip == trimmedHost || s.id() == trimmedHost) {
                ports_.wifi->pairWithPin(s, trimmedCode);
                return true;
            }
        }
    }
    return addCustomConnectionAuto(trimmedHost, name, QStringLiteral("auto"));
}

QVariantList ConnectionsViewModel::pcContextMenuItems(bool paired, bool liveLink, bool connecting,
                                                      bool pairing, bool needsPairing,
                                                      bool serverBusy, bool isMoonlight,
                                                      bool canOpenDetail) const {
    return buildPcContextMenuItems(paired, liveLink, connecting, pairing, needsPairing, serverBusy,
                                   isMoonlight, canOpenDetail);
}

} // namespace dish::qml
