// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightManager.h"

#include "Network/MoonlightSession.h"
#include "core/net/HostAddress.h"
#include "core/net/IpLiterals.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "repository/MoonlightHostRepository.h"
#include "source/connection/NvstreamDiscovery.h"

#include <QFutureWatcher>
#include <QHostAddress>
#include <QHostInfo>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dish::net {

// Every command below is something a user pressed, so every path out of one says
// what happened. A command that returns without a word is undiagnosable from a
// log and invisible on screen, which is the same defect twice.
Q_LOGGING_CATEGORY(lcMoonlightManager, "dish.moonlight.manager")

namespace {
// How long a forget keeps a session alive for the /cancel it sent to be answered.
constexpr int kForgetCancelGraceMs = 10'000;

std::vector<reducer::DiscoveredHostKey>
moonlightSnapshot(const QList<MoonlightHostRow>& rows,
                  const std::function<std::optional<models::MoonlightHost>(const QString&)>& lookup) {
    std::vector<reducer::DiscoveredHostKey> out;
    out.reserve(static_cast<std::size_t>(rows.size()));
    for (const auto& r : rows) {
        const auto h = lookup(r.id);
        reducer::DiscoveredHostKey k;
        k.id = r.id.toStdString();
        k.name = r.name.toStdString();
        k.address = r.ip.toStdString();
        k.port = h.has_value() ? h->httpPort : models::kMoonlightHttpPort;
        k.reachable = r.discovered;
        k.paired = r.paired;
        k.auxPort = h.has_value() ? h->httpsPort : models::kMoonlightHttpsPort;
        out.push_back(std::move(k));
    }
    std::sort(out.begin(), out.end(),
              [](const reducer::DiscoveredHostKey& a, const reducer::DiscoveredHostKey& b) {
                  return std::tie(a.id, a.address, a.port, a.name, a.reachable, a.paired,
                                  a.auxPort) <
                         std::tie(b.id, b.address, b.port, b.name, b.reachable, b.paired,
                                  b.auxPort);
              });
    return out;
}
} // namespace

QString moonlightPhaseToken(moonlight::SessionPhase phase) {
    switch (phase) {
    case moonlight::SessionPhase::Idle:
        return QStringLiteral("idle");
    case moonlight::SessionPhase::Pairing:
        return QStringLiteral("pairing");
    case moonlight::SessionPhase::Paired:
        return QStringLiteral("paired");
    case moonlight::SessionPhase::Launching:
        return QStringLiteral("launching");
    case moonlight::SessionPhase::RtspHandshake:
    case moonlight::SessionPhase::ControlConnecting:
        return QStringLiteral("connecting");
    case moonlight::SessionPhase::Streaming:
        return QStringLiteral("streaming");
    case moonlight::SessionPhase::Faltering:
        return QStringLiteral("faltering");
    case moonlight::SessionPhase::Closed:
        return QStringLiteral("closed");
    case moonlight::SessionPhase::Failed:
        return QStringLiteral("failed");
    }
    return QStringLiteral("idle");
}

QString generateMoonlightPin() {
    // Four digits, uniform over 0000..9999, from the cryptographically seeded
    // generator rather than the arithmetic one.
    return QStringLiteral("%1").arg(QRandomGenerator::global()->bounded(10000), 4, 10,
                                    QLatin1Char('0'));
}

QList<MoonlightHostRow> mergeMoonlightRows(const QList<models::MoonlightHost>& remembered,
                                           const QList<models::MoonlightHost>& discovered,
                                           const QHash<QString, QString>& phaseTokensById) {
    QList<MoonlightHostRow> rows;
    QSet<QString> seen;

    auto rowFor = [&](const models::MoonlightHost& h, bool isDiscovered) {
        MoonlightHostRow r;
        r.id = h.id();
        r.name = h.name.isEmpty() ? h.ip : h.name;
        r.ip = h.ip;
        r.paired = h.paired;
        r.discovered = isDiscovered;
        r.phaseToken = phaseTokensById.value(r.id, QStringLiteral("idle"));
        r.appName = h.lastAppName;
        r.deviceType = h.deviceType;
        return r;
    };

    for (const auto& h : remembered) {
        rows.append(rowFor(h, false));
        seen.insert(h.id());
    }
    for (const auto& h : discovered) {
        // A discovered host already remembered is folded, not duplicated.
        if (seen.contains(h.id())) {
            for (auto& r : rows) {
                if (r.id == h.id()) { r.discovered = true; }
            }
            continue;
        }
        rows.append(rowFor(h, true));
        seen.insert(h.id());
    }
    return rows;
}

QList<models::MoonlightHost> mergeDiscoverySweep(const QList<models::MoonlightHost>& previous,
                                                 const QList<models::MoonlightHost>& found) {
    // Deliberately not a union. A sweep that answered is the truth about what is
    // on the network right now, so a host that really went away does leave the
    // list; only the answer that says nothing at all is refused.
    if (found.isEmpty()) { return previous; }
    return found;
}

MoonlightManager::MoonlightManager(std::shared_ptr<QSettings> settings, QObject* parent)
    : QObject(parent),
      repo_(std::make_unique<repository::MoonlightHostRepository>(std::move(settings))) {
    bindings_ = repo_->bindings();
}

MoonlightManager::~MoonlightManager() {
    cancelDiscovery();
    cancelCustomProbe();
    // Sessions are QObject children of this manager; Qt deletes them.
}

bool MoonlightManager::hasActiveSession() const {
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
        const auto* session = it.value();
        if (session != nullptr && moonlight::sessionAttemptInFlight(session->phase())) {
            return true;
        }
    }
    return false;
}

QList<MoonlightHostRow> MoonlightManager::hostRows() const {
    QHash<QString, QString> phaseTokens;
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
        if (it.value() != nullptr) {
            phaseTokens.insert(it.key(), moonlightPhaseToken(it.value()->phase()));
        }
    }
    return mergeMoonlightRows(repo_->hosts(), discovered_, phaseTokens);
}

void MoonlightManager::startDiscovery() {
    if (scanning_) { return; }
    scanning_ = true;
    ++scanGeneration_;
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    activeCancel_ = cancelToken;
    const std::uint64_t gen = scanGeneration_;
    emit scanningChanged();
    auto* watcher = new QFutureWatcher<QList<models::MoonlightHost>>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this,
                     [this, watcher, cancelToken, gen] {
                         const bool cancelled = cancelToken->load(std::memory_order_acquire) ||
                                                gen != scanGeneration_;
                         const QList<models::MoonlightHost> found =
                             cancelled ? QList<models::MoonlightHost>{} : watcher->result();
                         watcher->deleteLater();
                         if (cancelled) { return; }
                         applyDiscoverySweep(found);
                     });
    watcher->setFuture(QtConcurrent::run([cancelToken] {
        return NvstreamDiscovery::discover(NvstreamDiscovery::kDefaultTimeoutMs,
                                           cancelToken.get());
    }));
}

void MoonlightManager::cancelDiscovery() {
    if (activeCancel_) {
        activeCancel_->store(true, std::memory_order_release);
        activeCancel_.reset();
    }
    ++scanGeneration_;
    if (scanning_) {
        scanning_ = false;
        emit scanningChanged();
    }
}

