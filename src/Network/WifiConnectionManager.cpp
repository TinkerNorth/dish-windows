// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "WifiConnectionManager.h"

#include "core/Bits.h"
#include "PairingOutcome.h"
#include "source/net/HostAddressParser.h"
#include "source/http/SatelliteTlsVerifier.h"
#include "core/util/Hex.h"
#include "core/net/WakeOnLan.h"
#include "core/reducer/Backoff.h"
#include "core/reducer/CloseNotify.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "Models/CoreAdapters.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/RestOutcome.h"
#include "core/reducer/ReversePairing.h"
#include "core/wire/SessionCrypto.h"

#include <QHostInfo>
#include <QLoggingCategory>
#include <QPointer>
#include <QRandomGenerator>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>
#include <QtGlobal>

#include <algorithm>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace dish::net {

namespace {

// Info, so a retry's change of cause is logged and the ticks that only repeat it are not.
Q_LOGGING_CATEGORY(lcNet, "dish.net", QtInfoMsg)

ConnectionEvent makeError(const models::UserNotice& error) {
    return {ConnectionEventKind::Error, {}, error};
}
ConnectionEvent makeRawError(const QString& msg) {
    return makeError({models::UserNoticeKind::RawDetail, msg.toStdString()});
}

ConnectionEvent pairingRequired(const models::DiscoveredServer& s) {
    return {ConnectionEventKind::PairingRequired, s, {}};
}

std::vector<reducer::DiscoveredHostKey>
satelliteSnapshot(const QList<models::DiscoveredServer>& servers, const ConnectionStore* store) {
    std::vector<reducer::DiscoveredHostKey> out;
    out.reserve(static_cast<std::size_t>(servers.size()));
    for (const auto& s : servers) {
        reducer::DiscoveredHostKey k;
        k.id = s.id().toStdString();
        k.name = s.name.toStdString();
        k.address = s.ip.toStdString();
        k.port = s.udpPort;
        k.reachable = true;
        k.paired = store != nullptr && store->sharedKey(s.id()).has_value();
        k.auxPort = s.httpPort;
        k.sourceTag = static_cast<int>(s.source);
        out.push_back(std::move(k));
    }
    std::sort(out.begin(), out.end(),
              [](const reducer::DiscoveredHostKey& a, const reducer::DiscoveredHostKey& b) {
                  return std::tie(a.id, a.address, a.port, a.name, a.paired, a.auxPort,
                                  a.sourceTag) < std::tie(b.id, b.address, b.port, b.name, b.paired,
                                                          b.auxPort, b.sourceTag);
              });
    return out;
}

// Lives here rather than in core/reducer because it is the Qt-to-pure boundary.
std::vector<reducer::DesiredSlot>
descriptorsToDesired(const QList<models::ControllerDescriptor>& descriptors) {
    std::vector<reducer::DesiredSlot> out;
    out.reserve(static_cast<std::size_t>(descriptors.size()));
    for (const auto& d : descriptors) {
        out.push_back({static_cast<std::uint8_t>(d.ctrlIdx), d.type});
    }
    return out;
}

// What the verdict needs to know about one session PUT's reply, the connect's or the rekey's.
reducer::RestReply restReplyOf(const models::SessionResponse& resp, bool pinMismatch) {
    reducer::RestReply rr;
    rr.status = resp.httpStatus;
    rr.bodyParsed = resp.reachable;
    rr.code = resp.code.value_or(QString()).toStdString();
    rr.pinMismatch = pinMismatch;
    rr.failure = resp.failure;
    return rr;
}

models::UserNotice unreachableMsg() { return {models::UserNoticeKind::PcUnreachable}; }
models::UserNotice unreachableMsgFor(reducer::TransportFailure failure) {
    switch (failure) {
    case reducer::TransportFailure::Refused:
        return {models::UserNoticeKind::SatelliteNotListening};
    case reducer::TransportFailure::TimedOut:
        return {models::UserNoticeKind::SatelliteTimedOut};
    case reducer::TransportFailure::Tls:
        return {models::UserNoticeKind::SatelliteTlsFailed};
    case reducer::TransportFailure::None:
    case reducer::TransportFailure::Unreachable:
    case reducer::TransportFailure::Aborted:
    case reducer::TransportFailure::Other:
        break;
    }
    return unreachableMsg();
}
const char* failureName(reducer::TransportFailure failure) {
    switch (failure) {
    case reducer::TransportFailure::None:
        return "none";
    case reducer::TransportFailure::Unreachable:
        return "unreachable";
    case reducer::TransportFailure::Refused:
        return "connection refused";
    case reducer::TransportFailure::TimedOut:
        return "timed out";
    case reducer::TransportFailure::Tls:
        return "TLS failure";
    case reducer::TransportFailure::Aborted:
        return "aborted";
    case reducer::TransportFailure::Other:
        return "other";
    }
    return "other";
}
models::UserNotice rePairMsg() { return {models::UserNoticeKind::SatelliteRePairNeeded}; }
models::UserNotice versionMsg() { return {models::UserNoticeKind::ProtocolVersionMismatch}; }
// The 409 body names the satellite's range, so the message can say which end is
// behind instead of leaving the user to guess. An unusable body falls back to
// the neutral wording above rather than blaming the wrong side.
models::UserNotice versionMsgFor(reducer::ProtocolVerdict verdict) {
    switch (verdict) {
    case reducer::ProtocolVerdict::UpdateDish:
        return {models::UserNoticeKind::ProtocolUpdateDish};
    case reducer::ProtocolVerdict::UpdateSatellite:
        return {models::UserNoticeKind::ProtocolUpdateSatellite};
    case reducer::ProtocolVerdict::Settled:
    case reducer::ProtocolVerdict::RetryLower:
    case reducer::ProtocolVerdict::Unusable:
        break;
    }
    return versionMsg();
}
models::UserNotice identityChangedMsg() {
    return {models::UserNoticeKind::SatelliteIdentityChanged};
}
models::UserNotice wrongPinMsg() { return {models::UserNoticeKind::WrongPin}; }
models::UserNotice pairPendingMsg() { return {models::UserNoticeKind::PairPending}; }
models::UserNotice reverseDeclinedMsg() { return {models::UserNoticeKind::ReversePairingDeclined}; }
models::UserNotice reverseTimedOutMsg() { return {models::UserNoticeKind::ReversePairingTimedOut}; }
models::UserNotice reverseRateLimitedMsg(int retryAfterSec) {
    return {models::UserNoticeKind::ReversePairingRateLimited, {}, retryAfterSec};
}
models::UserNotice nonLocalMsg(const QString& ip) {
    return {models::UserNoticeKind::NonLocalAddress, ip.toStdString()};
}
models::UserNotice ipv6Msg(const QString& ip) {
    return {models::UserNoticeKind::Ipv6NotSupported, ip.toStdString()};
}
models::UserNotice ipv6OnlyHostMsg(const QString& host) {
    return {models::UserNoticeKind::Ipv6OnlyHost, host.toStdString()};
}
models::UserNotice resolveFailedMsg(const QString& host) {
    return {models::UserNoticeKind::HostResolveFailed, host.toStdString()};
}
models::UserNotice invalidCustomAddressMsg() {
    return {models::UserNoticeKind::InvalidSatelliteAddress};
}
models::UserNotice invalidCustomUdpPortMsg() { return {models::UserNoticeKind::InvalidUdpPort}; }
models::UserNotice wireFailedMsg() { return {models::UserNoticeKind::WireLinkFailed}; }
models::UserNotice pcBusyMsg() { return {models::UserNoticeKind::PcBusy}; }

// The window an operator needs to read the PIN and approve on the satellite. The
// elapsed clock accumulates from these intervals rather than a wall-clock read,
// so the pure decision is driven by integers the manager fully controls.
constexpr int kReversePollIntervalMs = 1000;
constexpr std::int64_t kReverseDeadlineMs = 120'000;

} // namespace

WifiConnectionManager::WifiConnectionManager(ConnectionStore* store, QObject* parent)
    : WifiConnectionManager(store, new HTTPClient, realWifiManagerEffects(), parent) {}

WifiConnectionManager::WifiConnectionManager(ConnectionStore* store, HTTPClient* http,
                                             WifiManagerEffects effects, QObject* parent)
    : QObject(parent), store_(store), http_(http), effects_(std::move(effects)) {
    http_->setParent(this);
    deviceId_ = store_->getOrCreateDeviceId();
    deviceName_ = QHostInfo::localHostName();
    if (deviceName_.isEmpty()) { deviceName_ = QStringLiteral("Windows"); }
    // TOFU on every HTTPS call, pairing included, keyed by host to match the
    // ConnectionStore pin-migration convention: the first pair pins, and every
    // later call must present the pinned cert. The verifier holds the pin store
    // by reference, so the store must outlive this manager.
    http_->setPinVerifier(
        http::pinVerifierOver(store_->facade().pins(),
                              [this](const QString& host) { return pinGuardsAPairingAt(host); }));
}

WifiConnectionManager::~WifiConnectionManager() {
    cancelDiscovery();
    stopEverySession();
}

void WifiConnectionManager::stopEverySession() {
    // This loop exists to tear down live sessions, not to announce anything —
    // and by the time it runs there is nobody left who can safely listen.
    //
    // The manager is a QObject CHILD of AppModel, so it is deleted from
    // ~QObject's deleteChildren(), which is after every AppModel member has
    // already been destroyed — ConnectionStore among them. markDisconnected()
    // emits WifiConnection::changed, the manager relays it as poolChanged, and
    // ConnectionHub::rebuild() then reads through the store's freed
    // unique_ptr<RememberedSatelliteRepository>. That was an access violation on
    // every single exit (0xC0000005, crash.dmp written by the handler, so it
    // looked like a clean quit from outside).
    //
    // Blocking the source signal is the fix that does not depend on which
    // collaborator happens to die first. ~WifiConnection blocks for itself too,
    // which is what covers the connections this loop cannot see: forget() takes
    // one out of the map and leaves it on deleteLater, still a child of this
    // manager and still destroyed from the same deleteChildren() pass.
    for (auto* c : connections_) {
        const QSignalBlocker block(c);
        c->markDisconnected();
    }
    reaper_.drain();
    // Detach every child WifiConnection (including any pending deleteLater() instances)
    // from reaper_ so ~QObject::deleteChildren() running after member ~ClientReaper()
    // can never dereference a destroyed ClientReaper.
    for (auto* c : findChildren<WifiConnection*>()) { c->setReaper(nullptr); }
}

void WifiConnectionManager::startDiscovery() {
    if (scanning_) { return; }
    scanning_ = true;
    ++scanGeneration_;
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    activeScanCancel_ = cancelToken;
    const std::uint64_t gen = scanGeneration_;
    emit scanningChanged();
    auto done = [this, cancelToken, gen](const QList<models::DiscoveredServer>& found) {
        if (cancelToken->load(std::memory_order_acquire) || gen != scanGeneration_) { return; }
        onDiscoveryFinished(found);
    };
    if (effects_.scanCancellable) {
        effects_.scanCancellable(this, std::move(cancelToken), std::move(done));
    } else if (effects_.scan) {
        effects_.scan(this, std::move(done));
    } else {
        onDiscoveryFinished({});
    }
}

void WifiConnectionManager::cancelDiscovery() {
    if (activeScanCancel_) {
        activeScanCancel_->store(true, std::memory_order_release);
        activeScanCancel_.reset();
    }
    ++scanGeneration_;
    if (scanning_) {
        scanning_ = false;
        emit scanningChanged();
    }
}

std::optional<models::DiscoveredServer>
WifiConnectionManager::resolveServerTarget(const QString& id) const {
    if (id.isEmpty()) { return std::nullopt; }
    for (const auto& s : discovered_) {
        if (s.id() == id) {
            models::DiscoveredServer resolved = s;
            if (const auto* conn = connections_.value(id, nullptr)) {
                const auto& connServer = conn->server();
                if (resolved.hostname.isEmpty() && !connServer.hostname.isEmpty()) {
                    resolved.hostname = connServer.hostname;
                }
                if (!connServer.name.isEmpty() && connServer.name != connServer.ip) {
                    resolved.name = connServer.name;
                }
            }
            return resolved;
        }
    }
    if (const auto* conn = connections_.value(id, nullptr)) { return conn->server(); }
    for (const auto& r : store_->remembered()) {
        if (r.id == id) { return r.toDiscovered(); }
    }
    if (lastSeenDiscovered_.contains(id)) { return lastSeenDiscovered_.value(id); }
    return std::nullopt;
}

