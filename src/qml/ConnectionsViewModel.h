// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.connections`) for Satellite & Moonlight discovery,
// pairing (forward, reverse, OTP, relay), custom connections, PC cards/details,
// Wake-on-LAN / remote sleep, and session header summaries.

#pragma once

#include "Models/Models.h"
#include "Network/MoonlightManager.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/ReversePairing.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionMaps.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

namespace dish::composer {
class ConnectionCoordinator;
class PowerLifecycleBridge;
} // namespace dish::composer

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::qml {

struct ConnectionsPorts {
    composer::ConnectionCoordinator* connections = nullptr;
    net::WifiConnectionManager* wifi = nullptr;
    net::MoonlightManager* moonlight = nullptr;
    composer::PowerLifecycleBridge* powerBridge = nullptr;
    std::function<bool()> isDiscoveryActive;
    std::function<void(bool)> setPriorityDiscoveryActive;
    std::function<void()> rescanAll;
    std::function<void()> clearPairingTarget;
    std::function<QList<models::ControllerSlot>()> allSlots;
    std::function<QHash<QString, QString>()> satelliteBindings;
    std::function<void(const QString&, const QString&)> bindSatellite;
    std::function<void(const QString&, const QString&)> migrateAvSettingsPcId;
    std::function<void(const QString&)> onConnectionForgotten;
    std::function<void()> reattachMoonlightBindings;
    std::function<int(const QString&)> hostBoundSlotCount;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
    std::function<QString(const QString&)> moonlightRunningAppName;
    std::function<QString(const QString&)> moonlightRefusalMessage;
    std::function<int()> streamingSlotCount;
    std::function<QString()> keepAwakeReach;
    std::function<void(const QString&, const QStringList&, const QStringList&)>
        onMoonlightAppListReady;
    std::function<void(bool)> onMoonlightChanged;
    std::function<void(const std::vector<composer::ConnectionRow>&)> onSatelliteRowsUpdated;
    std::function<void()> onNonLatencyChanged;
    std::function<void(const QString&)> postErrorMessage;
};

class ConnectionsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::ConnectionListModel* connectionModel READ connectionModel CONSTANT)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY stateChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY stateChanged)
    Q_PROPERTY(QString firstOnlineName READ firstOnlineName NOTIFY stateChanged)
    Q_PROPERTY(int foundCount READ foundCount NOTIFY discoveredChanged)
    Q_PROPERTY(bool pairingActive READ pairingActive NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerName READ pairingServerName NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerId READ pairingServerId NOTIFY stateChanged)
    Q_PROPERTY(int satellitePinDigits READ satellitePinDigits CONSTANT)
    Q_PROPERTY(QVariantList discoveredServers READ discoveredServers NOTIFY discoveredChanged)
    Q_PROPERTY(bool scanning READ isScanning NOTIFY scanningChanged)
    Q_PROPERTY(bool discoveryActive READ discoveryActive NOTIFY discoveryActiveChanged)
    Q_PROPERTY(bool moonlightScanActive READ moonlightScanning NOTIFY moonlightScanningChanged)
    Q_PROPERTY(QVariantList moonlightHosts READ moonlightHosts NOTIFY moonlightHostsChanged)
    Q_PROPERTY(int moonlightMaxControllers READ moonlightMaxControllers CONSTANT)
    Q_PROPERTY(bool customConnectionBusy READ customConnectionBusy NOTIFY customConnectionChanged)
    Q_PROPERTY(bool editAddressBusy READ editAddressBusy NOTIFY editAddressBusyChanged)
    Q_PROPERTY(QString reversePairingPhase READ reversePairingPhase NOTIFY reversePairingChanged)
    Q_PROPERTY(QString reversePairingPin READ reversePairingPin NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerName READ reversePairingServerName NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerId READ reversePairingServerId NOTIFY reversePairingChanged)
    Q_PROPERTY(
        int reversePairingRemainingSec READ reversePairingRemainingSec NOTIFY reversePairingChanged)
    Q_PROPERTY(int reversePairingRetryAfterSec READ reversePairingRetryAfterSec NOTIFY
                   reversePairingChanged)

  public:
    explicit ConnectionsViewModel(ConnectionsPorts ports, QObject* parent = nullptr);
    ~ConnectionsViewModel() override = default;

    ConnectionListModel* connectionModel() { return &connectionModel_; }
    int onlineCount() const { return onlineCount_; }
    int connectionCount() const { return connectionCount_; }
    QString firstOnlineName() const { return firstOnlineName_; }
    int foundCount() const;
    bool pairingActive() const { return pairingActive_; }
    QString pairingServerName() const { return pairingServerName_; }
    QString pairingServerId() const { return pairingServerId_; }
    int satellitePinDigits() const { return reducer::kSatellitePinDigits; }
    QVariantList discoveredServers() const;
    bool isScanning() const;
    bool discoveryActive() const;
    bool moonlightScanning() const;
    QVariantList moonlightHosts() const;
    int moonlightMaxControllers() const;
    bool customConnectionBusy() const;
    bool editAddressBusy() const { return editAddressBusy_; }
    QString reversePairingPhase() const;
    QString reversePairingPin() const;
    QString reversePairingServerName() const;
    QString reversePairingServerId() const;
    int reversePairingRemainingSec() const;
    int reversePairingRetryAfterSec() const;

    // Non-QML internal & C++ test APIs.
    void onModelStateChanged(const QList<models::ConnectionSummary>& connections,
                             const std::optional<models::DiscoveredServer>& pairingTarget);
    void notifyDiscoveryActiveChanged() { emit discoveryActiveChanged(); }
    void notifyPairingFailed(const QString& serverId, const QString& reason) {
        emit pairingFailed(serverId, reason);
    }
    bool addCustomConnection(const QString& transport, const QString& address,
                             const QString& name = QString(),
                             int udpPort = dish::models::kDefaultUdpPort);
    bool addManualSatellite(const QString& ip, const QString& name = QString(),
                            int udpPort = dish::models::kDefaultUdpPort);
    bool canWakePc(const QString& pcId) const;
    QString wakePhaseForPc(const QString& pcId) const;
    QString macAddressForPc(const QString& pcId) const;
    QString pcWebUiUrl(const QString& pcId) const;
    QVariantList unifiedPcCards() const;

    Q_INVOKABLE void startDiscovery();
    Q_INVOKABLE void setPriorityDiscoveryActive(bool active);
    Q_INVOKABLE void rescanAll();
    Q_INVOKABLE void startMoonlightDiscovery();
    Q_INVOKABLE void pairMoonlightHost(const QString& id, const QString& pin);
    Q_INVOKABLE void pairMoonlightHostWithOtp(const QString& id, const QString& otp,
                                              const QString& passphrase);
    Q_INVOKABLE void cancelMoonlightPairing(const QString& id);
    Q_INVOKABLE void connectMoonlightHost(const QString& id, const QString& appId);
    Q_INVOKABLE void disconnectMoonlightHost(const QString& id);
    Q_INVOKABLE void forgetMoonlightHost(const QString& id);
    Q_INVOKABLE void refreshMoonlightApps(const QString& id);
    Q_INVOKABLE void setMoonlightApp(const QString& id, const QString& appId,
                                     const QString& appName);
    Q_INVOKABLE bool isMoonlightHost(const QString& connectionId) const;
    Q_INVOKABLE void probeMoonlightHost(const QString& id);
    Q_INVOKABLE QString moonlightTrust(const QString& id) const;
    Q_INVOKABLE QString moonlightPairingPin() const;
    Q_INVOKABLE void quitMoonlightApp(const QString& id);
    Q_INVOKABLE void forgetConnection(const QString& connectionId);
    Q_INVOKABLE void reconnectConnection(const QString& connectionId);
    Q_INVOKABLE void disconnectConnection(const QString& connectionId);
    Q_INVOKABLE void pairByServerId(const QString& serverId, const QString& pin);
    Q_INVOKABLE void clearPairingTarget();
    Q_INVOKABLE void requestReversePairing(const QString& serverId);
    Q_INVOKABLE void cancelReversePairing();
    Q_INVOKABLE void abandonPairing(const QString& serverId);
    Q_INVOKABLE QVariantMap pcDetail(const QString& pcId) const;
    Q_INVOKABLE QVariantMap pcTelemetry(const QString& pcId) const;
    Q_INVOKABLE QVariantMap editConnectionAddress(const QString& pcId, const QString& address,
                                                  int udpPort = 0);
    Q_INVOKABLE void cancelEditConnectionAddress();
    Q_INVOKABLE QVariantMap sessionHeaderSummary() const;
    Q_INVOKABLE bool
    addCustomConnectionAuto(const QString& address, const QString& name = QString(),
                            const QString& protocolOverride = QStringLiteral("auto"),
                            int udpPort = dish::models::kDefaultUdpPort);
    Q_INVOKABLE void cancelCustomConnection();
    Q_INVOKABLE QVariantList savedConnectionCards(bool availableOnly) const;
    Q_INVOKABLE bool submitPairRelay(const QString& host, const QString& code,
                                     const QString& name = QString());
    Q_INVOKABLE QVariantList pcContextMenuItems(bool paired, bool liveLink, bool connecting,
                                                bool pairing, bool needsPairing, bool serverBusy,
                                                bool isMoonlight, bool canOpenDetail) const;
    Q_INVOKABLE bool wakePc(const QString& pcId);
    Q_INVOKABLE void cancelWakePc(const QString& pcId);
    Q_INVOKABLE void putPcToSleep(const QString& pcId);

  signals:
    void stateChanged();
    void discoveredChanged();
    void scanningChanged();
    void discoveryActiveChanged();
    void moonlightScanningChanged();
    void moonlightHostsChanged();
    void moonlightPairingFinished(const QString& id, bool ok);
    void moonlightAppsChanged(const QString& id);
    void customConnectionChanged();
    void customConnectionFinished(bool ok, const QString& transport, const QString& targetId,
                                  const QString& targetLabel, bool needsPairing,
                                  const QString& errorMessage);
    void editAddressBusyChanged();
    void editAddressFinished(bool ok, const QString& oldId, const QString& newId,
                             const QString& errorToken);
    void reversePairingChanged();
    void pairingSucceeded();
    void pairingFailed(const QString& serverId, const QString& reasonToken);

  private:
    void onConnectionsChanged();
    PcDetailLookupContext makeDetailContext() const;

    ConnectionsPorts ports_;
    ConnectionListModel connectionModel_;
    // The satellites in Paired (trust != NotPaired). Those without a key sit in
    // discoveredServers().
    std::vector<composer::ConnectionRow> listedRows() const;
    QSet<QString> pairedRowIds() const;

    QSet<QString> pairedRowIds_;
    std::vector<composer::ConnectionRow> unpairedRows_;
    int onlineCount_ = 0;
    int connectionCount_ = 0;
    QString firstOnlineName_;
    int lastOnlineCount_ = 0;
    bool pairingActive_ = false;
    bool editAddressBusy_ = false;
    QString pairingServerName_;
    QString pairingServerId_;
};

} // namespace dish::qml