void MoonlightManager::applyDiscoverySweep(const QList<models::MoonlightHost>& found) {
    const auto lookup = [this](const QString& id) { return hostById(id); };
    const auto prevSnapshot = moonlightSnapshot(hostRows(), lookup);

    std::vector<std::string> prevIds;
    prevIds.reserve(static_cast<std::size_t>(discovered_.size()));
    for (const auto& h : discovered_) { prevIds.push_back(h.id().toStdString()); }

    std::vector<std::string> foundIds;
    foundIds.reserve(static_cast<std::size_t>(found.size()));
    for (const auto& h : found) { foundIds.push_back(h.id().toStdString()); }

    const auto retained =
        reducer::retainedIdsAfterMissGrace(prevIds, foundIds, discoveredMisses_);
    QList<models::MoonlightHost> nextDiscovered = found;
    if (!retained.empty()) {
        std::unordered_set<std::string> retainedSet(retained.begin(), retained.end());
        for (const auto& prev : discovered_) {
            if (retainedSet.contains(prev.id().toStdString())) { nextDiscovered.append(prev); }
        }
    }
    if (found.isEmpty() && !nextDiscovered.isEmpty()) {
        qCWarning(lcMoonlightManager)
            << "scan: found nothing, keeping the" << nextDiscovered.size()
            << "host(s) in grace before pruning offline entries.";
    }

    discovered_ = std::move(nextDiscovered);
    activeCancel_.reset();
    scanning_ = false;
    const auto nextSnapshot = moonlightSnapshot(hostRows(), lookup);
    const bool listChanged = !reducer::hostSnapshotsEqual(prevSnapshot, nextSnapshot);
    qCInfo(lcMoonlightManager) << "scan: finished with" << discovered_.size()
                               << "host(s) in the discovered list";
    emit scanningChanged();
    if (listChanged) { emit hostsChanged(); }
}

bool MoonlightManager::addManualHost(const QString& ip, const QString& name) {
    const auto parsed = parseHostPort(ip.toStdString(), models::kMoonlightHttpPort);
    if (!parsed.has_value()) {
        qCWarning(lcMoonlightManager) << "add by address: refused invalid address" << ip;
        return false;
    }
    models::MoonlightHost h;
    h.ip = QString::fromStdString(parsed->host);
    h.httpPort = parsed->port;
    if (parsed->explicitPort && parsed->port != models::kMoonlightHttpPort && parsed->port > 5) {
        h.httpsPort = parsed->port - 5;
    }
    const QString trimmedName = name.trimmed();
    h.name = trimmedName.isEmpty() ? h.ip : trimmedName;
    qCInfo(lcMoonlightManager) << "add by address:" << h.id() << "remembered";
    repo_->rememberHost(h);
    emit hostsChanged();
    // AND THEN ASK IT. Typing an address is a question about a machine, and a row
    // that appears without ever having been spoken to can only report the memory
    // of the typing. The probe is what turns it into an answer, and it is the same
    // one entering either screen runs.
    probeHost(h.id());
    return true;
}

void MoonlightManager::cancelCustomProbe() { ++customProbeGeneration_; }

void MoonlightManager::setCustomProbeEffectsForTest(HostResolveFn resolveFn,
                                                    PlainServerInfoProbeFn probeFn) {
    customResolveHost_ = std::move(resolveFn);
    customServerInfoProbe_ = std::move(probeFn);
}

void MoonlightManager::probeCustomResolvedHost(std::uint64_t gen, const QString& resolvedIp,
                                             const QString& displayHost, int httpPort,
                                             int httpsPort, const QString& trimmedName,
                                             CustomProbeCb cb) {
    if (gen != customProbeGeneration_) { return; }

    auto onReply = [this, gen, resolvedIp, displayHost, httpPort, httpsPort, trimmedName,
                    callback = std::move(cb)](const MoonlightXmlResponse& r) {
        if (gen != customProbeGeneration_) { return; }
        if (!r.reachable || !r.ok()) {
            const QString msg =
                (r.reachable && !r.statusMessage.isEmpty())
                    ? r.statusMessage
                    : tr("Could not reach a Moonlight host at %1:%2. Check the address and try "
                         "again.")
                          .arg(displayHost)
                          .arg(httpPort);
            qCWarning(lcMoonlightManager)
                << "custom probe failed for" << resolvedIp << "port" << httpPort << ":" << msg;
            if (callback) { callback({false, false, {}, {}, msg}); }
            return;
        }

        models::MoonlightHost candidate;
        candidate.ip = resolvedIp;
        const QString id = candidate.id();
        const QString uid = r.value(QStringLiteral("uniqueid"));
        const QString advertisedName = r.value(QStringLiteral("hostname")).trimmed();

        models::MoonlightHost h;
        if (const auto existing = rememberedHost(id)) {
            h = *existing;
            if (!trimmedName.isEmpty()) {
                h.name = trimmedName;
            } else if (h.name.isEmpty()) {
                h.name = !advertisedName.isEmpty() ? advertisedName : displayHost;
            }
            if (h.uuid.isEmpty() && !uid.isEmpty()) { h.uuid = uid; }
        } else {
            h.ip = resolvedIp;
            h.httpPort = httpPort;
            h.httpsPort = httpsPort;
            h.uuid = uid;
            h.name = !trimmedName.isEmpty()
                         ? trimmedName
                         : (!advertisedName.isEmpty() ? advertisedName : displayHost);
        }

        repo_->rememberHost(h);
        const bool identityMoved = recordProbeIdentity(id, /*answered=*/true, uid);
        const bool asksTrust = !identityMoved && holdsPairing(id);
        if (asksTrust) {
            probes_[id].trustInFlight = true;
            refreshApps(id);
        }
        emit hostsChanged();

        const bool needsPairing = identityMoved || !holdsPairing(id);
        const QString label = h.name.isEmpty() ? h.ip : h.name;
        if (callback) { callback({true, needsPairing, id, label, {}}); }
    };

    if (customServerInfoProbe_) {
        customServerInfoProbe_(resolvedIp, httpPort, this, std::move(onReply));
        return;
    }

    if (customProbeHttp_ == nullptr) { customProbeHttp_ = new MoonlightHttpClient(this); }
    const QString uniqueId = repo_->getOrCreateUniqueId();
    customProbeHttp_->getHttp(resolvedIp, httpPort, QStringLiteral("/serverinfo"),
                              {{QStringLiteral("uniqueid"), uniqueId}},
                              MoonlightHttpClient::kPlainDeadlineMs, std::move(onReply));
}