void WifiConnectionManager::onDiscoveryFinished(const QList<models::DiscoveredServer>& found) {
    const auto prevSnapshot = satelliteSnapshot(discovered_, store_);

    std::vector<std::string> prevIds;
    prevIds.reserve(static_cast<std::size_t>(discovered_.size()));
    for (const auto& s : discovered_) { prevIds.push_back(s.id().toStdString()); }

    std::vector<std::string> foundIds;
    foundIds.reserve(static_cast<std::size_t>(found.size()));
    for (const auto& s : found) {
        const QString id = s.id();
        foundIds.push_back(id.toStdString());
        lastSeenDiscovered_.insert(id, s);
    }

    const auto retained = reducer::retainedIdsAfterMissGrace(prevIds, foundIds, discoveredMisses_);
    QList<models::DiscoveredServer> nextDiscovered = found;
    if (!retained.empty()) {
        std::unordered_set<std::string> retainedSet(retained.begin(), retained.end());
        for (const auto& prev : discovered_) {
            if (retainedSet.contains(prev.id().toStdString())) { nextDiscovered.append(prev); }
        }
    }

    const auto nextSnapshot = satelliteSnapshot(nextDiscovered, store_);
    const bool listChanged = !reducer::hostSnapshotsEqual(prevSnapshot, nextSnapshot);

    discovered_ = std::move(nextDiscovered);
    activeScanCancel_.reset();
    scanning_ = false;
    // Persist a moved satellite's new IP BEFORE anything else, so the next
    // launch's autoReconnectAll and any in-flight backoff retry (which
    // re-reads store_->remembered()) target the current address. The only
    // other path that writes a fresh IP is a successful session PUT, which
    // cannot happen while the IP is wrong: that is the "must rescan, then
    // reconnect" trap.
    if (!found.isEmpty() && listChanged) { store_->refreshFromDiscovery(found); }
    QHash<QString, QString> rememberedIpById;
    for (const auto& r : store_->remembered()) { rememberedIpById.insert(r.id, r.ip); }
    // The same relearn for the in-memory connection, and reconnect discovered
    // remembered satellites that are not yet live (without hammering offline
    // hosts that did not answer on this foreground sweep).
    for (const auto& server : found) {
        const QString id = server.id();
        if (const auto it = rememberedIpById.constFind(id);
            it != rememberedIpById.constEnd() && *it != server.ip) {
            // refreshFromDiscovery refused to move this remembered satellite
            // (for example, another TLS pin is already trusted at server.ip).
            continue;
        }
        auto* conn = connections_.value(id, nullptr);
        bool endpointChanged = false;
        if (conn != nullptr &&
            (conn->state() == SessionState::Idle || conn->state() == SessionState::Stale)) {
            const auto prevServer = conn->server();
            endpointChanged = prevServer.ip != server.ip ||
                              prevServer.httpPort != server.httpPort ||
                              prevServer.udpPort != server.udpPort;
            conn->updateServer(server);
        }
        if (store_->sharedKey(id).has_value()) {
            if (conn == nullptr || conn->state() == SessionState::Idle ||
                (conn->state() == SessionState::Stale && endpointChanged)) {
                connectTo(server, ConnectIntent::AutoReconnect);
            }
        }
    }
    // Persist any MAC address discovered over mDNS TXT even when the visible server list did not
    // change shape (for example, a remembered PC already present without a MAC).
    for (const auto& server : found) {
        if (!server.macAddress.isEmpty()) { rememberMacAddress(server.id(), server.macAddress); }
    }
    if (listChanged) { emit discoveredChanged(); }
    emit scanningChanged();
    // No "found nothing" event is emitted: an empty discovered_ with
    // scanning_ false IS that state, and the page binds it directly.
}

void WifiConnectionManager::wireSlotSync(WifiConnection* conn) {
    const QString id = conn->id();
    // Converging via the per-controller routes keeps the session and UDP keys
    // from churning over a toggle.
    QObject::connect(conn, &WifiConnection::slotChanged, this,
                     [this, id](const QString& slotId) { syncSlot(id, slotId); });
    QObject::connect(conn, &WifiConnection::slotsBatchChanged, this,
                     [this, id] { syncSlotsBatch(id); });
    QObject::connect(conn, &WifiConnection::slotRemoved, this,
                     [this, id](int ctrlIdx) { deleteSlot(id, ctrlIdx); });
}

WifiConnection* WifiConnectionManager::ensureConnection(const models::DiscoveredServer& server) {
    const auto id = WifiConnection::idFor(server);
    if (auto* existing = connections_.value(id, nullptr)) { return existing; }
    auto* conn = new WifiConnection(id, server, this);
    conn->setReaper(&reaper_);
    connections_.insert(id, conn);
    QObject::connect(conn, &WifiConnection::changed, this, &WifiConnectionManager::poolChanged);
    QObject::connect(conn, &WifiConnection::telemetryChanged, this,
                     &WifiConnectionManager::poolTelemetryChanged);
    QObject::connect(conn, &WifiConnection::hostControllerAudioChanged, this,
                     [this, id] { emit hostControllerAudioChanged(id); });
    QObject::connect(conn, &WifiConnection::screenGrantChanged, this,
                     [this, id] { emit screenGrantChanged(id); });
    QObject::connect(conn, &WifiConnection::screenStateEpochChanged, this,
                     [this, id](std::uint32_t epoch) { emit screenStateEpochChanged(id, epoch); });
    QObject::connect(conn, &WifiConnection::errorOccurred, this,
                     [this](const QString& msg) { emit connectionEvent(makeRawError(msg)); });
    wireSlotSync(conn);
    emit poolChanged();
    return conn;
}

std::optional<WifiConnectionManager::Credentials>
WifiConnectionManager::credentialsFor(const QString& id) const {
    const auto keyHex = store_->sharedKey(id);
    if (!keyHex.has_value() || keyHex->size() != 64) { return std::nullopt; }
    const auto keyBytes = util::fromHex(keyHex->toStdString());
    if (!keyBytes || keyBytes->size() != 32) { return std::nullopt; }
    Credentials creds;
    std::copy_n(keyBytes->begin(), 32, creds.pairingKey.begin());
    creds.proof = QString::fromStdString(
        wire::computeHmacProof(creds.pairingKey.data(), deviceId_.toStdString()));
    return creds;
}

reducer::SatelliteTrust WifiConnectionManager::trust(const QString& id) const {
    if (store_->isKeyRefused(id)) { return reducer::SatelliteTrust::Refused; }
    return credentialsFor(id).has_value() ? reducer::SatelliteTrust::Paired
                                          : reducer::SatelliteTrust::NotPaired;
}

// Satellites are LAN-only by definition, so a public literal here means a spoofed beacon or a
// poisoned remembered entry, and dialing it would leak the deviceId and hmacProof to an arbitrary
// internet host. A private IPv6 literal is local, but the satellite listens on IPv4 alone.
bool WifiConnectionManager::refusesHost(const models::DiscoveredServer& server,
                                        ConnectIntent intent) {
    switch (classifySatelliteHost(server.ip.toStdString())) {
    case SatelliteHostVerdict::Reachable:
        return false;
    case SatelliteHostVerdict::NotLocal:
        emitErrorIfUserInitiated(intent, nonLocalMsg(server.ip), server.id());
        return true;
    case SatelliteHostVerdict::NotIpv4:
        emitErrorIfUserInitiated(intent, ipv6Msg(server.ip), server.id());
        return true;
    }
    return true;
}

void WifiConnectionManager::cancelCustomConnect() {
    ++customProbeGen_;
    if (pendingCustomProbe_.has_value()) {
        const auto probe = std::move(*pendingCustomProbe_);
        pendingCustomProbe_.reset();
        const QString id = probe.server.id();
        transientCustomPairingIds_.remove(id);
        if (!probe.wasAlreadyKnown && !store_->sharedKey(id).has_value()) {
            dropTemporaryCustomConnection(id);
        }
    }
}

bool WifiConnectionManager::isRemembered(const QString& id) const {
    for (const auto& r : store_->remembered()) {
        if (r.id == id) { return true; }
    }
    return false;
}

QString WifiConnectionManager::reversePairingServerId() const {
    if (reversePhase_ == ReversePairingPhase::Idle || !reverseServer_.isValid()) { return {}; }
    return reverseServer_.id();
}

int WifiConnectionManager::reversePairingRemainingSec() const {
    if (reversePhase_ != ReversePairingPhase::AwaitingApproval) { return 0; }
    const std::int64_t remainingMs =
        std::max<std::int64_t>(0, reverseDeadlineMs_ - reverseElapsedMs_);
    return static_cast<int>((remainingMs + 999) / 1000);
}

void WifiConnectionManager::dropTemporaryCustomConnection(const QString& id) {
    cancelPendingRetries(id);
    if (auto* taken = connections_.take(id)) {
        taken->markDisconnected();
        taken->setReaper(nullptr);
        taken->deleteLater();
        emit poolChanged();
    }
}

void WifiConnectionManager::retireReplacedConnectionId(const QString& id) {
    reconnectResolves_.remove(id);
    userDisconnected_.remove(id);
    transientCustomPairingIds_.remove(id);
    reconcileInFlight_.remove(id);
    resetRetry(id);
    dropTemporaryCustomConnection(id);
}

bool WifiConnectionManager::settleCustomSuccess(const QString& id, bool needsPairing) {
    if (!pendingCustomProbe_.has_value() || pendingCustomProbe_->server.id() != id) {
        return false;
    }
    const auto probe = std::move(*pendingCustomProbe_);
    pendingCustomProbe_.reset();
    if (needsPairing && !probe.wasAlreadyKnown && !store_->sharedKey(id).has_value() &&
        !isRemembered(id)) {
        transientCustomPairingIds_.insert(id);
    } else {
        transientCustomPairingIds_.remove(id);
    }
    const QString label = probe.server.name.isEmpty() ? probe.server.ip : probe.server.name;
    if (probe.callback) { probe.callback({true, needsPairing, id, label, {}}); }
    return true;
}

bool WifiConnectionManager::consumeCustomError(const QString& id, const models::UserNotice& error) {
    if (id.isEmpty() || !pendingCustomProbe_.has_value() ||
        pendingCustomProbe_->server.id() != id) {
        return false;
    }
    const auto probe = std::move(*pendingCustomProbe_);
    pendingCustomProbe_.reset();
    transientCustomPairingIds_.remove(id);
    if (!probe.wasAlreadyKnown && !store_->sharedKey(id).has_value()) {
        dropTemporaryCustomConnection(id);
    }
    const QString label = probe.server.name.isEmpty() ? probe.server.ip : probe.server.name;
    if (probe.callback) { probe.callback({false, false, id, label, error}); }
    return true;
}

int WifiConnectionManager::customProbeTimeoutMsFor(const QString& id) const {
    if (pendingCustomProbe_.has_value() && pendingCustomProbe_->server.id() == id &&
        pendingCustomProbe_->timeoutMs > 0) {
        return pendingCustomProbe_->timeoutMs;
    }
    return 0;
}

void WifiConnectionManager::probeCustomResolvedSatellite(std::uint64_t gen,
                                                         const QString& resolvedIp,
                                                         const QString& displayHost, int port,
                                                         int udpPort, const QString& trimmedName,
                                                         CustomConnectCb cb, int timeoutMs) {
    if (gen != customProbeGen_) { return; }

    const bool isHostnameInput = !displayHost.isEmpty() && !isIpLiteral(displayHost.toStdString());

    models::DiscoveredServer server;
    bool matchedExisting = false;
    if (isHostnameInput) {
        for (const auto& r : store_->remembered()) {
            if (!r.hostname.isEmpty() &&
                r.hostname.compare(displayHost, Qt::CaseInsensitive) == 0 && r.httpPort == port &&
                r.udpPort == udpPort) {
                if (r.ip != resolvedIp) {
                    const auto repoint = store_->repointRememberedAddress(r.id, resolvedIp);
                    if (repoint.status == repository::RepointStatus::PinConflict ||
                        repoint.status == repository::RepointStatus::RowCollision) {
                        const QString label = !trimmedName.isEmpty()
                                                  ? trimmedName
                                                  : (!r.name.isEmpty() ? r.name : displayHost);
                        if (cb) { cb({false, false, r.id, label, identityChangedMsg()}); }
                        return;
                    }
                    if (repoint.ok() && repoint.row.has_value()) {
                        server = repoint.row->toDiscovered();
                        if (repoint.row->id != r.id) { retireReplacedConnectionId(r.id); }
                        matchedExisting = true;
                    }
                } else {
                    server = r.toDiscovered();
                    matchedExisting = true;
                }
                break;
            }
        }
    }
    if (!matchedExisting) {
        for (const auto& s : discovered_) {
            if (s.ip == resolvedIp && s.httpPort == port && s.udpPort == udpPort) {
                server = s;
                matchedExisting = true;
                break;
            }
        }
    }
    if (!matchedExisting) {
        for (const auto& r : store_->remembered()) {
            if (r.ip == resolvedIp && r.httpPort == port && r.udpPort == udpPort) {
                server = r.toDiscovered();
                matchedExisting = true;
                break;
            }
        }
    }
    if (!matchedExisting) {
        server.ip = resolvedIp;
        server.udpPort = udpPort;
        server.httpPort = port;
        server.pairPort = port;
    }
    if (isHostnameInput) { server.hostname = displayHost; }
    if (!trimmedName.isEmpty()) {
        server.name = trimmedName;
    } else if (server.name.isEmpty()) {
        server.name = displayHost;
    }

    const QString id = server.id();
    const auto verdict = classifySatelliteHost(server.ip.toStdString());
    if (verdict != SatelliteHostVerdict::Reachable) {
        if (cb) {
            const models::UserNotice err = (verdict == SatelliteHostVerdict::NotIpv4)
                                               ? ipv6Msg(displayHost)
                                               : nonLocalMsg(displayHost);
            cb({false, false, id, server.name, err});
        }
        return;
    }

    const bool wasKnown = connections_.contains(id) || isRemembered(id);

    auto* existing = connections_.value(id, nullptr);
    if (existing != nullptr && existing->state() == SessionState::Live) {
        existing->updateServer(server);
        if (isHostnameInput && isRemembered(id)) { store_->remember(server); }
        const QString label = server.name.isEmpty() ? server.ip : server.name;
        if (cb) { cb({true, false, id, label, {}}); }
        return;
    }

    pendingCustomProbe_ = PendingCustomProbe{gen, server, wasKnown, std::move(cb), timeoutMs};
    connectTo(server, ConnectIntent::UserInitiated);
}

void WifiConnectionManager::connectCustomAddress(const QString& address, const QString& name,
                                                 CustomConnectCb cb, int udpPort, int timeoutMs) {
    cancelCustomConnect();
    const std::uint64_t gen = customProbeGen_;
    if (udpPort < 1 || udpPort > 65535) {
        if (cb) { cb({false, false, {}, {}, invalidCustomUdpPortMsg()}); }
        return;
    }
    const auto parsed = parseHostPort(address.toStdString(), models::kDefaultHttpPort);
    if (!parsed.has_value()) {
        if (cb) { cb({false, false, {}, {}, invalidCustomAddressMsg()}); }
        return;
    }

    const QString hostQ = QString::fromStdString(parsed->host);
    const QString trimmedName = name.trimmed();
    if (isIpLiteral(parsed->host)) {
        switch (classifySatelliteHost(parsed->host)) {
        case SatelliteHostVerdict::Reachable:
            probeCustomResolvedSatellite(gen, hostQ, hostQ, parsed->port, udpPort, trimmedName,
                                         std::move(cb), timeoutMs);
            return;
        case SatelliteHostVerdict::NotLocal:
            if (cb) { cb({false, false, {}, {}, nonLocalMsg(hostQ)}); }
            return;
        case SatelliteHostVerdict::NotIpv4:
            if (cb) { cb({false, false, {}, {}, ipv6Msg(hostQ)}); }
            return;
        }
        return;
    }

    auto onResolved = [this, gen, hostQ, port = parsed->port, udpPort, trimmedName, timeoutMs,
                       callback = std::move(cb)](const QStringList& addresses) mutable {
        if (gen != customProbeGen_) { return; }
        std::vector<std::string> candidates;
        candidates.reserve(static_cast<std::size_t>(addresses.size()));
        for (const QString& addr : addresses) { candidates.push_back(addr.toStdString()); }
        const auto choice = pickPrivateIpv4ForSatellite(candidates);
        switch (choice.kind) {
        case ResolvedSatelliteHostKind::ValidPrivateIpv4:
            probeCustomResolvedSatellite(gen, QString::fromStdString(choice.ipv4), hostQ, port,
                                         udpPort, trimmedName, std::move(callback), timeoutMs);
            return;
        case ResolvedSatelliteHostKind::PublicOnly:
            if (callback) { callback({false, false, {}, {}, nonLocalMsg(hostQ)}); }
            return;
        case ResolvedSatelliteHostKind::Ipv6Only:
            if (callback) { callback({false, false, {}, {}, ipv6OnlyHostMsg(hostQ)}); }
            return;
        case ResolvedSatelliteHostKind::Unresolved:
            if (callback) { callback({false, false, {}, {}, resolveFailedMsg(hostQ)}); }
            return;
        }
    };

    if (effects_.resolveHost) {
        effects_.resolveHost(hostQ, this, std::move(onResolved));
    } else {
        onResolved({});
    }
}

WifiConnectionManager::EditAddressResult
WifiConnectionManager::editRememberedAddress(const QString& id, const QString& rawAddress,
                                             int udpPort) {
    std::optional<models::RememberedWifi> existing;
    for (const auto& r : store_->remembered()) {
        if (r.id == id) {
            existing = r;
            break;
        }
    }
    if (!existing.has_value()) { return {false, id, QStringLiteral("notFound")}; }

    if (udpPort < 0 || udpPort > 65535) { return {false, id, QStringLiteral("invalidPort")}; }
    const int targetUdp = udpPort > 0 ? udpPort : existing->udpPort;
    if (targetUdp < 1 || targetUdp > 65535) { return {false, id, QStringLiteral("invalidPort")}; }

    const auto parsed = parseHostPort(rawAddress.trimmed().toStdString(), existing->httpPort);
    if (!parsed.has_value()) { return {false, id, QStringLiteral("invalidAddress")}; }

    const int targetHttp = parsed->explicitPort ? parsed->port : existing->httpPort;
    const int targetPair = parsed->explicitPort ? parsed->port : existing->pairPort;
    const QString hostQ = QString::fromStdString(parsed->host);

    QString targetIp = existing->ip;
    QString targetHostname;
    if (isIpLiteral(parsed->host)) {
        switch (classifySatelliteHost(parsed->host)) {
        case SatelliteHostVerdict::Reachable:
            targetIp = hostQ;
            break;
        case SatelliteHostVerdict::NotLocal:
            return {false, id, QStringLiteral("nonLocalAddress")};
        case SatelliteHostVerdict::NotIpv4:
            return {false, id, QStringLiteral("ipv6NotSupported")};
        }
    } else {
        targetHostname = hostQ;
    }

    const auto repoint = store_->repointRememberedAddress(id, targetIp, targetHostname, targetHttp,
                                                          targetPair, targetUdp);
    switch (repoint.status) {
    case repository::RepointStatus::NotFound:
        return {false, id, QStringLiteral("notFound")};
    case repository::RepointStatus::PinConflict:
        return {false, id, QStringLiteral("pinConflict")};
    case repository::RepointStatus::RowCollision:
        return {false, id, QStringLiteral("rowCollision")};
    case repository::RepointStatus::Unchanged:
        return {true, id, {}};
    case repository::RepointStatus::Updated:
        break;
    }

    if (!repoint.row.has_value()) { return {false, id, QStringLiteral("notFound")}; }
    const QString newId = repoint.row->id;
    closeSession(id);
    if (newId != id) {
        retireReplacedConnectionId(id);
    } else if (auto* conn = connections_.value(id, nullptr)) {
        conn->updateServer(repoint.row->toDiscovered());
    }
    userDisconnected_.remove(newId);
    resetRetry(newId);
    emit poolChanged();
    reconnectRemembered(*repoint.row, ConnectIntent::UserInitiated);
    return {true, newId, {}};
}

bool WifiConnectionManager::pinGuardsAPairingAt(const QString& host) const {
    for (auto* conn : connections_) {
        if (conn->server().ip != host) { continue; }
        if (store_->sharedKey(conn->id()).has_value()) { return true; }
    }
    for (const auto& r : store_->remembered()) {
        if (r.ip != host) { continue; }
        if (store_->sharedKey(r.id).has_value()) { return true; }
    }
    return false;
}

bool WifiConnectionManager::otherHostUsesIp(const QString& ip, const QString& excludeId) const {
    if (ip.isEmpty()) { return false; }
    for (const auto* conn : connections_) {
        if (conn->id() != excludeId && conn->server().ip == ip) { return true; }
    }
    for (const auto& r : store_->remembered()) {
        if (r.id != excludeId && r.ip == ip) { return true; }
    }
    return false;
}

bool WifiConnectionManager::hasConflictingPinForRememberedRow(const QString& id,
                                                              const QString& targetIp) const {
    if (id.isEmpty() || targetIp.isEmpty()) { return false; }
    for (const auto& r : store_->remembered()) {
        if (r.id != id) { continue; }
        if (r.ip == targetIp) { return false; }
        const auto& pins = store_->facade().pins();
        const auto oldPin = pins.pinnedFingerprint(r.ip);
        if (!oldPin.has_value()) { return false; }
        const auto newPin = pins.pinnedFingerprint(targetIp);
        return newPin.has_value() && *newPin != *oldPin;
    }
    return false;
}

// A user's Disconnect holds until the user connects again, a suspend holds every satellite until
// the resume, and a satellite this device has no key for waits for somebody to pair it: the
// periodic reconnect, a finished scan and a silent retry are all background intents, and none of
// them may undo the first two or enter a PIN.
bool WifiConnectionManager::isHeld(const QString& id, ConnectIntent intent) {
    if (intent == ConnectIntent::UserInitiated) {
        userDisconnected_.remove(id);
        return false;
    }
    return asleep_ || userDisconnected_.contains(id) ||
           trust(id) != reducer::SatelliteTrust::Paired;
}

void WifiConnectionManager::connectTo(const models::DiscoveredServer& server,
                                      ConnectIntent intent) {
    if (refusesHost(server, intent)) { return; }
    const QString id = WifiConnection::idFor(server);
    if (hasConflictingPinForRememberedRow(id, server.ip)) {
        resetRetry(id);
        if (auto* existing = connections_.value(id, nullptr)) {
            existing->markDisconnected();
            existing->setIdentityChanged(true);
        }
        emitErrorIfUserInitiated(intent, identityChangedMsg(), id);
        return;
    }
    if (isHeld(id, intent)) { return; }
    auto* conn = ensureConnection(server);
    if (intent == ConnectIntent::UserInitiated) { resetRetry(conn->id()); }
    if (conn->state() == SessionState::Live || conn->state() == SessionState::Linking) {
        conn->updateServer(server);
        return;
    }
    conn->updateServer(server);
    conn->markConnecting();
    // With a key in hand, skip the pair handshake so a moved or offline server
    // fails fast in the session PUT instead of bouncing through PairingRequired
    // and trapping the user behind a PIN prompt.
    if (credentialsFor(conn->id()).has_value()) {
        openSession(conn, server, intent);
    } else {
        pairAndConnect(conn, server);
    }
}

void WifiConnectionManager::pairWithPin(const models::DiscoveredServer& server,
                                        const QString& pin) {
    if (store_->facade().installIdentity().isMixedStanding()) {
        emit connectionEvent(
            makeError(models::UserNotice{models::UserNoticeKind::InstallIdentityResetIncomplete}));
        return;
    }
    if (refusesHost(server, ConnectIntent::UserInitiated)) {
        emit pairingFailed(WifiConnection::idFor(server), QStringLiteral("unreachable"));
        return;
    }
    const QString id = WifiConnection::idFor(server);
    if (hasConflictingPinForRememberedRow(id, server.ip)) {
        emit connectionEvent(makeError(identityChangedMsg()));
        return;
    }
    isHeld(id, ConnectIntent::UserInitiated);
    auto* conn = ensureConnection(server);
    resetRetry(conn->id());
    if (conn->state() == SessionState::Live) { return; }
    conn->updateServer(server);
    conn->markConnecting();
    sendPinPair(conn, server, pin);
}

void WifiConnectionManager::sendPinPair(WifiConnection* conn,
                                        const models::DiscoveredServer& server,
                                        const QString& pin) {
    pairingInFlight_.insert(conn->id());
    emit pairingInFlightChanged();
    const int offered = conn->offeredProtocolVersion();
    http_->pair(server.ip, server.pairPort, deviceId_, deviceName_, pin, QString(), offered,
                [this, id = conn->id(), sentOn = QPointer<WifiConnection>(conn), server, pin,
                 offered](const models::PairResponse& response, bool pinMismatch) {
                    onPinPairReply(id, sentOn, server, pin, offered,
                                   PairingOutcome::classify(response, pinMismatch));
                });
}