void MoonlightManager::probeCustomHost(const QString& address, const QString& name,
                                       CustomProbeCb cb) {
    cancelCustomProbe();
    const std::uint64_t gen = customProbeGeneration_;
    const auto parsed = parseHostPort(address.toStdString(), models::kMoonlightHttpPort);
    if (!parsed.has_value()) {
        qCWarning(lcMoonlightManager) << "custom probe: refused invalid address" << address;
        if (cb) {
            cb({false, false, {}, {},
                tr("Enter a valid address or hostname, such as 192.168.1.20.")});
        }
        return;
    }

    const int httpPort = parsed->port;
    const int httpsPort =
        (parsed->explicitPort && parsed->port != models::kMoonlightHttpPort && parsed->port > 5)
            ? (parsed->port - 5)
            : models::kMoonlightHttpsPort;
    const QString hostQ = QString::fromStdString(parsed->host);
    const QString trimmedName = name.trimmed();

    if (isIpLiteral(parsed->host)) {
        probeCustomResolvedHost(gen, hostQ, hostQ, httpPort, httpsPort, trimmedName,
                                std::move(cb));
        return;
    }

    auto onResolved = [this, gen, hostQ, httpPort, httpsPort, trimmedName,
                       callback = std::move(cb)](const QStringList& addresses) mutable {
        if (gen != customProbeGeneration_) { return; }
        std::vector<std::string> candidates;
        candidates.reserve(static_cast<std::size_t>(addresses.size()));
        for (const QString& a : addresses) { candidates.push_back(a.toStdString()); }
        const auto picked = pickMoonlightResolvedAddress(candidates);
        if (!picked.has_value()) {
            if (callback) {
                callback({false, false, {}, {}, tr("Could not find %1 on your network.").arg(hostQ)});
            }
            return;
        }
        probeCustomResolvedHost(gen, QString::fromStdString(*picked), hostQ, httpPort, httpsPort,
                                trimmedName, std::move(callback));
    };

    if (customResolveHost_) {
        customResolveHost_(hostQ, this, std::move(onResolved));
        return;
    }

    QHostInfo::lookupHost(hostQ, this,
                          [done = std::move(onResolved)](const QHostInfo& info) mutable {
                              QStringList ips;
                              if (info.error() == QHostInfo::NoError) {
                                  const auto addrs = info.addresses();
                                  ips.reserve(addrs.size());
                                  for (const QHostAddress& a : addrs) { ips.append(a.toString()); }
                              }
                              done(ips);
                          });
}

std::optional<models::MoonlightHost> MoonlightManager::hostById(const QString& id) const {
    if (const auto remembered = rememberedHost(id)) { return remembered; }
    for (const auto& h : discovered_) {
        if (h.id() == id) { return h; }
    }
    return std::nullopt;
}

std::optional<models::MoonlightHost> MoonlightManager::rememberedHost(const QString& id) const {
    for (const auto& h : repo_->hosts()) {
        if (h.id() == id) { return h; }
    }
    return std::nullopt;
}

void MoonlightManager::rememberProvenTrust(const QString& id) {
    // CONFIRMING TRUST IS A PAIRING OUTCOME. A host that already holds our
    // certificate needs no PIN, but it must leave the client exactly where a
    // fresh five-phase pairing would: the record written and the row paired. A
    // client that only reports the trust it just proved can never write a host
    // down again once it has forgotten one, and every binding naming that host is
    // then one missed discovery sweep away from having no host at all.
    //
    // Only a MUTUAL-TLS answer counts. The plaintext PairStatus cannot: this
    // client sends the same fixed uniqueid every install does, so a 1 there says
    // some client with that id is paired and not that this one is.
    auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "trust:" << id << "proved itself but resolves to no host";
        return;
    }
    if (host->paired && rememberedHost(id).has_value()) { return; }
    host->paired = true;
    repo_->rememberHost(*host);
    qCInfo(lcMoonlightManager) << "trust:" << id
                               << "answered a mutual-TLS call, so its pairing is proven"
                               << "and is now remembered";
    emit hostsChanged();
}

// A host that accepted our /launch ran its verify callback against our certificate to do it, so
// reaching the handshake is the same proof the app list gives, and the second path a trust can be
// established on without anyone typing a PIN.
void MoonlightManager::onSessionPhaseChanged(const QString& id, MoonlightSession* session) {
    if (session->phase() == moonlight::SessionPhase::RtspHandshake) { rememberProvenTrust(id); }
    if (session->phase() == moonlight::SessionPhase::Streaming) { forgetTouchFramesOn(session); }
    emit sessionPhaseChanged(id);
    emit hostsChanged();
}

// The pairing that just landed is proof of trust on its own; nothing has to ask the host again to
// draw it.
void MoonlightManager::onSessionPairingFinished(const QString& id, bool ok) {
    auto& probe = probes_[id];
    probe.pairingActive = false;
    probe.pairingRefused = !ok;
    if (ok) {
        probe.answered = true;
        probe.timedOut = false;
        probe.mtlsVerified = true;
        probe.unauthorized = false;
        probe.uniqueIdChanged = false;
    }
    emit pairingFinished(id, ok);
    emit hostsChanged();
}

// A readable mutual-TLS reply IS the proof of trust: the host ran its verify callback and let us
// in, whatever a plaintext probe said about PairStatus.
void MoonlightManager::recordAppListProbe(const QString& id, const QStringList& ids, bool ok,
                                          bool unauthorized) {
    auto& probe = probes_[id];
    probe.trustInFlight = false;
    probe.appsInFlight = false;
    probe.appsFetched = ok;
    probe.appsFailed = !ok;
    probe.appCount = ok ? static_cast<int>(ids.size()) : 0;
    probe.unauthorized = unauthorized;
    if (ok) {
        probe.answered = true;
        probe.timedOut = false;
        probe.mtlsVerified = true;
        probe.appIds = ids;
    }
    if (unauthorized) { probe.mtlsVerified = false; }
}

// A pick the host no longer lists is the binding flow's to name (M22), never launched or replaced.
bool MoonlightManager::pickRemoved(const models::MoonlightHost& host) const {
    if (host.lastAppId.isEmpty()) { return false; }
    const auto probe = probes_.value(host.id());
    if (!probe.appsFetched) { return false; }
    return !probe.appIds.contains(host.lastAppId);
}

void MoonlightManager::launchPick(MoonlightSession* session, const models::MoonlightHost& host) {
    if (pickRemoved(host)) {
        qCWarning(lcMoonlightManager)
            << "launch:" << host.id() << "no longer lists" << host.lastAppId
            << "; nothing starts until another app is picked";
        return;
    }
    session->launch(appToLaunch(host));
}

void MoonlightManager::onSessionAppListReady(const QString& id, const QStringList& ids,
                                             const QStringList& titles, bool ok,
                                             bool unauthorized) {
    recordAppListProbe(id, ids, ok, unauthorized);
    // recordAppListProbe holds its reference into probes_ and this does not: the emit below runs
    // handlers, and one that probes some other host would insert into probes_ and leave that
    // reference dangling mid-update.
    if (ok) { rememberProvenTrust(id); }
    emit appListReady(id, ids, titles);
    emit hostsChanged();
}

QString MoonlightManager::appToLaunch(const models::MoonlightHost& host) const {
    if (!host.lastAppId.isEmpty()) { return host.lastAppId; }
    const QStringList listed = probes_.value(host.id()).appIds;
    return listed.isEmpty() ? QString() : listed.first();
}