// Path A: the PIN the operator read off the satellite, typed into the sheet here.
void WifiConnectionManager::onPinPairReply(const QString& id,
                                           const QPointer<WifiConnection>& sentOn,
                                           const models::DiscoveredServer& server,
                                           const QString& pin, int offered,
                                           const PairingOutcome::Arm& outcome) {
    endPairingRequest(id, sentOn);
    // Forgotten while the POST was out, or forgotten and paired afresh: keeping the key would pair
    // a satellite the user removed, or key a newer attempt with an older answer.
    auto* conn = replyTarget(id, sentOn);
    if (conn == nullptr) { return; }
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                if (store_->facade().installIdentity().isMixedStanding()) {
                    conn->markDisconnected();
                    emit connectionEvent(makeError(models::UserNotice{
                        models::UserNoticeKind::InstallIdentityResetIncomplete}));
                    return;
                }
                transientCustomPairingIds_.remove(id);
                store_->setSharedKey(arm.sharedKeyHex, id);
                openSession(conn, server, ConnectIntent::UserInitiated);
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                // No pairingFailed: every reasonToken the sheet knows would
                // blame the PIN or the network. The error channel already
                // clears its submitting state, and it carries the real cue.
                conn->markDisconnected();
                conn->setIdentityChanged(true);
                emit connectionEvent(makeError(identityChangedMsg()));
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                // Refused before the satellite reads the PIN, so the same PIN is still good.
                if (lowerOfferOrFail(conn, ConnectIntent::UserInitiated, offered, arm.supported,
                                     arm.supportedMin)) {
                    sendPinPair(conn, server, pin);
                } else {
                    emit pairingFailed(id, QStringLiteral("versionMismatch"));
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::AuthRequired>) {
                // Reachable and parsed but no key granted, so the PIN was
                // wrong, expired, or burned by rate limiting (HTTP 429).
                conn->markDisconnected();
                if (arm.pinBurned) {
                    emit connectionEvent(makeError(models::UserNotice{
                        models::UserNoticeKind::PinBurnedRateLimited, {}, arm.retryAfterSec}));
                    emit pairingFailed(id, QStringLiteral("pinBurned"));
                } else {
                    emit connectionEvent(makeError(wrongPinMsg()));
                    emit pairingFailed(id, QStringLiteral("wrongPin"));
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::Unreachable>) {
                conn->markDisconnected();
                emit connectionEvent(makeError(unreachableMsg()));
                emit pairingFailed(id, QStringLiteral("unreachable"));
            } else {
                // Pending: staged but not granted, rare on a direct submit.
                conn->markDisconnected();
                emit connectionEvent(makeError(pairPendingMsg()));
                emit pairingFailed(id, QStringLiteral("pending"));
            }
        },
        outcome);
}

WifiConnection* WifiConnectionManager::replyTarget(const QString& id,
                                                   const QPointer<WifiConnection>& sentOn) const {
    auto* current = connections_.value(id, nullptr);
    const bool isTheConnectionItWentOutOn = current != nullptr && current == sentOn.data();
    return isTheConnectionItWentOutOn ? current : nullptr;
}

WifiConnection* WifiConnectionManager::sessionTarget(const SessionRequest& request) const {
    auto* const conn = replyTarget(request.id, request.connection);
    if (conn == nullptr || conn->sessionRevision() != request.session) { return nullptr; }
    return conn;
}

void WifiConnectionManager::endPairingRequest(const QString& id,
                                              const QPointer<WifiConnection>& sentOn) {
    auto* current = connections_.value(id, nullptr);
    const bool aNewerConnectionOwnsTheFlag = current != nullptr && current != sentOn.data();
    if (aNewerConnectionOwnsTheFlag) { return; }
    pairingInFlight_.remove(id);
    emit pairingInFlightChanged();
}

// The value is random but the shape is fixed by the pure formatter, so the displayed PIN is always
// exactly 4 digits. Randomness stays out of the tested decision core.
QString WifiConnectionManager::drawReversePin(const QString& avoid) {
    auto draw = []() { return QRandomGenerator::system()->bounded(10000U); };
    for (int attempt = 0; attempt < 8; ++attempt) {
        const QString pin = QString::fromStdString(reducer::formatReversePin(draw()));
        if (avoid.isEmpty() || pin != avoid) { return pin; }
    }
    // Deterministic fallback if all 8 draws collided: step by 1 mod 10000.
    bool ok = false;
    const unsigned int prev = avoid.toUInt(&ok);
    return QString::fromStdString(reducer::formatReversePin(ok ? (prev + 1U) : draw()));
}

void WifiConnectionManager::armReverseAttempt(const models::DiscoveredServer& server,
                                              const QString& avoidPin) {
    reversePin_ = drawReversePin(avoidPin);
    reverseServer_ = server;
    reverseServerName_ = server.name.isEmpty() ? server.ip : server.name;
    reverseElapsedMs_ = 0;
    reverseDeadlineMs_ = kReverseDeadlineMs;
    reverseRetryAfterSec_ = 0;
    reverseSawPending_ = false;
    setReversePhase(ReversePairingPhase::AwaitingApproval);
}

// True while this reply still belongs to the attempt that is on screen. A cancel or a restart
// landing while the POST was in flight makes it a late reply for a superseded request, which must
// not start a poll loop of its own.
bool WifiConnectionManager::reverseAttemptIsCurrent(const models::DiscoveredServer& server,
                                                    const QString& pin) const {
    return reversePhase_ == ReversePairingPhase::AwaitingApproval &&
           reverseServer_.id() == server.id() && reversePin_ == pin;
}

// The expected arm: the operator has not answered yet, so the approval poll starts.
void WifiConnectionManager::startReversePoll() {
    if (reverseTimer_ == nullptr) {
        reverseTimer_ = new QTimer(this);
        reverseTimer_->setInterval(kReversePollIntervalMs);
        QObject::connect(reverseTimer_, &QTimer::timeout, this,
                         &WifiConnectionManager::pollReverseStatus);
    }
    reverseTimer_->start();
}

// The operator approved on the satellite, or it granted outright: key the connection and open it.
// Found or made by server rather than carried over, since a round trip lies behind either arm.
void WifiConnectionManager::adoptReverseGrant(const models::DiscoveredServer& server,
                                              const QString& sharedKeyHex) {
    if (store_->facade().installIdentity().isMixedStanding()) {
        if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
        emit connectionEvent(
            makeError(models::UserNotice{models::UserNoticeKind::InstallIdentityResetIncomplete}));
        return;
    }
    const QString id = WifiConnection::idFor(server);
    transientCustomPairingIds_.remove(id);
    auto* conn = ensureConnection(server);
    conn->markConnecting();
    store_->setSharedKey(sharedKeyHex, id);
    if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
    setReversePhase(ReversePairingPhase::Approved);
    openSession(conn, server, ConnectIntent::UserInitiated);
}

void WifiConnectionManager::applyReverseOutcome(const models::DiscoveredServer& server, int offered,
                                                const models::PairResponse& pair,
                                                bool pinMismatch) {
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                // Approved synchronously, with no operator step.
                adoptReverseGrant(server, arm.sharedKeyHex);
            } else if constexpr (std::is_same_v<T, PairingOutcome::Pending>) {
                startReversePoll();
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                // Refused before the satellite reads the PIN, so the code on screen stays.
                auto* conn = ensureConnection(server);
                if (lowerOfferOrFail(conn, ConnectIntent::UserInitiated, offered, arm.supported,
                                     arm.supportedMin)) {
                    sendReversePair(conn, server, reversePin_);
                } else {
                    finishReverse(ReversePairingPhase::VersionMismatch);
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                emit connectionEvent(makeError(identityChangedMsg()));
                finishReverse(ReversePairingPhase::IdentityChanged);
            } else if constexpr (std::is_same_v<T, PairingOutcome::Unreachable>) {
                // The transport's own words ("connect failed") are not a sentence for a user.
                emit connectionEvent(makeError(unreachableMsg()));
                finishReverse(ReversePairingPhase::TimedOut);
            } else {
                // AuthRequired: reachable, but no pending grant was staged.
                // Distinguish 403 pairingWindowClosed and 429 rateLimited / pinBurned so
                // Path B never polls /api/pair/status or misreports as a timeout.
                if (arm.windowClosed) {
                    finishReverse(ReversePairingPhase::WindowClosed);
                } else if (arm.rateLimited) {
                    reverseRetryAfterSec_ = arm.retryAfterSec;
                    emit connectionEvent(makeError(reverseRateLimitedMsg(arm.retryAfterSec)));
                    finishReverse(ReversePairingPhase::RateLimited);
                } else {
                    const models::UserNotice err =
                        (pair.error.has_value() && !pair.error->isEmpty())
                            ? models::UserNotice{models::UserNoticeKind::RawDetail,
                                                 pair.error->toStdString()}
                            : unreachableMsg();
                    emit connectionEvent(makeError(err));
                    finishReverse(ReversePairingPhase::TimedOut);
                }
            }
        },
        PairingOutcome::classify(pair, pinMismatch));
}

void WifiConnectionManager::onReversePairReply(const QString& id,
                                               const QPointer<WifiConnection>& sentOn,
                                               const models::DiscoveredServer& server,
                                               const QString& pin, int offered,
                                               const models::PairResponse& pair, bool pinMismatch) {
    endPairingRequest(id, sentOn);
    if (!reverseAttemptIsCurrent(server, pin)) { return; }
    applyReverseOutcome(server, offered, pair, pinMismatch);
}

void WifiConnectionManager::requestReversePairing(const models::DiscoveredServer& server) {
    // A fresh request supersedes any in-flight one and clears a previous attempt's terminal arm.
    // Keep transient custom-probe tracking intact when issuing a new code for the same satellite.
    const QString prevReverseId = reverseServer_.isValid() ? reverseServer_.id() : QString();
    const QString prevPin = reversePin_;
    stopReversePairingState();
    if (!prevReverseId.isEmpty() && prevReverseId != server.id()) { abandonPairing(prevReverseId); }
    if (store_->facade().installIdentity().isMixedStanding()) {
        emit connectionEvent(
            makeError(models::UserNotice{models::UserNoticeKind::InstallIdentityResetIncomplete}));
        return;
    }
    if (refusesHost(server, ConnectIntent::UserInitiated)) { return; }
    const QString id = WifiConnection::idFor(server);
    if (hasConflictingPinForRememberedRow(id, server.ip)) {
        emit connectionEvent(makeError(identityChangedMsg()));
        finishReverse(ReversePairingPhase::IdentityChanged);
        return;
    }
    isHeld(id, ConnectIntent::UserInitiated);

    auto* conn = ensureConnection(server);
    resetRetry(conn->id());
    conn->updateServer(server);
    armReverseAttempt(server, prevPin);
    sendReversePair(conn, server, reversePin_);
}

void WifiConnectionManager::sendReversePair(WifiConnection* conn,
                                            const models::DiscoveredServer& server,
                                            const QString& pin) {
    // The happy-path reply is {ok:false, pending:true}, which then gets polled.
    pairingInFlight_.insert(conn->id());
    emit pairingInFlightChanged();
    const int offered = conn->offeredProtocolVersion();
    // Empty operator pin, displayed pin as clientPin: that is what selects Path B server-side.
    http_->pair(server.ip, server.pairPort, deviceId_, deviceName_, QString(), pin, offered,
                [this, id = conn->id(), sentOn = QPointer<WifiConnection>(conn), server, pin,
                 offered](const models::PairResponse& response, bool pinMismatch) {
                    onReversePairReply(id, sentOn, server, pin, offered, response, pinMismatch);
                });
}

// What the reducer needs to know about one /pairstatus answer.
reducer::ApprovalReply WifiConnectionManager::approvalReplyOf(const models::PairResponse& status) {
    reducer::ApprovalReply ar;
    ar.status = status.httpStatus;
    ar.bodyParsed = status.reachable;
    ar.statusStr = status.status.value_or(QString()).toStdString();
    ar.hasSharedKey = status.sharedKey.has_value() && !status.sharedKey->isEmpty();
    return ar;
}

// `status` carries the shared key the Approve arm needs, which is why the reply is passed on rather
// than reduced to the action alone. The reducer only says Approve when the reply carried one, and
// value_or keeps that invariant local rather than asking a reader to carry it across two files.
void WifiConnectionManager::applyReverseAction(reducer::ReversePairingAction action,
                                               const models::PairResponse& status,
                                               const models::DiscoveredServer& server) {
    switch (action) {
    case reducer::ReversePairingAction::Approve:
        adoptReverseGrant(server, status.sharedKey.value_or(QString()));
        break;
    case reducer::ReversePairingAction::Decline:
        emit connectionEvent(makeError(reverseDeclinedMsg()));
        finishReverse(ReversePairingPhase::Declined);
        break;
    case reducer::ReversePairingAction::WindowClosed:
        finishReverse(ReversePairingPhase::WindowClosed);
        break;
    case reducer::ReversePairingAction::RateLimited:
        reverseRetryAfterSec_ = status.retryAfterSec;
        emit connectionEvent(makeError(reverseRateLimitedMsg(status.retryAfterSec)));
        finishReverse(ReversePairingPhase::RateLimited);
        break;
    case reducer::ReversePairingAction::TimeOut:
        emit connectionEvent(makeError(reverseTimedOutMsg()));
        finishReverse(ReversePairingPhase::TimedOut);
        break;
    case reducer::ReversePairingAction::KeepPolling:
        break; // the timer re-fires on its own
    }
}

// The poll slot is free again the moment a reply lands, whether or not the reply is still wanted:
// a superseded GET that left the flag set would stall every later poll of the next attempt.
void WifiConnectionManager::onReverseStatusReply(const models::PairResponse& status,
                                                 bool pinMismatch,
                                                 const models::DiscoveredServer& server) {
    reversePollInFlight_ = false;
    // A cancel or restart raced this GET, so its reply is superseded. The pin is not compared here:
    // the poll carries no pin, and the phase and server together already say it is the same
    // attempt.
    if (reversePhase_ != ReversePairingPhase::AwaitingApproval ||
        reverseServer_.id() != server.id()) {
        return;
    }
    // Terminal, and ahead of the approval ladder: polling on would just spend the operator's whole
    // window against a box this client can no longer authenticate.
    if (pinMismatch) {
        emit connectionEvent(makeError(identityChangedMsg()));
        finishReverse(ReversePairingPhase::IdentityChanged);
        return;
    }
    const auto reply = approvalReplyOf(status);
    const auto approval = reducer::classifyApproval(reply, reverseSawPending_);
    // Latched AFTER classifying, so the first pending answer is classified as the first one.
    if (reply.statusStr == "pending") { reverseSawPending_ = true; }
    applyReverseAction(
        reducer::nextReversePairingAction(approval, reverseElapsedMs_, reverseDeadlineMs_), status,
        server);
}