// True when the host came back as a different host. The old pairing cannot work, and the user has
// to be told rather than shown a failure later.
bool MoonlightManager::recordProbeIdentity(const QString& id, bool answered,
                                           const QString& uniqueId) {
    auto& probe = probes_[id];
    probe.inFlight = false;
    probe.answered = answered;
    probe.timedOut = !answered;

    const auto known = rememberedHost(id);
    probe.uniqueIdChanged = answered && !uniqueId.isEmpty() && known.has_value() &&
                            !known->uuid.isEmpty() && known->uuid != uniqueId;
    if (probe.uniqueIdChanged) {
        qCWarning(lcMoonlightManager)
            << id << "answered with uniqueid" << uniqueId << "but was remembered as" << known->uuid
            << ": this is a different host and the old pairing is dead";
    }
    // Learned once and kept, or the comparison above has nothing to compare against and M8 can
    // never render. It is a witness and NOT the id: see MoonlightHost::id.
    if (answered && !uniqueId.isEmpty() && known.has_value() && known->uuid.isEmpty()) {
        auto learned = *known;
        learned.uuid = uniqueId;
        repo_->rememberHost(learned);
        qCInfo(lcMoonlightManager) << id << "identified itself as" << uniqueId;
    }
    return probe.uniqueIdChanged;
}

// THE PROBE IS ONLY HALF AN ANSWER, and the half it gives is about reachability. Whether this
// pairing still stands can only be asked over mutual TLS, so a host we hold one with is asked
// again on that route: without it the trust word is derived from a plaintext PairStatus that reads
// 0 on a live host for the device it is holding a pairing for, and a paired host can never render
// as paired. A host we hold nothing for is not asked, because that handshake is refused and we
// already know the answer.
void MoonlightManager::onSessionProbeFinished(const QString& id, bool answered,
                                              const QString& uniqueId) {
    const bool identityMoved = recordProbeIdentity(id, answered, uniqueId);
    // recordProbeIdentity holds its reference into probes_ and this does not: see
    // onSessionAppListReady.
    const bool asksTrust = answered && !identityMoved && holdsPairing(id);
    if (asksTrust) {
        probes_[id].trustInFlight = true;
        refreshApps(id);
    }
    emit hostsChanged();
}

// False when the client identity cannot be had, which is the one failure that makes every
// Moonlight command impossible and the one nobody would guess at from the outside.
const moonlight::Identity* MoonlightManager::ensureIdentity() {
    if (!identity_.has_value()) { identity_ = repo_->getOrCreateIdentity(); }
    if (identity_.has_value()) { return &identity_.value(); }
    qCCritical(lcMoonlightManager)
        << "no client identity: generating or loading the Moonlight certificate failed."
        << "Nothing can pair, probe or bind until that succeeds.";
    return nullptr;
}

// Each lambda exists only to bind the host id, which the signal does not carry.
void MoonlightManager::wireSession(const QString& id, MoonlightSession* session) {
    QObject::connect(session, &MoonlightSession::phaseChanged, this,
                     [this, id, session] { onSessionPhaseChanged(id, session); });
    QObject::connect(session, &MoonlightSession::pairingFinished, this,
                     [this, id](bool ok) { onSessionPairingFinished(id, ok); });
    QObject::connect(session, &MoonlightSession::rumbleReceived, this,
                     [this, id](int n, int lo, int hi) { emit rumbleReceived(id, n, lo, hi); });
    QObject::connect(
        session, &MoonlightSession::rgbLedReceived, this,
        [this, id](int n, int r, int g, int b) { emit rgbLedReceived(id, n, r, g, b); });
    QObject::connect(
        session, &MoonlightSession::appListReady, this,
        [this, id](const QStringList& ids, const QStringList& titles, bool ok, bool unauthorized) {
            onSessionAppListReady(id, ids, titles, ok, unauthorized);
        });
    QObject::connect(session, &MoonlightSession::probeFinished, this,
                     [this, id](bool answered, const QString& uniqueId) {
                         onSessionProbeFinished(id, answered, uniqueId);
                     });
}

MoonlightSession* MoonlightManager::ensureSession(const models::MoonlightHost& host) {
    const QString id = host.id();
    if (auto* existing = sessions_.value(id, nullptr)) { return existing; }
    const moonlight::Identity* identity = ensureIdentity();
    if (identity == nullptr) { return nullptr; }

    auto* session = new MoonlightSession(host, *identity, repo_.get(), this);
    sessions_.insert(id, session);
    wireSession(id, session);
    return session;
}

bool MoonlightManager::holdsPairing(const QString& id) const {
    const auto remembered = rememberedHost(id);
    return remembered.has_value() && remembered->paired && repo_->serverCert(id).has_value();
}

// "New code" is pressed while a pairing is already parked on the host waiting for a PIN nobody is
// going to type. Racing a second exchange against it would leave two chains reporting into one row.
//
// AND: a host that announced a new identity has already supplied the evidence. The pin we hold
// belongs to the host it replaced, so keeping it protects nothing and refuses phase 5 before the
// host ever answers, which leaves the user with no way back in from inside the app. Asking to pair
// again IS the decision to trust what this host presents next.
//
// Returns whether the identity moved, because the probe entry below has to record that it is no
// longer pending.
bool MoonlightManager::clearForNewPairing(const QString& id, MoonlightSession* session) {
    // Read, never held: cancelPairing and pair below both emit, and a handler that probes some
    // other host would insert into probes_ and invalidate a reference taken across the call.
    const bool wasPairing = probes_[id].pairingActive;
    const bool identityMoved = probes_[id].uniqueIdChanged || session->serverCertMismatch();

    if (wasPairing) {
        qCInfo(lcMoonlightManager)
            << "pair:" << id << "restarting; the previous attempt is dropped";
        session->cancelPairing();
    }
    if (identityMoved) {
        qCWarning(lcMoonlightManager)
            << "pair:" << id << "announced an identity that is not the remembered one;"
            << "dropping the pinned certificate so this pairing can pin the new one";
        repo_->clearServerCert(id);
        session->clearServerCertMismatch();
    }
    return identityMoved;
}

void MoonlightManager::pairHost(const QString& id, const QString& pin) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager)
            << "pair:" << id << "resolves to no host, remembered or found";
        emit pairingFinished(id, false);
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        qCWarning(lcMoonlightManager) << "pair:" << id << "has no session to pair through";
        emit pairingFinished(id, false);
        return;
    }

    const bool identityMoved = clearForNewPairing(id, session);
    qCInfo(lcMoonlightManager) << "pair:" << id << "starting the five HTTP phases";
    {
        auto& probe = probes_[id];
        probe.uniqueIdChanged = probe.uniqueIdChanged && !identityMoved;
        probe.pairingActive = true;
        probe.pairingRefused = false;
    }
    session->pair(pin);
    emit hostsChanged();
}

void MoonlightManager::cancelPairing(const QString& id) {
    auto* session = sessions_.value(id, nullptr);
    if (session != nullptr) {
        qCInfo(lcMoonlightManager) << "cancel pairing:" << id;
        session->cancelPairing();
    } else {
        qCDebug(lcMoonlightManager) << "cancel pairing:" << id << "carries no session";
    }
    // The section renders from these, and a cancel is not a refusal: clearing both
    // drops it back to whatever the last probe said about this host.
    const auto it = probes_.find(id);
    if (session != nullptr ||
        (it != probes_.end() && (it->pairingActive || it->pairingRefused))) {
        auto& probe = probes_[id];
        probe.pairingActive = false;
        probe.pairingRefused = false;
        emit hostsChanged();
    }
}