void WifiConnectionManager::pollReverseStatus() {
    if (reversePhase_ != ReversePairingPhase::AwaitingApproval) { return; }
    // A slow GET must not stack behind the 1 s timer.
    if (reversePollInFlight_) { return; }
    reversePollInFlight_ = true;
    reverseElapsedMs_ += kReversePollIntervalMs;
    // Notify 1 Hz countdown observers (PairingDialog + PcDetailPage active-pairing banner).
    emit reversePairingChanged();

    const models::DiscoveredServer server = reverseServer_;
    http_->pairStatus(server.ip, server.pairPort, deviceId_,
                      [this, server](const models::PairResponse& status, bool pinMismatch) {
                          onReverseStatusReply(status, pinMismatch, server);
                      });
}

void WifiConnectionManager::stopReversePairingState() {
    if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
    reversePollInFlight_ = false;
    if (reversePhase_ != ReversePairingPhase::Idle) {
        reversePin_.clear();
        reverseServerName_.clear();
        reverseServer_ = {};
        reverseElapsedMs_ = 0;
        reverseRetryAfterSec_ = 0;
        setReversePhase(ReversePairingPhase::Idle);
    }
}

void WifiConnectionManager::cancelReversePairing() {
    const QString abandonedId = reverseServer_.id();
    stopReversePairingState();
    if (!abandonedId.isEmpty()) { abandonPairing(abandonedId); }
}

void WifiConnectionManager::abandonPairing(const QString& id) {
    if (id.isEmpty()) { return; }
    if (reverseServer_.id() == id) { stopReversePairingState(); }
    if (!transientCustomPairingIds_.contains(id)) { return; }
    transientCustomPairingIds_.remove(id);
    if (store_->sharedKey(id).has_value() || isRemembered(id)) { return; }
    if (auto* conn = connections_.value(id, nullptr);
        conn != nullptr && conn->state() == SessionState::Live) {
        return;
    }
    dropTemporaryCustomConnection(id);
}

void WifiConnectionManager::finishReverse(ReversePairingPhase terminal) {
    if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
    reversePollInFlight_ = false;
    // The pin and server name survive the terminal arm so the sheet can still
    // name what it was pairing; the next request or cancel clears them.
    setReversePhase(terminal);
}

void WifiConnectionManager::setReversePhase(ReversePairingPhase phase) {
    reversePhase_ = phase;
    emit reversePairingChanged();
}

void WifiConnectionManager::pairAndConnect(WifiConnection* conn,
                                           const models::DiscoveredServer& server) {
    if (store_->facade().installIdentity().isMixedStanding()) {
        conn->markDisconnected();
        emitErrorIfUserInitiated(
            ConnectIntent::UserInitiated,
            models::UserNotice{models::UserNoticeKind::InstallIdentityResetIncomplete}, conn->id());
        return;
    }
    pairingInFlight_.insert(conn->id());
    emit pairingInFlightChanged();
    const int offered = conn->offeredProtocolVersion();
    http_->pair(
        server.ip, server.pairPort, deviceId_, deviceName_, QString(), QString(), offered,
        [this, id = conn->id(), sentOn = QPointer<WifiConnection>(conn), server,
         offered](const models::PairResponse& response, bool pinMismatch) {
            onConnectPairReply(id, sentOn, server, offered,
                               PairingOutcome::classify(response, pinMismatch));
        },
        customProbeTimeoutMsFor(conn->id()));
}

// The pair a user's connect starts with when no key is on file, sent without a PIN.
void WifiConnectionManager::onConnectPairReply(const QString& id,
                                               const QPointer<WifiConnection>& sentOn,
                                               const models::DiscoveredServer& server, int offered,
                                               const PairingOutcome::Arm& outcome) {
    constexpr ConnectIntent kIntent = ConnectIntent::UserInitiated;
    endPairingRequest(id, sentOn);
    auto* conn = replyTarget(id, sentOn);
    if (conn == nullptr) { return; }
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                if (store_->facade().installIdentity().isMixedStanding()) {
                    conn->markDisconnected();
                    emitErrorIfUserInitiated(
                        kIntent,
                        models::UserNotice{models::UserNoticeKind::InstallIdentityResetIncomplete},
                        id);
                    return;
                }
                transientCustomPairingIds_.remove(id);
                store_->setSharedKey(arm.sharedKeyHex, id);
                openSession(conn, server, kIntent);
            } else if constexpr (std::is_same_v<T, PairingOutcome::AuthRequired> ||
                                 std::is_same_v<T, PairingOutcome::Pending>) {
                // First-time pair, or the server forgot us.
                conn->markDisconnected();
                settleCustomSuccess(id, /*needsPairing=*/true);
                emit connectionEvent(pairingRequired(server));
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                if (lowerOfferOrFail(conn, kIntent, offered, arm.supported, arm.supportedMin)) {
                    pairAndConnect(conn, server);
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                conn->markDisconnected();
                conn->setIdentityChanged(true);
                emitErrorIfUserInitiated(kIntent, identityChangedMsg(), id);
            } else {
                conn->markDisconnected();
                emitErrorIfUserInitiated(kIntent, unreachableMsg(), id);
            }
        },
        outcome);
}

bool WifiConnectionManager::shouldRequestScreen(const WifiConnection* conn, int offered) const {
    if (conn == nullptr || !proto::settledSpeaksScreen(offered)) { return false; }
    if (conn->hostScreenSupported()) { return true; }
    if (!conn->lastCapabilities().has_value()) {
        const auto rememberedGrant = store_->screenGrants().get(conn->id());
        if (rememberedGrant.has_value() && rememberedGrant->granted) { return true; }
    }
    return false;
}

void WifiConnectionManager::applyScreenGrant(WifiConnection* conn, bool asked,
                                             const models::HostFeatureGrant& grant,
                                             bool grantPresent) {
    if (conn == nullptr) { return; }
    if (!grantPresent) {
        if (asked) { conn->setScreenGrant(true, false, QString()); }
        return;
    }
    conn->setScreenGrant(true, grant.granted, grant.reason.value_or(QString()));
    auto rememberedGrant = store_->screenGrants().get(conn->id());
    if (grant.granted) {
        models::RememberedScreenGrant updated =
            rememberedGrant.value_or(models::RememberedScreenGrant{conn->id(), true, {}});
        updated.id = conn->id();
        updated.granted = true;
        store_->screenGrants().put(conn->id(), updated);
    } else if (rememberedGrant.has_value() && rememberedGrant->granted) {
        rememberedGrant->granted = false;
        store_->screenGrants().put(conn->id(), *rememberedGrant);
    }
}

void WifiConnectionManager::recordScreenStateSuccess(const QString& id,
                                                     const models::ScreenStateDto& state) {
    if (!state.reachable || state.httpStatus < 200 || state.httpStatus > 299) { return; }
    if (auto* conn = connections_.value(id, nullptr)) { conn->noteScreenEpochRead(state.epoch); }
    auto existing = store_->screenGrants().get(id);
    if (existing.has_value() && existing->granted) {
        if (existing->apps != state.apps) {
            existing->apps = state.apps;
            store_->screenGrants().put(id, *existing);
        }
    }
}

void WifiConnectionManager::openSession(WifiConnection* conn,
                                        const models::DiscoveredServer& server,
                                        ConnectIntent intent) {
    const QString id = conn->id();
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) {
        // The pairing left a key that is none. The satellite refused nothing.
        conn->markDisconnected();
        emitErrorIfUserInitiated(intent, rePairMsg(), id);
        return;
    }
    const auto descriptors = conn->desiredDescriptors();
    // Lets the reply converge slot changes that raced the round-trip.
    // NOT const: a const capture is copied rather than moved into the
    // std::function, and that copy can throw out of the closure's move ctor.
    auto sentDescriptors = descriptorsToDesired(descriptors);

    const int offered = conn->offeredProtocolVersion();
    const bool requestScreen = shouldRequestScreen(conn, offered);
    http_->putSession(
        server.ip, server.httpPort, deviceId_, deviceName_, creds->proof, descriptors,
        conn->wantsMouseControl(), requestScreen, offered,
        [this, request = SessionRequest(conn), server, intent, offered, requestScreen,
         sent = *creds, sentDescriptors](const models::SessionResponse& resp, bool pinMismatch) {
            onSessionReply(request, server, intent, offered, requestScreen, sent, sentDescriptors,
                           resp, pinMismatch);
        },
        customProbeTimeoutMsFor(id));
}

void WifiConnectionManager::onSessionReply(const SessionRequest& request,
                                           const models::DiscoveredServer& server,
                                           ConnectIntent intent, int offered, bool requestedScreen,
                                           const Credentials& sent,
                                           const std::vector<reducer::DesiredSlot>& sentDescriptors,
                                           const models::SessionResponse& resp, bool pinMismatch) {
    // Forgotten while the PUT was out, or forgotten and paired afresh: a session started now would
    // bring back what the user removed, or land on a newer attempt it does not belong to.
    auto* const conn = sessionTarget(request);
    if (conn == nullptr) { return; }
    if (conn->state() != SessionState::Linking) {
        handBackLateGrant(server, resp, sent.proof);
        return;
    }
    const auto verdict = reducer::classifyRest(restReplyOf(resp, pinMismatch));
    if (verdict != reducer::RestVerdict::Ok || !resp.connectionId || !resp.token ||
        !resp.sessionSalt) {
        onSessionRefused(conn, server, intent, offered, verdict, resp);
        return;
    }
    const auto material = sessionMaterialFrom(resp, sent.pairingKey);
    if (!material.has_value()) {
        releaseUnusableGrant(conn, server, *resp.connectionId, sent.proof, intent);
        return;
    }
    const auto client = effects_.openLink(server.ip.toStdString(), server.udpPort);
    if (!client) {
        releaseUnusableGrant(conn, server, *resp.connectionId, sent.proof, intent);
        return;
    }
    startSession(conn, server, client, *resp.connectionId, requestedScreen, resp, *material);
    applySessionControllers(conn, request, sentDescriptors, resp.controllers);
    probeHostAudio(request.id, server);
    settleCustomSuccess(request.id, /*needsPairing=*/false);
}

// Each refusal has its own way out. An Ok arrives here only when it is missing part of the session.
void WifiConnectionManager::onSessionRefused(WifiConnection* conn,
                                             const models::DiscoveredServer& server,
                                             ConnectIntent intent, int offered,
                                             reducer::RestVerdict verdict,
                                             const models::SessionResponse& resp) {
    switch (verdict) {
    case reducer::RestVerdict::Unauthorized:
        onTerminalAuthFailure(conn, conn->id(), intent);
        return;
    case reducer::RestVerdict::VersionMismatch:
        onVersionRejected(conn, server, intent, offered, resp);
        return;
    case reducer::RestVerdict::IdentityChanged:
        // The pin still guards the OLD cert, so no retry can succeed: it
        // takes a Forget to drop it. Falling through would park this on the
        // backoff curve as if the box were merely offline.
        conn->markDisconnected();
        conn->setIdentityChanged(true);
        resetRetry(conn->id());
        emitErrorIfUserInitiated(intent, identityChangedMsg(), conn->id());
        return;
    case reducer::RestVerdict::ShuttingDown:
        conn->setServerBusy(true);
        if (intent == ConnectIntent::UserInitiated) {
            conn->markDisconnected();
            emitErrorIfUserInitiated(intent, pcBusyMsg(), conn->id());
        } else {
            conn->markStale();
            consumeCustomError(conn->id(), pcBusyMsg());
        }
        scheduleRetry(server, intent, resp.failure);
        return;
    case reducer::RestVerdict::Ok:
    case reducer::RestVerdict::Unreachable:
    case reducer::RestVerdict::ServerError:
        conn->setServerBusy(false);
        // Unreachable or malformed: park and back off.
        if (intent == ConnectIntent::UserInitiated) {
            conn->markDisconnected();
            emitErrorIfUserInitiated(intent, unreachableMsgFor(resp.failure), conn->id());
        } else {
            conn->markStale();
            consumeCustomError(conn->id(), unreachableMsgFor(resp.failure));
        }
        scheduleRetry(server, intent, resp.failure);
        return;
    }
}