void MoonlightManager::probeHost(const QString& id) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "probe:" << id << "resolves to no host";
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        qCWarning(lcMoonlightManager) << "probe:" << id << "has no session to probe through";
        return;
    }
    auto& probe = probes_[id];
    if (probe.inFlight || probe.trustInFlight) {
        qCDebug(lcMoonlightManager) << "probe:" << id << "already in flight, not asking twice";
        return;
    }
    probe.inFlight = true;
    probe.answered = false;
    probe.timedOut = false;
    session->probe();
    emit hostsChanged();
}

void MoonlightManager::connectHost(const QString& id, const QString& appId) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "connect:" << id << "resolves to no host";
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        qCWarning(lcMoonlightManager) << "connect:" << id << "has no session to launch on";
        return;
    }
    // An explicit pick wins; otherwise what the user chose last, unless the host dropped it.
    if (!appId.isEmpty()) {
        session->launch(appId);
        return;
    }
    launchPick(session, *host);
}

void MoonlightManager::refreshApps(const QString& id) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "app list:" << id << "resolves to no host";
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        qCWarning(lcMoonlightManager) << "app list:" << id << "has no session to ask through";
        return;
    }
    auto& probe = probes_[id];
    probe.appsInFlight = true;
    probe.appsFetched = false;
    probe.appsFailed = false;
    probe.unauthorized = false;
    session->refreshApps();
    emit hostsChanged();
}

QString MoonlightManager::runningAppName(const QString& id) const {
    const auto host = hostById(id);
    return host.has_value() ? host->lastAppName : QString();
}

QString MoonlightManager::refusalMessage(const QString& id) const {
    auto* session = sessions_.value(id, nullptr);
    return session == nullptr ? QString() : session->failureMessage();
}

void MoonlightManager::setHostApp(const QString& id, const QString& appId, const QString& appName) {
    auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "app pick:" << id << "resolves to no host; not remembered";
        return;
    }
    host->lastAppId = appId;
    host->lastAppName = appName;
    repo_->rememberHost(*host);
    emit hostsChanged();
}

void MoonlightManager::setHostDeviceType(const QString& id, int deviceType) {
    auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager)
            << "type pick:" << id << "resolves to no host; not remembered";
        return;
    }
    host->deviceType = deviceType;
    repo_->rememberHost(*host);
    emit hostsChanged();
}

void MoonlightManager::disconnectHost(const QString& id) {
    auto* session = sessions_.value(id, nullptr);
    const bool pairingActive =
        probes_.value(id).pairingActive ||
        (session != nullptr && session->phase() == moonlight::SessionPhase::Pairing);
    if (pairingActive) {
        cancelPairing(id);
        if (session != nullptr) { session->quit(); }
        return;
    }
    const auto probeIt = probes_.find(id);
    if (probeIt != probes_.end() && (probeIt->appsInFlight || probeIt->trustInFlight)) {
        probeIt->appsInFlight = false;
        probeIt->trustInFlight = false;
        emit hostsChanged();
    }
    if (session != nullptr) {
        qCInfo(lcMoonlightManager) << "disconnect:" << id;
        session->quit();
        return;
    }
    qCDebug(lcMoonlightManager) << "disconnect:" << id
                                << "carries no session; nothing to tear down";
}

void MoonlightManager::cancelHostApp(const QString& id) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "quit session:" << id << "resolves to no host";
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        qCWarning(lcMoonlightManager) << "quit session:" << id << "has no session to ask through";
        return;
    }
    // A QUIT IS NOT JUST A MESSAGE TO THE HOST. Whatever is riding here comes
    // down with it, or the section goes on drawing a stream the host has been
    // told to close and the pads keep announcing themselves onto a wire that is
    // being pulled. The teardown carries the /cancel with it wherever the host
    // has an app of ours to close.
    //
    // A host running something for SOMEBODY ELSE is the other case, and the one
    // the binding flow offers this on: there is no session of ours at all, so the
    // bare /cancel is the whole of the action.
    if (moonlight::sessionAttemptInFlight(session->phase())) {
        qCInfo(lcMoonlightManager) << "quit session:" << id << "closing the session we started";
        session->quit();
    } else {
        qCInfo(lcMoonlightManager) << "quit session:" << id << "asking the host to close its app";
        session->cancelHostApp();
    }
    // A host answers /cancel with success whether or not anything was running, so the reply
    // proves nothing: only asking again says what the quit did.
    probeHost(id);
}

QStringList MoonlightManager::slotsRoutedTo(const QString& hostId) const {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    QStringList out;
    for (const auto& [slotId, route] : routes_) {
        if (route.hostId == hostId) { out.append(QString::fromStdString(slotId)); }
    }
    return out;
}

// STEP 1. The wire is cut first, and it is cut BEFORE the routes come off rather than after.
// Releasing the last pad is itself a teardown, the teardown sends /cancel over TLS, and that
// handshake runs the session's pin verifier: with the store still attached it would write the
// pinned certificate straight back over the forget below. Its replies also land on handlers that
// write probes_[id], and QHash::operator[] INSERTS, so one arriving mid-forget would re-create the
// cache for a host that no longer exists and the app-list handler would go on to remember its
// pairing as proved. Nothing after this returns can make this session speak into the store.
//
// Returns the session so the caller can retire it once everything below is done with it.
MoonlightSession* MoonlightManager::detachSessionFromStore(const QString& id) {
    MoonlightSession* session = sessions_.take(id);
    if (session == nullptr) { return nullptr; }
    QObject::disconnect(session, nullptr, this, nullptr);
    // A pairing parked on the host is waiting for a PIN for a host that will not exist when it
    // lands. Cancelling it here is what stops phase 5 completing into a forget and writing the
    // pairing back.
    session->cancelPairing();
    session->detachFromStore();
    return session;
}

// STEP 2. forwardReport reads the routing table on the input thread and dereferences the session it
// finds there, so a route left pointing at a session this forget is about to delete is a use after
// free on that thread. unbindSlot also sends each pad its farewell and tears the session down once
// the last one is off, which is what sends the /cancel while the credentials to authenticate it
// still exist.
void MoonlightManager::releaseRoutesAt(const QString& id) {
    for (const auto& slotId : slotsRoutedTo(id)) { unbindSlot(slotId); }
    padSlots_.remove(id);
}

// STEP 3. What we learned by asking this host goes with it: a host forgotten and added again is a
// stranger, not a paired one. A binding is an intent to drive THIS host, so forgetting the host
// retires it, or it would keep asking to be re-attached to a pairing that is gone.
void MoonlightManager::forgetLearnedState(const QString& id) {
    probes_.remove(id);
    repo_->forgetBindingsForHost(id);
    bindings_ = repo_->bindings();
}

// STEP 4. A host with no pad on it was never released in step 2, so this is what closes a session
// that was up without one. Already-closed is a no-op.
void MoonlightManager::retireSession(MoonlightSession* session) {
    if (session == nullptr) { return; }
    session->quit();
    if (!session->cancelInFlight()) {
        session->deleteLater();
        return;
    }
    // THE /cancel HAS TO LAND BEFORE THE SESSION GOES. Its client is a child of the session and
    // dies with it, and a request whose client dies is aborted, so deleting on the next turn of the
    // loop was deleting the quit it had just sent. The reply releases the object, or a bounded wait
    // does when a host never answers.
    QObject::connect(session, &MoonlightSession::cancelSettled, session, &QObject::deleteLater);
    QTimer::singleShot(kForgetCancelGraceMs, session, &QObject::deleteLater);
}

// The steps run in this order for the reasons each one carries, and in no other.
void MoonlightManager::forgetHost(const QString& id) {
    qCInfo(lcMoonlightManager) << "forget:" << id << "dropping every piece of state it owns";
    discoveredMisses_.erase(id.toStdString());
    MoonlightSession* session = detachSessionFromStore(id);
    releaseRoutesAt(id);
    forgetLearnedState(id);
    retireSession(session);
    repo_->forgetHost(id);
    emit hostsChanged();
}

std::optional<moonlight::SessionPhase> MoonlightManager::sessionPhase(const QString& id) const {
    if (auto* session = sessions_.value(id, nullptr)) { return session->phase(); }
    return std::nullopt;
}

QString MoonlightManager::serverAppVersion(const QString& id) const {
    if (auto* session = sessions_.value(id, nullptr)) { return session->serverAppVersion(); }
    return {};
}

// ── Per-slot input routing ──────────────────────────────────────────────────

moonlight::BindOutcome MoonlightManager::bindSlot(const QString& slotId, const QString& hostId,
                                                  int controllerType, bool hasRumble,
                                                  bool hasMotion, bool hasTouchpad, bool hasBattery,
                                                  bool hasLightbar) {
    const auto host = hostById(hostId);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager)
            << "bind:" << slotId << "names host" << hostId
            << "which resolves to nothing. The binding stays on file and takes effect"
            << "the next time that host is remembered or found.";
        return moonlight::BindOutcome::UnknownHost;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) { return moonlight::BindOutcome::NoIdentity; }

    // The type is THIS BINDING's pick with Auto already resolved, and the capabilities are that
    // type's ceiling intersected with the pad's real hardware, so the host is never told about
    // something that will not arrive.
    const auto arrival = moonlight::arrivalForBinding(controllerType, hasRumble, hasMotion,
                                                      hasTouchpad, hasBattery, hasLightbar);
    const bool touchReaches =
        moonlight::touchReachesHost(touchpadPickFor(hostId), hasTouchpad, arrival.type);
    if (const auto held = numberOnSession(slotId, session)) {
        readMotionSwitch(slotId);
        keepTouchReach(slotId, touchReaches);
        reannounceInPlace(slotId, *held, *session, arrival);
        // A session that is down is started again, as the first bind on a host starts one; one
        // that is up or on its way up reduces this to nothing.
        launchPick(session, *host);
        return moonlight::BindOutcome::Bound;
    }

    // Re-binding the same slot elsewhere releases the old assignment first.
    unbindSlot(slotId);

    const std::string key = slotId.toStdString();
    auto& padSet = padSlots_[hostId];
    // Read before the assignment: whether this pad has to bring the session up is
    // a question about the host as it was, not as it is about to be.
    const bool firstOnHost = moonlight::bindStartsSession(padSet);
    const auto number = padSet.assign(key);
    if (!number.has_value()) {
        qCWarning(lcMoonlightManager)
            << "bind:" << hostId << "already carries" << static_cast<int>(moonlight::kMaxPads)
            << "controllers, which is the protocol ceiling." << slotId << "was not routed.";
        return moonlight::BindOutcome::HostFull;
    }

    const bool userMotionOn = motionSwitchAllows(slotId);
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        // Named rather than braced-aggregate: the differ is default-constructed
        // on purpose (a fresh binding starts from "nothing is touching"), and a
        // positional init would have to spell that out to stay warning-clean.
        Route route;
        route.session = session;
        route.controllerNumber = *number;
        route.hostId = hostId;
        route.userMotionOn = userMotionOn;
        route.touchReaches = touchReaches;
        routes_[key] = std::move(route);
        anyBound_.store(true, std::memory_order_relaxed);
    }

    session->sendControllerArrival(*number, arrival.type, arrival.capabilities,
                                   moonlight::declaredButtonFlags(arrival.capabilities));

    qCInfo(lcMoonlightManager) << "bind:" << slotId << "->" << hostId << "as controller"
                               << static_cast<int>(*number) << "type"
                               << static_cast<int>(arrival.type)
                               << (firstOnHost ? "(starting the session)" : "(joining a session)");

    // The arrival is remembered and replayed when the stream comes up, so the
    // first pad may announce itself before there is a stream to announce on. A
    // later pad joins the session that is already running and sends no HTTP at
    // all: launch() reduces to nothing outside a phase that can start one.
    if (firstOnHost) { launchPick(session, *host); }
    return moonlight::BindOutcome::Bound;
}

void MoonlightManager::unbindSlot(const QString& slotId) {
    const std::string key = slotId.toStdString();
    Route route;
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        const auto it = routes_.find(key);
        if (it == routes_.end()) {
            qCDebug(lcMoonlightManager)
                << "unbind:" << slotId << "was not routed at a Moonlight host";
            return;
        }
        route = it->second;
        routes_.erase(it);
        anyBound_.store(!routes_.empty(), std::memory_order_relaxed);
    }

    auto& padSet = padSlots_[route.hostId];
    padSet.release(key);
    qCInfo(lcMoonlightManager) << "unbind:" << slotId << "left" << route.hostId << "as controller"
                               << static_cast<int>(route.controllerNumber) << "leaving"
                               << static_cast<int>(padSet.size()) << "on the host";

    // The unplug signal: one last CONTROLLER_MULTI naming this controller with
    // its bit already cleared from the active mask.
    if (route.session != nullptr) {
        moonlight::ControllerState farewell;
        farewell.controllerNumber = route.controllerNumber;
        farewell.activeGamepadMask = padSet.activeMask();
        route.session->sendControllerState(farewell);
        // And it stops being re-announced when the stream next comes up.
        route.session->forgetControllerArrival(route.controllerNumber);
        // The last pad off the host owns the teardown: a session nobody is bound
        // to is an app stranded on someone's desktop, and it is also what refuses
        // the next /launch.
        if (moonlight::unbindEndsSession(padSet)) { route.session->quit(); }
    }
}

std::optional<std::uint8_t>
MoonlightManager::numberOnSession(const QString& slotId, const MoonlightSession* session) const {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    const auto it = routes_.find(slotId.toStdString());
    if (it == routes_.end() || it->second.session != session) { return std::nullopt; }
    return it->second.controllerNumber;
}

// The pad the host builds next holds no contact, so the next frame is diffed from nothing.
void MoonlightManager::forgetTouchFrame(const QString& slotId) {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    const auto it = routes_.find(slotId.toStdString());
    if (it != routes_.end()) { it->second.touchDiffer.reset(); }
}

// A stream that comes up has the host build every pad on it afresh, holding no contact.
void MoonlightManager::forgetTouchFramesOn(const MoonlightSession* session) {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    for (auto& entry : routes_) {
        if (entry.second.session == session) { entry.second.touchDiffer.reset(); }
    }
}