void WifiConnectionManager::startSession(WifiConnection* conn,
                                         const models::DiscoveredServer& server,
                                         const std::shared_ptr<SatelliteClient>& client,
                                         const QString& connectionId, bool requestedScreen,
                                         const models::SessionResponse& resp,
                                         const SessionMaterial& material) {
    const QString id = conn->id();
    // The SETTLED version, not the offered one: a pre-versioning
    // satellite echoes 1 whatever we asked for, and the 0x000C frame
    // shape follows the echo.
    const auto negotiated = reducer::settleAccepted(resp.protocolVersion);
    conn->setSettledProtocolVersion(negotiated.settledVersion, negotiated.satelliteBehind);
    conn->setProtocolCompat(reducer::compatForOutcome(negotiated));
    conn->setMaxControllers(resp.maxControllers);
    conn->setMouseControlGrant(resp.mouseControl.granted,
                               resp.mouseControl.reason.value_or(QString()));
    applyScreenGrant(conn, requestedScreen, resp.screen, resp.screenGrantPresent);
    client->setConnectionParams(material.token, material.sessionKey, negotiated.settledVersion);
    transientCustomPairingIds_.remove(id);
    store_->remember(server);
    resetRetry(id);
    reconcileInFlight_.remove(id);

    conn->markConnected(
        client, connectionId, resp.epoch, resp.mouseControl.granted,
        /*onDead=*/
        [this, id, server] {
            closeSession(id);
            scheduleRetry(server, ConnectIntent::RetryAfterDeath);
        },
        /*onClose=*/
        [this, id, server](std::uint8_t reason) {
            if (auto* c = connections_.value(id, nullptr)) { handleServerClose(c, server, reason); }
        },
        /*onReconcile=*/
        [this, id, server] {
            if (auto* c = connections_.value(id, nullptr)) { reconcile(c, server); }
        },
        /*onRekey=*/
        [this, id, server] {
            if (auto* c = connections_.value(id, nullptr)) { rekey(c, server); }
        });
}

// Both session PUTs apply the entire set at send time. A slot changed during
// the round trip needs a fresh PUT, even if the new pad uses the same type.
void WifiConnectionManager::applySessionControllers(
    WifiConnection* conn, const SessionRequest& request,
    const std::vector<reducer::DesiredSlot>& sent,
    const QList<models::ControllerApplyDto>& results) {
    if (request.bindings == conn->slotRevision()) {
        conn->applyResults(results);
        return;
    }
    QList<models::ControllerApplyDto> current;
    for (const auto& result : results) {
        if (conn->slotUnchangedSince(result.ctrlIdx, request.bindings)) { current.append(result); }
    }
    conn->applyResults(current);

    const QString id = conn->id();
    auto stillSent = sent;
    std::erase_if(stillSent, [conn, &request](const reducer::DesiredSlot& slot) {
        const bool removed = conn->slotIdForIndex(slot.ctrlIdx).isEmpty();
        return !removed && !conn->slotUnchangedSince(slot.ctrlIdx, request.bindings);
    });
    const auto desired = descriptorsToDesired(conn->desiredDescriptors());
    const auto converge = reducer::lateSlotConverge(stillSent, desired);
    for (std::uint8_t ctrlIdx : converge.removes) { deleteSlot(id, ctrlIdx); }
    for (std::uint8_t ctrlIdx : converge.resyncs) {
        const QString slotId = conn->slotIdForIndex(ctrlIdx);
        if (!slotId.isEmpty()) { syncSlot(id, slotId); }
    }
}

void WifiConnectionManager::onVersionRejected(WifiConnection* conn,
                                              const models::DiscoveredServer& server,
                                              ConnectIntent intent, int offered,
                                              const models::SessionResponse& resp) {
    if (lowerOfferOrFail(conn, intent, offered, resp.supportedProtocol,
                         resp.supportedProtocolMin)) {
        openSession(conn, server, intent);
    }
}

bool WifiConnectionManager::lowerOfferOrFail(WifiConnection* conn, ConnectIntent intent,
                                             int offered, int supported, int supportedMin) {
    const auto negotiated = reducer::settleRejected(supported, supportedMin);
    const bool rangesOverlap = negotiated.verdict == reducer::ProtocolVerdict::RetryLower;
    // Compare against the version THIS request actually offered, not the live connection's
    // current offer: if concurrent Path A + Path B requests both went out at v5 and one 409
    // already lowered conn->offeredProtocolVersion() to v4, the sibling 409 still offered v5
    // and must retry at v4 instead of falsely failing with versionMismatch.
    const bool offersSomethingNew = negotiated.settledVersion < offered;
    if (rangesOverlap && offersSomethingNew) {
        // Re-offered at once, for every intent, as dish-android does: the answer is already
        // known, so a backoff would only delay it. The lowered offer sticks to this connection
        // monotonically (never raised back up by an older reply).
        if (negotiated.settledVersion < conn->offeredProtocolVersion()) {
            conn->setOfferedProtocolVersion(negotiated.settledVersion);
        }
        return true;
    }
    // The row keeps saying which end must update after the attempt is torn down; an unreadable
    // 409 leaves the chip alone.
    conn->setProtocolCompat(reducer::compatForOutcome(negotiated));
    conn->markDisconnected();
    emitErrorIfUserInitiated(intent, versionMsgFor(negotiated.verdict), conn->id());
    return false;
}

void WifiConnectionManager::reconcile(WifiConnection* conn,
                                      const models::DiscoveredServer& server) {
    const QString id = conn->id();
    if (conn->state() != SessionState::Live) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    auto client = conn->client();
    if (!client) { return; }
    const auto ack = client->latestHeartbeatAck();
    const int serverEpoch = ack.has_value() ? static_cast<int>(ack->epoch) : -1;
    const int serverBitmap = ack.has_value() ? static_cast<int>(ack->activeBitmap) : -1;
    if (!reducer::reconcileNeeded(serverEpoch, serverBitmap, conn->lastAppliedEpoch(),
                                  conn->registeredBitmap())) {
        return;
    }
    if (reconcileInFlight_.contains(id)) { return; }
    reconcileInFlight_.insert(id);
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) {
        reconcileInFlight_.remove(id);
        return;
    }
    http_->getSession(
        server.ip, server.httpPort, *connId, deviceId_, creds->proof,
        [this, request = SessionRequest(conn), server](const models::SessionViewDto& view) {
            onReconcileReply(request, server, view);
        });
}

void WifiConnectionManager::onReconcileReply(const SessionRequest& request,
                                             const models::DiscoveredServer& server,
                                             const models::SessionViewDto& view) {
    auto* const conn = sessionTarget(request);
    if (conn == nullptr) { return; }
    reconcileInFlight_.remove(request.id);
    if (conn->state() != SessionState::Live) { return; }
    if (view.unauthorized()) {
        onTerminalAuthFailure(conn, request.id, ConnectIntent::RetryAfterDeath);
        return;
    }
    if (!view.reachable || view.httpStatus < 200 || view.httpStatus > 299) { return; }
    if (request.bindings != conn->slotRevision()) { return; }
    if (view.connectionId == conn->connectionId() && conn->matchesAppliedView(view)) {
        // Benign drift, e.g. our own standalone PUT raced an ack.
        conn->adoptEpoch(view.epoch);
        conn->setMaxControllers(view.maxControllers);
        conn->setMouseControlGrant(view.mouseControl.granted,
                                   view.mouseControl.reason.value_or(QString()));
        if (view.screenGrantPresent) { applyScreenGrant(conn, true, view.screen, true); }
        return;
    }
    // Tear the UDP tuple down first, since the converging PUT rotates the token and key.
    conn->markDisconnected();
    conn->markConnecting();
    openSession(conn, server, ConnectIntent::RetryAfterDeath);
}

// The token and salt a session PUT must both carry, in the sizes the wire fixes. Null for a reply
// that is missing either, or carries one at the wrong length: there is nothing to adopt.
std::optional<WifiConnectionManager::SessionMaterial>
WifiConnectionManager::sessionMaterialFrom(const models::SessionResponse& resp,
                                           const std::array<std::uint8_t, 32>& pairingKey) {
    if (!resp.token.has_value() || !resp.sessionSalt.has_value()) { return std::nullopt; }
    const auto tok = util::fromHex(resp.token->toStdString());
    const auto salt = util::fromHex(resp.sessionSalt->toStdString());
    const bool saltOk = salt.has_value() && (salt->size() == wire::kSessionSaltSize ||
                                             salt->size() == wire::kSessionSaltSizeV7);
    if (!tok || tok->size() != 4 || !saltOk) { return std::nullopt; }
    SessionMaterial m;
    std::copy_n(tok->begin(), 4, m.token.begin());
    const std::uint32_t tokenBe = bits::loadBe32(m.token.data());
    wire::deriveSessionKeyEx(pairingKey.data(), salt->data(), salt->size(), tokenBe,
                             m.sessionKey.data());
    return m;
}

// A renewal keeps the socket and connection id. The new grant settles the
// protocol and controller set again, even when the server epoch did not move.
void WifiConnectionManager::adoptRekey(WifiConnection* c,
                                       const std::shared_ptr<SatelliteClient>& client,
                                       bool requestedScreen, const models::SessionResponse& resp,
                                       const SessionMaterial& material) {
    const auto negotiated = reducer::settleAccepted(resp.protocolVersion);
    client->setConnectionParams(material.token, material.sessionKey, negotiated.settledVersion);
    reconcileInFlight_.remove(c->id());
    c->adoptRenewal(resp.epoch);
    c->setSettledProtocolVersion(negotiated.settledVersion, negotiated.satelliteBehind);
    c->setProtocolCompat(reducer::compatForOutcome(negotiated));
    c->setMaxControllers(resp.maxControllers);
    c->setMouseControlGrant(resp.mouseControl.granted,
                            resp.mouseControl.reason.value_or(QString()));
    applyScreenGrant(c, requestedScreen, resp.screen, resp.screenGrantPresent);
}

// A late refusal must never revoke the pairing of a replacement session, and a late grant
// landing after the session closed is handed back so the Satellite does not hold a ghost slot.
void WifiConnectionManager::onRekeyReply(const SessionRequest& request,
                                         const models::DiscoveredServer& server,
                                         bool requestedScreen,
                                         const std::vector<reducer::DesiredSlot>& sentDescriptors,
                                         const Credentials& sent,
                                         const models::SessionResponse& resp, bool pinMismatch) {
    auto* const conn = sessionTarget(request);
    if (conn == nullptr) { return; }
    const auto client = conn->client();
    if (conn->state() != SessionState::Live || !client) {
        handBackLateGrant(server, resp, sent.proof);
        return;
    }

    const auto verdict = reducer::classifyRest(restReplyOf(resp, pinMismatch));
    if (verdict == reducer::RestVerdict::Unauthorized) {
        onTerminalAuthFailure(conn, request.id, ConnectIntent::RetryAfterDeath);
        return;
    }
    if (verdict != reducer::RestVerdict::Ok) { return; }

    // Heartbeat death retries a session that exhausts without a usable grant.
    const auto material = sessionMaterialFrom(resp, sent.pairingKey);
    if (!material.has_value()) { return; }
    adoptRekey(conn, client, requestedScreen, resp, *material);
    applySessionControllers(conn, request, sentDescriptors, resp.controllers);
    probeHostAudio(request.id, conn->server());
}

void WifiConnectionManager::rekey(WifiConnection* conn, const models::DiscoveredServer& server) {
    if (conn->state() != SessionState::Live || !conn->client()) { return; }
    const auto creds = credentialsFor(conn->id());
    if (!creds.has_value()) { return; }

    const auto descriptors = conn->desiredDescriptors();
    const int offered = conn->offeredProtocolVersion();
    const bool requestScreen = shouldRequestScreen(conn, offered);
    http_->putSession(server.ip, server.httpPort, deviceId_, deviceName_, creds->proof, descriptors,
                      conn->wantsMouseControl(), requestScreen, offered,
                      [this, request = SessionRequest(conn), server, requestScreen,
                       sent = descriptorsToDesired(descriptors),
                       sentCreds = *creds](const models::SessionResponse& resp, bool pinMismatch) {
                          onRekeyReply(request, server, requestScreen, sent, sentCreds, resp,
                                       pinMismatch);
                      });
}

void WifiConnectionManager::probeHostAudio(const QString& id,
                                           const models::DiscoveredServer& server) {
    auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    http_->getCapabilities(
        server.ip, server.httpPort,
        [this, request = SessionRequest(conn)](const models::CapabilitiesDto& caps) {
            onCapabilitiesReply(request, caps);
        });
}

void WifiConnectionManager::onCapabilitiesReply(const SessionRequest& request,
                                                const models::CapabilitiesDto& caps) {
    auto* const conn = sessionTarget(request);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    if (!caps.reachable || caps.httpStatus < 200 || caps.httpStatus > 299) { return; }
    conn->setLastCapabilities(caps);
    conn->setMaxControllers(caps.maxControllers);
    const auto verdict = reducer::resolveHostControllerAudio(caps);
    conn->setHostControllerAudio(verdict.mic, verdict.speaker, verdict.hapticAudio);
    // Zero-config Wake-on-LAN MAC learning (WIN-25, D-101): persist the primary LAN MAC
    // advertised by /api/server/capabilities (falling back to the first valid macAddresses entry).
    QString learnedMac = caps.macAddress.trimmed();
    if (!dish::net::parseMacAddress(learnedMac.toStdString()).has_value()) {
        learnedMac.clear();
        for (const QString& candidate : caps.macAddresses) {
            const QString trimmed = candidate.trimmed();
            if (dish::net::parseMacAddress(trimmed.toStdString()).has_value()) {
                learnedMac = trimmed;
                break;
            }
        }
    }
    if (!learnedMac.isEmpty()) { rememberMacAddress(conn->id(), learnedMac); }
    // Ask for hostFeatures.screen once per session when a protocol 6+ host
    // first advertises host.screen.supported; a denial is settled and never
    // re-asked on this session.
    if (proto::settledSpeaksScreen(conn->settledProtocolVersion()) && conn->hostScreenSupported() &&
        !conn->screenGrantAsked()) {
        conn->setScreenGrant(true, false, QString());
        rekey(conn, conn->server());
    }
}