// Unbinding and binding again would release the number, and the LAST pad off a live session
// closes the app the user is playing. So the pad keeps its number and is replugged only where the
// host would build another pad for what the binding now asks.
void MoonlightManager::reannounceInPlace(const QString& slotId, std::uint8_t number,
                                         MoonlightSession& session,
                                         const moonlight::AnnouncedPad& wanted) {
    const auto held = session.announcedPad(number);
    const bool anotherPad = !held.has_value() || moonlight::hostBuildsAnotherPad(*held, wanted);
    if (!anotherPad) {
        qCInfo(lcMoonlightManager)
            << "bind:" << slotId << "already rides" << session.host().id() << "as controller"
            << static_cast<int>(number) << "as the pad it asks for";
        return;
    }
    qCInfo(lcMoonlightManager) << "bind:" << slotId << "stays controller"
                               << static_cast<int>(number) << "on" << session.host().id()
                               << "and is replugged as type" << static_cast<int>(wanted.type);
    forgetTouchFrame(slotId);
    session.sendControllerReplug(number, wanted.type, wanted.capabilities,
                                 moonlight::declaredButtonFlags(wanted.capabilities));
}

int MoonlightManager::boundSlotCount(const QString& hostId) const {
    const auto it = padSlots_.constFind(hostId);
    return it == padSlots_.constEnd() ? 0 : static_cast<int>(it->size());
}

QList<models::MoonlightBinding> MoonlightManager::bindings() const { return bindings_; }

std::optional<models::MoonlightBinding> MoonlightManager::binding(const QString& slotId) const {
    for (const auto& b : bindings_) {
        if (b.slotId == slotId) { return b; }
    }
    return std::nullopt;
}

void MoonlightManager::rememberBinding(const models::MoonlightBinding& binding) {
    if (!binding.isValid()) {
        qCWarning(lcMoonlightManager) << "binding: refused a record naming slot" << binding.slotId
                                      << "and host" << binding.hostId << "; both are required";
        return;
    }
    // THE HOST GOES WITH IT. A host that only exists in the discovery sweep is
    // gone the moment this process ends, so the binding would come back to an id
    // nothing resolves and sit dormant until the next scan happened to find that
    // host again. Pairing is NOT the condition: a binding is a durable intent and
    // a host nobody has paired yet is a perfectly good thing to intend to drive.
    if (!rememberedHost(binding.hostId).has_value()) {
        if (const auto host = hostById(binding.hostId)) {
            qCInfo(lcMoonlightManager)
                << "binding: remembering host" << binding.hostId << "because a binding names it";
            repo_->rememberHost(*host);
        } else {
            qCWarning(lcMoonlightManager)
                << "binding:" << binding.slotId << "names host" << binding.hostId
                << "which resolves to nothing, so it cannot be remembered with the binding";
        }
    }
    qCInfo(lcMoonlightManager) << "binding:" << binding.slotId << "->" << binding.hostId << "type"
                               << binding.controllerType << "remembered";
    repo_->rememberBinding(binding);
    bindings_ = repo_->bindings();
    emit hostsChanged();
}

void MoonlightManager::forgetBinding(const QString& slotId) {
    if (!binding(slotId).has_value()) {
        qCDebug(lcMoonlightManager) << "binding:" << slotId << "had none to forget";
        return;
    }
    qCInfo(lcMoonlightManager) << "binding:" << slotId << "forgotten";
    repo_->forgetBinding(slotId);
    bindings_ = repo_->bindings();
    emit hostsChanged();
}

moonlight::SessionUiInputs MoonlightManager::sessionUiInputs(const QString& hostId,
                                                             const QString& slotId) const {
    moonlight::SessionUiInputs in;
    const auto probe = probes_.value(hostId);
    // A probe whose mutual-TLS half is still out has answered only that the host is there.
    in.probeInFlight = probe.inFlight || probe.trustInFlight;
    in.probeAnswered = probe.answered && !probe.trustInFlight;
    in.probeTimedOut = probe.timedOut;
    // ONLY a mutual-TLS answer. A plaintext PairStatus is not an answer about
    // pairing at all: the live Sunshine host reports 0 over plaintext to the very
    // uniqueid it holds a pairing for, so folding it in here would make the word
    // depend on which host implementation the user happened to own.
    in.hostPairStatus = probe.mtlsVerified;
    in.uniqueIdChanged = probe.uniqueIdChanged;
    in.pairingActive = probe.pairingActive;
    in.pairingRefused = probe.pairingRefused;
    in.appsInFlight = probe.appsInFlight;
    in.appsFetched = probe.appsFetched;
    in.appsFailed = probe.appsFailed;
    in.appCount = probe.appCount;
    if (const auto remembered = rememberedHost(hostId)) {
        in.pickRemoved = pickRemoved(*remembered);
    }
    in.pairingHeld = holdsPairing(hostId);
    in.boundControllers = boundSlotCount(hostId);
    // A host that answers the plaintext probe but hands the mutual-TLS list back
    // a 401 has forgotten this device whatever its PairStatus said.
    in.unauthorized = probe.unauthorized;

    if (auto* session = sessions_.value(hostId, nullptr)) {
        in.serverCertChanged = session->serverCertMismatch();
        const moonlight::SessionState state{session->phase(), session->failure()};
        in.outcome = moonlight::sessionOutcomeFor(state);
        in.sessionLive = in.outcome == moonlight::SessionOutcome::Live;
        // This binding rides that session only once its pad is actually routed
        // to this host; until then it is a binding that WOULD join one.
        in.bindingLive = in.sessionLive && !slotId.isEmpty() && boundHostFor(slotId) == hostId;
    }
    return in;
}

QString MoonlightManager::boundHostFor(const QString& slotId) const {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    const auto it = routes_.find(slotId.toStdString());
    return it == routes_.end() ? QString() : it->second.hostId;
}

QString MoonlightManager::slotForController(const QString& hostId, int controllerNumber) const {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    for (const auto& [slotId, route] : routes_) {
        if (route.hostId == hostId && route.controllerNumber == controllerNumber) {
            return QString::fromStdString(slotId);
        }
    }
    return {};
}

void MoonlightManager::forwardReport(const std::string& slotId, std::uint16_t buttons,
                                     std::uint8_t lt, std::uint8_t rt, std::int16_t lx,
                                     std::int16_t ly, std::int16_t rx, std::int16_t ry) {
    if (!anyBound_.load(std::memory_order_relaxed)) { return; }
    moonlight::ControllerState state;
    // The processor's button word is XUSB, which is bit-for-bit the layout
    // Moonlight's low 16 button flags use (pinned by a unit test), so the fold
    // is the identity — minus the Satellite-only mic-mute state bit, which a
    // Direct-claimed DualSense's decoder folds into the word and a GameStream
    // host must never see.
    state.buttonFlags = moonlight::sanitizeButtonFlags(buttons);
    state.leftTrigger = lt;
    state.rightTrigger = rt;
    state.leftStickX = lx;
    state.leftStickY = ly;
    state.rightStickX = rx;
    state.rightStickY = ry;
    MoonlightSession* session = nullptr;
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        const auto it = routes_.find(slotId);
        if (it == routes_.end()) { return; }
        session = it->second.session;
        state.controllerNumber = it->second.controllerNumber;
        state.activeGamepadMask = activeMaskLocked(it->second);
        // The touchpad click is a button in this frame, held from frame to frame
        // until the touch stream says it lifted.
        state.buttonFlags2 = moonlight::touchpadClickFlags2(it->second.clickHeld);
        it->second.lastFrame = state;
    }
    if (session != nullptr) { session->sendControllerState(state); }
}

std::uint16_t MoonlightManager::activeMaskLocked(const Route& route) const {
    const auto padIt = padSlots_.constFind(route.hostId);
    if (padIt == padSlots_.constEnd()) {
        return static_cast<std::uint16_t>(1U << route.controllerNumber);
    }
    return padIt->activeMask();
}

void MoonlightManager::forwardMotion(const std::string& slotId, std::int16_t gyroX,
                                     std::int16_t gyroY, std::int16_t gyroZ, std::int16_t accelX,
                                     std::int16_t accelY, std::int16_t accelZ) {
    if (!anyBound_.load(std::memory_order_relaxed)) { return; }
    MoonlightSession* session = nullptr;
    std::uint8_t number = 0;
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        const auto it = routes_.find(slotId);
        if (it == routes_.end() || !it->second.userMotionOn) { return; }
        session = it->second.session;
        number = it->second.controllerNumber;
    }
    if (session == nullptr) { return; }
    // The wire carries floats in the sensors' natural units and the sources hand
    // us the satellite's fixed-point scaling, so convert through the one owner
    // of that translation. Accel in particular is metres per second squared on
    // this wire, not g: the gravity factor is not decoration.
    //
    // The send is subscription-gated inside the session, so an unasked-for
    // stream costs nothing beyond this conversion.
    session->sendControllerMotion(number, moonlight::kMotionGyro, moonlight::gyroDegS(gyroX),
                                  moonlight::gyroDegS(gyroY), moonlight::gyroDegS(gyroZ));
    session->sendControllerMotion(number, moonlight::kMotionAccel, moonlight::accelMs2(accelX),
                                  moonlight::accelMs2(accelY), moonlight::accelMs2(accelZ));
}

void MoonlightManager::forwardTouch(const std::string& slotId, bool finger0Active,
                                    std::uint8_t finger0Id, std::int16_t finger0X,
                                    std::int16_t finger0Y, bool finger1Active,
                                    std::uint8_t finger1Id, std::int16_t finger1X,
                                    std::int16_t finger1Y, bool buttonPressed) {
    if (!anyBound_.load(std::memory_order_relaxed)) { return; }
    MoonlightSession* session = nullptr;
    std::uint8_t number = 0;
    std::optional<moonlight::ControllerState> clickFrame;
    std::vector<moonlight::TouchEvent> events;
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        const auto it = routes_.find(slotId);
        if (it == routes_.end()) { return; }
        session = it->second.session;
        number = it->second.controllerNumber;
        clickFrame = clickEdgeLocked(it->second, buttonPressed);
        // Diffed under the route lock, because the differ IS the route's state:
        // two threads diffing the same pad would each see the other's frame as
        // the previous one and emit crossed DOWN/UP pairs.
        moonlight::TouchFinger f0;
        f0.active = finger0Active;
        f0.id = finger0Id;
        f0.x = moonlight::touchNorm(finger0X);
        f0.y = moonlight::touchNorm(finger0Y);
        moonlight::TouchFinger f1;
        f1.active = finger1Active;
        f1.id = finger1Id;
        f1.x = moonlight::touchNorm(finger1X);
        f1.y = moonlight::touchNorm(finger1Y);
        // A pad whose touches do not reach the host is diffed against nothing touching, which
        // lifts a contact the host still holds and sends nothing after it.
        const moonlight::TouchFinger nothing;
        events = it->second.touchReaches ? it->second.touchDiffer.diff(f0, f1)
                                         : it->second.touchDiffer.diff(nothing, nothing);
    }
    if (session == nullptr) { return; }
    // The click first: it is a button in the pad frame, which the host reads before the finger
    // that made it.
    if (clickFrame.has_value()) { session->sendControllerState(*clickFrame); }
    for (const auto& event : events) { session->sendControllerTouch(number, event); }
}

std::optional<moonlight::ControllerState> MoonlightManager::clickEdgeLocked(Route& route,
                                                                            bool buttonPressed) {
    const bool clickHeld = buttonPressed && route.touchReaches;
    if (clickHeld == route.clickHeld) { return std::nullopt; }
    route.clickHeld = clickHeld;
    // The frame the pad last sent, at rest before it has sent one, under the mask the host holds
    // now: a mask from an earlier frame could unplug a pad that joined since.
    route.lastFrame.controllerNumber = route.controllerNumber;
    route.lastFrame.activeGamepadMask = activeMaskLocked(route);
    route.lastFrame.buttonFlags2 = moonlight::touchpadClickFlags2(clickHeld);
    return route.lastFrame;
}

void MoonlightManager::forwardBattery(const std::string& slotId, std::uint8_t level,
                                      std::uint8_t satelliteStatus) {
    if (!anyBound_.load(std::memory_order_relaxed)) { return; }
    MoonlightSession* session = nullptr;
    std::uint8_t number = 0;
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        const auto it = routes_.find(slotId);
        if (it == routes_.end()) { return; }
        session = it->second.session;
        number = it->second.controllerNumber;
    }
    if (session == nullptr) { return; }
    session->sendControllerBattery(
        number, moonlight::batteryStateFromSatelliteStatus(satelliteStatus), level);
}

void MoonlightManager::setMotionSwitch(MotionSwitch motionSwitch) {
    motionSwitch_ = std::move(motionSwitch);
}

void MoonlightManager::setTouchpadPick(TouchpadPick touchpadPick) {
    touchpadPick_ = std::move(touchpadPick);
}

std::optional<std::string> MoonlightManager::touchpadPickFor(const QString& hostId) const {
    if (!touchpadPick_) { return std::nullopt; }
    return touchpadPick_(hostId);
}

void MoonlightManager::keepTouchReach(const QString& slotId, bool touchReaches) {
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    const auto it = routes_.find(slotId.toStdString());
    if (it != routes_.end()) { it->second.touchReaches = touchReaches; }
}

void MoonlightManager::refreshMotionSwitches() {
    QStringList routed;
    {
        std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
        for (const auto& entry : routes_) { routed.append(QString::fromStdString(entry.first)); }
    }
    for (const auto& slotId : routed) { readMotionSwitch(slotId); }
}

bool MoonlightManager::motionSwitchAllows(const QString& slotId) const {
    return !motionSwitch_ || motionSwitch_(slotId);
}

// Asked outside routeMtx_, because the switch reads a store the input thread must never wait on.
void MoonlightManager::readMotionSwitch(const QString& slotId) {
    const bool on = motionSwitchAllows(slotId);
    std::lock_guard<thread::TrackedMutex> lock(routeMtx_);
    const auto it = routes_.find(slotId.toStdString());
    if (it != routes_.end()) { it->second.userMotionOn = on; }
}

} // namespace dish::net