bool WifiConnectionManager::fetchScreenState(const QString& id, const QString& acceptLanguage,
                                             HTTPClient::ScreenStateCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreen(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                     [this, id, done = std::move(cb)](const models::ScreenStateDto& state) {
                         recordScreenStateSuccess(id, state);
                         if (done) { done(state); }
                     });
    return true;
}

bool WifiConnectionManager::postScreenAction(const QString& id, const QString& acceptLanguage,
                                             const models::ScreenPostDto& write,
                                             HTTPClient::ScreenStateCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postScreen(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage, write,
                      [this, id, done = std::move(cb)](const models::ScreenStateDto& state) {
                          recordScreenStateSuccess(id, state);
                          if (done) { done(state); }
                      });
    return true;
}

bool WifiConnectionManager::closeScreenApp(const QString& id, const QString& appId,
                                           const QString& acceptLanguage,
                                           HTTPClient::ScreenStateCb cb, bool force) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->deleteScreenApp(
        server.ip, server.httpPort, appId, deviceId_, creds->proof, acceptLanguage,
        [this, id, done = std::move(cb)](const models::ScreenStateDto& state) {
            recordScreenStateSuccess(id, state);
            if (done) { done(state); }
        },
        force);
    return true;
}

bool WifiConnectionManager::fetchScreenTargets(const QString& id, HTTPClient::ScreenTargetsCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenTargets(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenLibrary(const QString& id, const QString& acceptLanguage,
                                               const QString& ifNoneMatch,
                                               HTTPClient::ScreenLibraryCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenLibraryDto(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                               ifNoneMatch, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenAppArt(const QString& id, const QString& appId,
                                              const QString& variant, const QString& ifNoneMatch,
                                              HTTPClient::ArtReplyCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenAppArtVariant(server.ip, server.httpPort, appId, variant, deviceId_,
                                  creds->proof, ifNoneMatch, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenAppArtWithMeta(const QString& id, const QString& appId,
                                                      const QString& variant,
                                                      const QString& ifNoneMatch,
                                                      HTTPClient::ArtMetaReplyCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenAppArtVariantWithMeta(server.ip, server.httpPort, appId, variant, deviceId_,
                                          creds->proof, ifNoneMatch, std::move(cb));
    return true;
}

bool WifiConnectionManager::requestHostSleep(const QString& id, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postHostSleep(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenDisplays(const QString& id,
                                                HTTPClient::ScreenDisplaysCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenDisplays(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenStreams(const QString& id, HTTPClient::ScreenStreamsCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenStreams(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::createScreenStream(const QString& id, const QString& acceptLanguage,
                                               const models::ScreenStreamCreateDto& create,
                                               HTTPClient::ScreenStreamCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postScreenStream(
        server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage, create,
        [this, id, done = std::move(cb)](const models::ScreenStreamResponseDto& resp) {
            if (resp.screen.has_value()) { recordScreenStateSuccess(id, *resp.screen); }
            if (done) { done(resp); }
        });
    return true;
}

bool WifiConnectionManager::patchScreenStream(const QString& id, const QString& streamId,
                                              const QString& acceptLanguage,
                                              const models::ScreenStreamPatchDto& patch,
                                              HTTPClient::ScreenStreamCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->patchScreenStream(
        server.ip, server.httpPort, streamId, deviceId_, creds->proof, acceptLanguage, patch,
        [this, id, done = std::move(cb)](const models::ScreenStreamResponseDto& resp) {
            if (resp.screen.has_value()) { recordScreenStateSuccess(id, *resp.screen); }
            if (done) { done(resp); }
        });
    return true;
}

bool WifiConnectionManager::deleteScreenStream(const QString& id, const QString& streamId,
                                               const QString& acceptLanguage,
                                               HTTPClient::ScreenStateCb cb, bool stopApp) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->deleteScreenStream(
        server.ip, server.httpPort, streamId, deviceId_, creds->proof, acceptLanguage,
        [this, id, done = std::move(cb)](const models::ScreenStateDto& state) {
            if (state.epoch > 0U || !state.apps.isEmpty() || !state.video.on.isEmpty()) {
                recordScreenStateSuccess(id, state);
            }
            if (done) { done(state); }
        },
        stopApp);
    return true;
}

bool WifiConnectionManager::setScreenStreamInputPolicy(const QString& id, const QString& streamId,
                                                       const QString& inputPolicy,
                                                       const QString& acceptLanguage,
                                                       HTTPClient::ScreenStateCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postScreenStreamInputPolicy(
        server.ip, server.httpPort, streamId, inputPolicy, deviceId_, creds->proof, acceptLanguage,
        [this, id, done = std::move(cb)](const models::ScreenStateDto& state) {
            if (state.epoch > 0U || !state.apps.isEmpty() || !state.video.on.isEmpty()) {
                recordScreenStateSuccess(id, state);
            }
            if (done) { done(state); }
        });
    return true;
}

bool WifiConnectionManager::setScreenRosterPanicMute(const QString& id, bool paused,
                                                     const QString& acceptLanguage,
                                                     HTTPClient::ScreenStateCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postScreenRosterPanicMute(
        server.ip, server.httpPort, paused, deviceId_, creds->proof, acceptLanguage,
        [this, id, done = std::move(cb)](const models::ScreenStateDto& state) {
            if (state.epoch > 0U || !state.apps.isEmpty() || !state.video.on.isEmpty()) {
                recordScreenStateSuccess(id, state);
            }
            if (done) { done(state); }
        });
    return true;
}

bool WifiConnectionManager::postScreenOverlay(const QString& id,
                                              const models::ScreenOverlayPostDto& overlay,
                                              HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postScreenOverlay(server.ip, server.httpPort, overlay, deviceId_, creds->proof,
                             std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchConnectionDiagnostics(const QString& id, int timeoutMs,
                                                       HTTPClient::RawCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return false; }
    const bool live =
        conn->state() == SessionState::Live || conn->state() == SessionState::Faltering;
    const auto connId = conn->connectionId();
    if (!live || !connId.has_value()) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getConnectionDiagnostics(server.ip, server.httpPort, *connId, deviceId_, creds->proof,
                                    timeoutMs, std::move(cb));
    return true;
}

void WifiConnectionManager::syncSlotsBatch(const QString& id) {
    auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    // Re-PUT the full declarative controllers[] array in place on the existing
    // session socket so N auto-bound controllers converge in one round trip.
    rekey(conn, conn->server());
}

void WifiConnectionManager::syncSlot(const QString& id, const QString& slotId) {
    auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto descriptor = conn->descriptorFor(slotId);
    if (!descriptor.has_value()) { return; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto server = conn->server();
    http_->putController(server.ip, server.httpPort, *connId, deviceId_, creds->proof, *descriptor,
                         [this, request = SessionRequest(conn),
                          index = descriptor->ctrlIdx](const models::ControllerPutResponse& resp) {
                             onSlotReply(request, index, resp);
                         });
}

void WifiConnectionManager::onSlotReply(const SessionRequest& request, int ctrlIdx,
                                        const models::ControllerPutResponse& resp) {
    auto* const conn = sessionTarget(request);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    if (resp.unauthorized()) {
        onTerminalAuthFailure(conn, request.id, ConnectIntent::RetryAfterDeath);
        return;
    }
    if (!resp.controller || resp.controller->ctrlIdx != ctrlIdx) { return; }
    if (!conn->slotUnchangedSince(ctrlIdx, request.bindings)) { return; }
    conn->adoptEpoch(resp.epoch);
    conn->applyResults({*resp.controller});
    // A mouse-mode toggle needs a session PUT to recompute the grant.
    if (conn->wantsMouseControl() != conn->mouseControlGranted()) {
        reconcile(conn, conn->server());
    }
}

void WifiConnectionManager::deleteSlot(const QString& id, int ctrlIdx) {
    auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto server = conn->server();
    http_->deleteController(
        server.ip, server.httpPort, *connId, ctrlIdx, deviceId_, creds->proof,
        [this, request = SessionRequest(conn)](const models::ControllerPutResponse& resp) {
            onDeleteReply(request, resp);
        });
}

void WifiConnectionManager::onDeleteReply(const SessionRequest& request,
                                          const models::ControllerPutResponse& resp) {
    auto* const conn = sessionTarget(request);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    if (request.bindings != conn->slotRevision() || resp.error.has_value()) { return; }
    conn->adoptEpoch(resp.epoch);
}

void WifiConnectionManager::handleServerClose(WifiConnection* conn,
                                              const models::DiscoveredServer& server,
                                              std::uint8_t reason) {
    const QString id = conn->id();
    conn->setLastCloseReason(reason);
    switch (reducer::closeActionForReason(reason)) {
    case reducer::CloseAction::DropKeyRePair:
        // unpaired: trust revoked. The store first, as in onTerminalAuthFailure.
        store_->refuseKey(id);
        conn->markStale();
        break;
    case reducer::CloseAction::StayDown:
        // replaced (newer PUT owns the session) or kicked by host admin (DESK-EDGE-07,
        // PAD-3): preserve pairing keys and stay down with zero automatic retry loop.
        conn->markDisconnected();
        if (reason == proto::kCloseReasonKicked) {
            const QString displayName = server.name.isEmpty() ? conn->server().name : server.name;
            const QString label = displayName.isEmpty() ? id : displayName;
            emit sessionKicked(id, label);
            emit connectionEvent(
                {ConnectionEventKind::Error,
                 server,
                 {models::UserNoticeKind::DisconnectedOnHost, label.toStdString()}});
        }
        break;
    case reducer::CloseAction::RetryBackoff:
        // shutdown: transient, reconnect on the backoff curve.
        conn->markDisconnected();
        scheduleRetry(server, ConnectIntent::RetryAfterDeath);
        break;
    }
}

void WifiConnectionManager::scheduleRetry(const models::DiscoveredServer& server,
                                          ConnectIntent intent, reducer::TransportFailure failure) {
    if (intent == ConnectIntent::UserInitiated) { return; }
    const QString id = server.id();
    const int attempt = retryAttempts_.value(id, 0) + 1;
    retryAttempts_.insert(id, attempt);
    const auto delay = reducer::backoffDelayMs(attempt);
    logRetryCause(id, failure, attempt, delay);
    effects_.after(static_cast<int>(delay), retryScopeFor(id),
                   [this, id, server] { onRetryDue(id, server); });
}

void WifiConnectionManager::logRetryCause(const QString& id, reducer::TransportFailure failure,
                                          int attempt, std::int64_t delayMs) {
    const bool causeChanged = lastFailure_.value(id, reducer::TransportFailure::None) != failure;
    const auto delaySeconds = static_cast<long long>(delayMs / 1000);
    if (!causeChanged) {
        qCDebug(lcNet, "satellite %s: still %s; retry %d in %llds", qUtf8Printable(id),
                failureName(failure), attempt, delaySeconds);
        return;
    }
    lastFailure_.insert(id, failure);
    qCInfo(lcNet, "satellite %s: %s; retrying in %llds", qUtf8Printable(id), failureName(failure),
           delaySeconds);
}

void WifiConnectionManager::resetRetry(const QString& id) {
    retryAttempts_.remove(id);
    lastFailure_.remove(id);
}

void WifiConnectionManager::onRetryDue(const QString& id, const models::DiscoveredServer& server) {
    auto* c = connections_.value(id, nullptr);
    if (c == nullptr) { return; }
    // Retry only from a settled state: a user-driven reconnect or forget in
    // the interim moved it out, and clobbering that would fight the user.
    if (c->state() != SessionState::Idle && c->state() != SessionState::Stale) { return; }
    // Idempotent, and on completion it persists any new IP and re-runs
    // autoReconnectAll, so a box that moved DHCP leases reconnects on its own
    // without the user opening Manage and pressing Scan.
    startDiscovery();
    // The direct attempt below still runs, so a satellite discovery cannot
    // reach (mDNS and broadcast blocked on the segment) is not left waiting on
    // a scan that may find nothing.
    for (const auto& r : store_->remembered()) {
        if (r.id == id) {
            reconnectRemembered(r, ConnectIntent::RetryAfterDeath);
            return;
        }
    }
    connectTo(server, ConnectIntent::RetryAfterDeath);
}

QObject* WifiConnectionManager::retryScopeFor(const QString& id) {
    auto* scope = retryScopes_.value(id, nullptr);
    if (scope == nullptr) {
        scope = new QObject(this);
        retryScopes_.insert(id, scope);
    }
    return scope;
}

// A retry is armed with its satellite's scope as the timer's context, and Qt drops a single-shot
// whose context is gone, so deleting the scope cancels every retry still waiting under it.
void WifiConnectionManager::cancelPendingRetries(const QString& id) {
    delete retryScopes_.take(id);
}

void WifiConnectionManager::onTerminalAuthFailure(WifiConnection* conn, const QString& id,
                                                  ConnectIntent intent) {
    // 401 NOT_PAIRED / BAD_PROOF. Terminal by contract, so the retry curve stops
    // here rather than hammering a revoked device. The store first: markStale
    // sends every screen to ask it how the satellite stands with this device.
    store_->refuseKey(id);
    conn->markStale();
    resetRetry(id);
    emitErrorIfUserInitiated(intent, rePairMsg(), id);
}

void WifiConnectionManager::emitErrorIfUserInitiated(ConnectIntent intent,
                                                     const models::UserNotice& error,
                                                     const QString& serverId) {
    if (consumeCustomError(serverId, error)) { return; }
    if (intent != ConnectIntent::UserInitiated) { return; }
    emit connectionEvent(makeError(error));
}

void WifiConnectionManager::disconnect(const QString& id) {
    reconnectResolves_.remove(id);
    userDisconnected_.insert(id);
    closeSession(id);
}

void WifiConnectionManager::closeSession(const QString& id) {
    // First, since a silent retry that fired afterwards would dial the satellite straight back.
    // A death's own retry is scheduled after this call returns, so it survives.
    cancelPendingRetries(id);
    auto* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return; }
    const auto server = conn->server();
    const auto cid = conn->connectionId();
    const auto creds = credentialsFor(id);
    conn->markDisconnected();
    if (cid.has_value() && creds.has_value()) { releaseSession(server, *cid, creds->proof); }
}

void WifiConnectionManager::releaseSession(const models::DiscoveredServer& server,
                                           const QString& connectionId, const QString& proof) {
    ++goodbyesOut_;
    const QPointer<WifiConnectionManager> self(this);
    http_->deleteSession(server.ip, server.httpPort, connectionId, deviceId_, proof,
                         [self](int, bool, const QString&) {
                             if (self == nullptr) { return; }
                             if (--self->goodbyesOut_ == 0) { emit self->goodbyesSaid(); }
                         });
}

void WifiConnectionManager::handBackLateGrant(const models::DiscoveredServer& server,
                                              const models::SessionResponse& resp,
                                              const QString& proof) {
    if (resp.connectionId.has_value()) { releaseSession(server, *resp.connectionId, proof); }
}

void WifiConnectionManager::releaseUnusableGrant(WifiConnection* conn,
                                                 const models::DiscoveredServer& server,
                                                 const QString& connectionId, const QString& proof,
                                                 ConnectIntent intent) {
    conn->markDisconnected();
    releaseSession(server, connectionId, proof);
    emitErrorIfUserInitiated(intent, wireFailedMsg(), conn->id());
}

void WifiConnectionManager::forget(const QString& id) {
    // An approval request still aimed at this satellite would re-create it, keyed, when it lands.
    const bool anApprovalRequestAimsAtIt = reverseServer_.id() == id;
    if (anApprovalRequestAimsAtIt) { cancelReversePairing(); }
    if (pendingCustomProbe_.has_value() && pendingCustomProbe_->server.id() == id) {
        cancelCustomConnect();
    }
    transientCustomPairingIds_.remove(id);
    reconnectResolves_.remove(id);
    discoveredMisses_.erase(id.toStdString());
    lastSeenDiscovered_.remove(id);
    auto* conn = connections_.value(id, nullptr);
    QString forgottenIp;
    // Self-unpair BEFORE dropping the key, since the proof needs it. Otherwise a
    // forgotten dish leaves a paired ghost row on the satellite.
    if (conn != nullptr) {
        const auto server = conn->server();
        forgottenIp = server.ip;
        const auto creds = credentialsFor(id);
        if (creds.has_value()) {
            http_->unpair(server.ip, server.httpPort, deviceId_, creds->proof,
                          [](int, bool, const QString&) {});
        }
    }
    closeSession(id);
    store_->forget(id);
    resetRetry(id);
    userDisconnected_.remove(id);
    reconcileInFlight_.remove(id);
    if (auto* taken = connections_.take(id)) {
        taken->markDisconnected();
        taken->setReaper(nullptr);
        taken->deleteLater();
        emit poolChanged();
    }
    // The store drops a pin through the remembered row, and a satellite never remembered has
    // none: its pin, left by a handshake that never led to a key, would outlive the Forget.
    // Keep the pin if any sibling connection or remembered satellite still shares that IP.
    if (!forgottenIp.isEmpty() && !otherHostUsesIp(forgottenIp, id)) {
        store_->facade().pins().forget(forgottenIp);
    }
}

void WifiConnectionManager::reconnectRemembered(const models::RememberedWifi& row,
                                                ConnectIntent intent) {
    const QString& rowId = row.id;
    if (isHeld(rowId, intent)) { return; }
    const QString host = row.hostname.trimmed();
    if (host.isEmpty() || isIpLiteral(host.toStdString()) || !effects_.resolveHost) {
        connectTo(row.toDiscovered(), intent);
        return;
    }
    if (auto it = reconnectResolves_.find(rowId); it != reconnectResolves_.end()) {
        if (intent == ConnectIntent::UserInitiated) {
            it.value().intent = ConnectIntent::UserInitiated;
        }
        return;
    }
    const std::uint64_t token = ++reconnectResolveSeq_;
    reconnectResolves_.insert(rowId, PendingReconnectResolve{token, intent});
    effects_.resolveHost(host, this, [this, targetId = rowId, token](const QStringList& addresses) {
        const auto it = reconnectResolves_.find(targetId);
        if (it == reconnectResolves_.end() || it.value().token != token) { return; }
        const ConnectIntent effectiveIntent = it.value().intent;
        reconnectResolves_.erase(it);

        if (isHeld(targetId, effectiveIntent)) { return; }

        std::optional<models::RememberedWifi> current;
        for (const auto& r : store_->remembered()) {
            if (r.id == targetId) {
                current = r;
                break;
            }
        }
        if (!current.has_value()) { return; }

        auto* existing = connections_.value(targetId, nullptr);
        if (existing != nullptr && (existing->state() == SessionState::Live ||
                                    existing->state() == SessionState::Linking)) {
            return;
        }
        if (effectiveIntent == ConnectIntent::RetryAfterDeath &&
            (existing == nullptr || (existing->state() != SessionState::Idle &&
                                     existing->state() != SessionState::Stale))) {
            return;
        }

        std::vector<std::string> candidates;
        candidates.reserve(static_cast<std::size_t>(addresses.size()));
        for (const QString& addr : addresses) { candidates.push_back(addr.toStdString()); }
        const auto choice = pickPrivateIpv4ForSatellite(candidates);
        models::DiscoveredServer target = current->toDiscovered();
        const QString displayHost =
            current->hostname.trimmed().isEmpty() ? current->ip : current->hostname.trimmed();
        switch (choice.kind) {
        case ResolvedSatelliteHostKind::ValidPrivateIpv4: {
            const QString resolvedIp = QString::fromStdString(choice.ipv4);
            if (resolvedIp != current->ip) {
                const auto repoint = store_->repointRememberedAddress(targetId, resolvedIp);
                if (repoint.status == repository::RepointStatus::PinConflict ||
                    repoint.status == repository::RepointStatus::RowCollision) {
                    resetRetry(targetId);
                    if (existing != nullptr) {
                        existing->markDisconnected();
                        existing->setIdentityChanged(true);
                    }
                    emitErrorIfUserInitiated(effectiveIntent, identityChangedMsg(), targetId);
                    return;
                }
                if (repoint.ok() && repoint.row.has_value()) {
                    target = repoint.row->toDiscovered();
                    if (repoint.row->id != targetId) {
                        retireReplacedConnectionId(targetId);
                    } else if (existing != nullptr) {
                        existing->updateServer(target);
                    }
                }
            }
            break;
        }
        case ResolvedSatelliteHostKind::PublicOnly:
            resetRetry(targetId);
            if (existing != nullptr) { existing->markDisconnected(); }
            emitErrorIfUserInitiated(effectiveIntent, nonLocalMsg(displayHost), targetId);
            return;
        case ResolvedSatelliteHostKind::Ipv6Only:
            resetRetry(targetId);
            if (existing != nullptr) { existing->markDisconnected(); }
            emitErrorIfUserInitiated(effectiveIntent, ipv6OnlyHostMsg(displayHost), targetId);
            return;
        case ResolvedSatelliteHostKind::Unresolved:
            // Transient DNS outage (e.g., offline LAN / MagicDNS unreachable):
            // fall back cleanly to the last known private IPv4 address.
            break;
        }
        connectTo(target, effectiveIntent);
    });
}

void WifiConnectionManager::autoReconnectAll() {
    for (const auto& r : store_->remembered()) {
        auto* existing = connections_.value(r.id, nullptr);
        if (existing == nullptr || existing->state() != SessionState::Live) {
            reconnectRemembered(r, ConnectIntent::AutoReconnect);
        }
    }
}

QString WifiConnectionManager::macAddressFor(const QString& id) const {
    if (id.isEmpty()) { return {}; }
    auto validatedMac = [](const QString& raw) -> QString {
        const auto parsed = dish::net::parseMacAddress(raw.trimmed().toStdString());
        return parsed.has_value() ? QString::fromStdString(dish::net::formatMacAddress(*parsed))
                                  : QString{};
    };
    if (const auto* conn = connections_.value(id, nullptr)) {
        if (const QString mac = validatedMac(conn->server().macAddress); !mac.isEmpty()) {
            return mac;
        }
        if (const auto& caps = conn->lastCapabilities(); caps.has_value()) {
            if (const QString mac = validatedMac(caps->macAddress); !mac.isEmpty()) { return mac; }
            for (const QString& candidate : caps->macAddresses) {
                if (const QString mac = validatedMac(candidate); !mac.isEmpty()) { return mac; }
            }
        }
    }
    for (const auto& r : store_->remembered()) {
        if (r.id == id) {
            if (const QString mac = validatedMac(r.macAddress); !mac.isEmpty()) { return mac; }
        }
    }
    for (const auto& d : discovered_) {
        if (d.id() == id) {
            if (const QString mac = validatedMac(d.macAddress); !mac.isEmpty()) { return mac; }
        }
    }
    if (const auto it = lastSeenDiscovered_.constFind(id); it != lastSeenDiscovered_.constEnd()) {
        if (const QString mac = validatedMac(it->macAddress); !mac.isEmpty()) { return mac; }
    }
    return {};
}

void WifiConnectionManager::rememberMacAddress(const QString& id, const QString& macAddress) {
    if (id.isEmpty()) { return; }
    const auto parsed = dish::net::parseMacAddress(macAddress.trimmed().toStdString());
    if (!parsed.has_value()) { return; }
    const QString canonical = QString::fromStdString(dish::net::formatMacAddress(*parsed));

    bool changed = false;
    if (auto* conn = connections_.value(id, nullptr)) {
        auto srv = conn->server();
        if (srv.macAddress != canonical) {
            srv.macAddress = canonical;
            conn->updateServer(srv);
            changed = true;
        }
        if (isRemembered(id)) {
            bool storedMatches = false;
            for (const auto& r : store_->remembered()) {
                if (r.id == id && r.macAddress == canonical) {
                    storedMatches = true;
                    break;
                }
            }
            if (!storedMatches) {
                store_->remember(srv);
                changed = true;
            }
        }
    } else if (isRemembered(id)) {
        for (const auto& r : store_->remembered()) {
            if (r.id == id) {
                if (r.macAddress != canonical) {
                    auto srv = r.toDiscovered();
                    srv.macAddress = canonical;
                    store_->remember(srv);
                    changed = true;
                }
                break;
            }
        }
    }
    if (changed) { emit poolChanged(); }
}

void WifiConnectionManager::prepareForSleep() {
    asleep_ = true;
    cancelDiscovery();
    cancelCustomConnect();
    reconnectResolves_.clear();
    // Snapshot the keys: closeSession() fans out through poolChanged into the
    // hub's rebuild, which reshapes connections_ under a live iterator. Not
    // disconnect(): a sleep is not the user asking a satellite to stay down.
    const auto ids = connections_.keys();
    for (const auto& id : ids) { closeSession(id); }
}

void WifiConnectionManager::resumeFromSleep() {
    asleep_ = false;
    // A backoff curve armed before the suspend is measuring wall clock the
    // machine spent asleep, so the first attempt after a resume starts over.
    retryAttempts_.clear();
    lastFailure_.clear();
    // Rescan before reconnecting: a laptop that resumes on another network has
    // a stale remembered IP, and only discovery can relearn it.
    startDiscovery();
    autoReconnectAll();
}

} // namespace dish::net
