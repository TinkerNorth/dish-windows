// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightManager.h"

#include "Network/MoonlightControlChannel.h"
#include "Network/MoonlightSession.h"
#include "source/net/HostAddressParser.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "repository/MoonlightHostRepository.h"
#include "source/connection/NvstreamDiscovery.h"
#include "source/connection/PunktfunkDiscovery.h"

#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <limits>
#include <thread>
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

std::vector<reducer::DiscoveredHostKey> moonlightSnapshot(
    const QList<MoonlightHostRow>& rows,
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
                                  a.auxPort) < std::tie(b.id, b.address, b.port, b.name,
                                                        b.reachable, b.paired, b.auxPort);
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
    // Four digits, uniform over 0000..9999, from the OS CSPRNG.
    return QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(10000), 4, 10,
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
        r.vendorToken = h.vendorToken;
        r.macAddress = h.macAddress;
        r.maxControllers = h.maxControllers;
        r.supportsOtpPairing = h.supportsOtpPairing;
        r.viewOnlyPermission = h.viewOnlyPermission;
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

void MoonlightHotRoute::forwardReport(std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                                      std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                      std::int16_t ry) noexcept {
    if (!active.load(std::memory_order_acquire) || !streaming ||
        !streaming->load(std::memory_order_acquire) || !control) {
        return;
    }
    moonlight::ControllerState state;
    state.controllerNumber = controllerNumber;
    state.activeGamepadMask = activeGamepadMask.load(std::memory_order_acquire);
    state.buttonFlags = moonlight::sanitizeButtonFlags(buttons);
    state.buttonFlags2 = moonlight::touchpadClickFlags2(clickHeld);
    state.leftTrigger = lt;
    state.rightTrigger = rt;
    state.leftStickX = lx;
    state.leftStickY = ly;
    state.rightStickX = rx;
    state.rightStickY = ry;
    lastFrame = state;
    control->sendControllerState(state);
}

void MoonlightHotRoute::forwardMotion(std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
                                      std::int16_t accelX, std::int16_t accelY,
                                      std::int16_t accelZ) noexcept {
    if (!active.load(std::memory_order_acquire) || !userMotionOn.load(std::memory_order_acquire) ||
        !streaming || !streaming->load(std::memory_order_acquire) || !control || !motionGate) {
        return;
    }
    const auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    if (motionGate->shouldSend(controllerNumber, moonlight::kMotionGyro, nowUs)) {
        control->sendControllerMotion(controllerNumber, moonlight::kMotionGyro,
                                      moonlight::gyroDegS(gyroX), moonlight::gyroDegS(gyroY),
                                      moonlight::gyroDegS(gyroZ));
    }
    if (motionGate->shouldSend(controllerNumber, moonlight::kMotionAccel, nowUs)) {
        control->sendControllerMotion(controllerNumber, moonlight::kMotionAccel,
                                      moonlight::accelMs2(accelX), moonlight::accelMs2(accelY),
                                      moonlight::accelMs2(accelZ));
    }
}

void MoonlightHotRoute::forwardBattery(std::uint8_t level, std::uint8_t satelliteStatus) noexcept {
    if (!active.load(std::memory_order_acquire) || !streaming ||
        !streaming->load(std::memory_order_acquire) || !control) {
        return;
    }
    control->sendControllerBattery(
        controllerNumber, moonlight::batteryStateFromSatelliteStatus(satelliteStatus), level);
}

void MoonlightHotRoute::forwardTouch(bool finger0Active, std::uint8_t finger0Id,
                                     std::int16_t finger0X, std::int16_t finger0Y,
                                     bool finger1Active, std::uint8_t finger1Id,
                                     std::int16_t finger1X, std::int16_t finger1Y,
                                     bool buttonPressed) noexcept {
    if (!active.load(std::memory_order_acquire) || !streaming ||
        !streaming->load(std::memory_order_acquire) || !control) {
        return;
    }
    const std::uint64_t resetEpoch = touchResetEpoch.load(std::memory_order_acquire);
    if (resetEpoch != seenTouchResetEpoch) {
        touchDiffer.reset();
        seenTouchResetEpoch = resetEpoch;
    }
    const bool reaches = touchReaches.load(std::memory_order_acquire);
    const bool nextClick = buttonPressed && reaches;
    if (nextClick != clickHeld) {
        clickHeld = nextClick;
        lastFrame.controllerNumber = controllerNumber;
        lastFrame.activeGamepadMask = activeGamepadMask.load(std::memory_order_acquire);
        lastFrame.buttonFlags2 = moonlight::touchpadClickFlags2(clickHeld);
        control->sendControllerState(lastFrame);
    }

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
    const moonlight::TouchFinger nothing;
    std::array<moonlight::TouchEvent, 4> events{};
    const std::size_t count = reaches ? touchDiffer.diffInto(f0, f1, events)
                                      : touchDiffer.diffInto(nothing, nothing, events);
    for (std::size_t i = 0; i < count; ++i) {
        control->sendControllerTouch(controllerNumber, events[i].eventType, events[i].pointerId,
                                     events[i].x, events[i].y, events[i].pressure);
    }
}

MoonlightManager::MoonlightManager(std::shared_ptr<QSettings> settings, QObject* parent)
    : MoonlightManager(std::move(settings), &MoonlightManager::scanLan, parent) {}

MoonlightManager::MoonlightManager(std::shared_ptr<QSettings> settings, ScanFn scan,
                                   QObject* parent)
    : MoonlightManager(std::move(settings), std::move(scan), nullptr, parent) {}

MoonlightManager::MoonlightManager(std::shared_ptr<QSettings> settings, ScanFn scan,
                                   std::shared_ptr<repository::InstallIdentity> identity,
                                   QObject* parent)
    : QObject(parent), repo_(std::make_unique<repository::MoonlightHostRepository>(
                           std::move(settings), nullptr, std::move(identity))),
      scan_(std::move(scan)) {
    repo_->dropPadNumbers();
    bindings_ = repo_->bindings();
}

MoonlightManager::~MoonlightManager() {
    cancelDiscovery();
    cancelCustomProbe();
    publishedTable_.store(nullptr, std::memory_order_seq_cst);
    routesGrace_.waitQuiescent();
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
    QList<MoonlightHostRow> rows = mergeMoonlightRows(repo_->hosts(), discovered_, phaseTokens);
    for (auto& row : rows) { row.probeAnswered = probes_.value(row.id).answered; }
    return rows;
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
                         const bool cancelled =
                             cancelToken->load(std::memory_order_acquire) || gen != scanGeneration_;
                         const QList<models::MoonlightHost> found =
                             cancelled ? QList<models::MoonlightHost>{} : watcher->result();
                         watcher->deleteLater();
                         if (cancelled) { return; }
                         applyDiscoverySweep(found);
                     });
    watcher->setFuture(
        QtConcurrent::run([scan = scan_, cancelToken] { return scan(cancelToken.get()); }));
}

QList<models::MoonlightHost> MoonlightManager::scanLan(const std::atomic<bool>* cancelled) {
    // Discover both _nvstream._tcp and _punktfunk._udp concurrently in one sweep.
    auto nvFuture = QtConcurrent::run([cancelled] {
        return NvstreamDiscovery::discover(NvstreamDiscovery::kDefaultTimeoutMs, cancelled);
    });
    QList<models::MoonlightHost> merged =
        PunktfunkDiscovery::discover(PunktfunkDiscovery::kDefaultTimeoutMs, cancelled);
    QSet<QString> seenIps;
    for (const auto& h : merged) { seenIps.insert(h.ip); }
    for (const auto& h : nvFuture.result()) {
        if (!seenIps.contains(h.ip)) {
            seenIps.insert(h.ip);
            merged.append(h);
        }
    }
    return merged;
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

    const auto retained = reducer::retainedIdsAfterMissGrace(prevIds, foundIds, discoveredMisses_);
    QList<models::MoonlightHost> nextDiscovered = found;
    if (!retained.empty()) {
        std::unordered_set<std::string> retainedSet(retained.begin(), retained.end());
        for (const auto& prev : discovered_) {
            if (retainedSet.contains(prev.id().toStdString())) { nextDiscovered.append(prev); }
        }
    }
    if (found.isEmpty() && !nextDiscovered.isEmpty()) {
        qCWarning(lcMoonlightManager) << "scan: found nothing, keeping the" << nextDiscovered.size()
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

void MoonlightManager::prepareForSleep() {
    cancelDiscovery();
    cancelCustomProbe();
    cancelEditHostAddress();

    // Snapshot keys: prepareForSleep emits phaseChanged -> hostsChanged.
    const auto ids = sessions_.keys();
    for (const QString& id : ids) {
        const auto probeIt = probes_.find(id);
        if (probeIt != probes_.end()) {
            probeIt->pairingActive = false;
            probeIt->appsInFlight = false;
            probeIt->trustInFlight = false;
        }
        if (auto* session = sessions_.value(id, nullptr); session != nullptr) {
            session->prepareForSleep();
        }
    }

    const bool hadMedia = !activeMediaHostId_.isEmpty();
    activeMediaHostId_.clear();

    const bool hadRoutes = !routes_.empty();
    if (hadRoutes) {
        for (auto& [slotKey, route] : routes_) {
            if (route.hot) { route.hot->active.store(false, std::memory_order_release); }
        }
        routes_.clear();
        padSlots_.clear();
        anyBound_.store(false, std::memory_order_relaxed);
        publishHotRoutes();
        emit routesChanged();
    } else if (!padSlots_.isEmpty()) {
        padSlots_.clear();
    }
    if (hadMedia) { emit mediaSinkChanged(); }
    if (!ids.isEmpty() || hadRoutes) { emit hostsChanged(); }
}

void MoonlightManager::resumeFromSleep() { startDiscovery(); }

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

std::optional<models::MoonlightHost> MoonlightManager::rememberedHostInfo(const QString& id) const {
    return rememberedHost(id);
}

void MoonlightManager::cancelEditHostAddress() {
    const bool wasActive = !editAddressTargetId_.isEmpty();
    ++editAddressGeneration_;
    editAddressTargetId_.clear();
    if (wasActive) { emit editHostAddressCancelled(); }
}

MoonlightManager::EditAddressResult
MoonlightManager::applyEditedHostAddress(const QString& id, const QString& resolvedIp, int httpPort,
                                         bool explicitPort) {
    const auto existing = rememberedHost(id);
    if (!existing.has_value()) { return {false, false, id, QStringLiteral("notFound")}; }

    models::MoonlightHost updated = *existing;
    updated.ip = resolvedIp;
    if (explicitPort) {
        updated.httpPort = httpPort;
        if (httpPort != models::kMoonlightHttpPort && httpPort > 5) {
            updated.httpsPort = httpPort - 5;
        } else {
            updated.httpsPort = models::kMoonlightHttpsPort;
        }
    }

    const QString newId = updated.id();
    if (newId == id && updated.httpPort == existing->httpPort &&
        updated.httpsPort == existing->httpsPort) {
        return {true, false, id, {}};
    }
    if (newId != id && rememberedHost(newId).has_value()) {
        return {false, false, id, QStringLiteral("rowCollision")};
    }

    const auto oldCert = repo_->serverCert(id);
    if (newId != id && oldCert.has_value()) {
        const auto destCert = repo_->serverCert(newId);
        if (destCert.has_value() && *destCert != *oldCert) {
            return {false, false, id, QStringLiteral("pinConflict")};
        }
    }

    MoonlightSession* oldSession = detachSessionFromStore(id);
    releaseRoutesAt(id);
    if (activeMediaHostId_ == id) {
        activeMediaHostId_.clear();
        emit mediaSinkChanged();
    }
    retireSession(oldSession);
    if (oldSession != nullptr) {
        QObject::connect(oldSession, &QObject::destroyed, this, [this, id] {
            if (!sessions_.contains(id)) { feedbackParticipants_.remove(id); }
        });
    } else {
        feedbackParticipants_.remove(id);
    }

    repo_->rememberHost(updated);
    if (newId != id) {
        if (oldCert.has_value()) { repo_->setServerCert(newId, *oldCert); }
        const auto allBindings = repo_->bindings();
        for (const auto& b : allBindings) {
            if (b.hostId != id) { continue; }
            models::MoonlightBinding migrated = b;
            migrated.hostId = newId;
            repo_->rememberBinding(migrated);
        }
        bindings_ = repo_->bindings();
        probes_.remove(id);
        cachedAppsByHost_.remove(id);
        repo_->forgetHost(id);
    } else {
        probes_.remove(id);
    }
    emit hostsChanged();
    probeHost(newId);
    return {true, false, newId, {}};
}

MoonlightManager::EditAddressResult
MoonlightManager::editHostAddress(const QString& id, const QString& rawAddress, EditAddressCb cb) {
    const auto existing = rememberedHost(id);
    if (!existing.has_value()) { return {false, false, id, QStringLiteral("notFound")}; }

    const auto parsed = parseHostPort(rawAddress.trimmed().toStdString(), existing->httpPort);
    if (!parsed.has_value()) { return {false, false, id, QStringLiteral("invalidAddress")}; }

    const QString hostQ = QString::fromStdString(parsed->host);
    if (isIpLiteral(parsed->host)) {
        cancelEditHostAddress();
        return applyEditedHostAddress(id, hostQ, parsed->port, parsed->explicitPort);
    }

    // Never persist a raw hostname into host.ip: RTSP and media ping UDP packets
    // require a resolved numeric address (WIN-35). Resolve off the GUI thread via
    // lookUpHost_ and apply the edit once a reachable numeric address comes back.
    if (!cb) { return {false, false, id, QStringLiteral("hostNotFound")}; }

    cancelEditHostAddress();
    const std::uint64_t gen = editAddressGeneration_;
    editAddressTargetId_ = id;
    const int targetPort = parsed->port;
    const bool explicitPort = parsed->explicitPort;

    struct PendingState {
        bool inStart = true;
        bool settled = false;
        EditAddressResult result;
    };
    auto pending = std::make_shared<PendingState>();

    auto onResolved = [this, gen, id, targetPort, explicitPort, pending,
                       callback = std::move(cb)](const QStringList& addresses) mutable {
        if (gen != editAddressGeneration_) { return; }
        editAddressTargetId_.clear();
        std::vector<std::string> candidates;
        candidates.reserve(static_cast<std::size_t>(addresses.size()));
        for (const QString& a : addresses) { candidates.push_back(a.toStdString()); }
        const auto picked = pickMoonlightResolvedAddress(candidates);
        EditAddressResult res;
        if (!picked.has_value()) {
            res = {false, false, id, QStringLiteral("hostNotFound")};
        } else {
            res = applyEditedHostAddress(id, QString::fromStdString(*picked), targetPort,
                                         explicitPort);
        }
        if (pending->inStart) {
            pending->settled = true;
            pending->result = std::move(res);
            return;
        }
        callback(res);
    };

    lookUpHost_(hostQ, this, std::move(onResolved));
    pending->inStart = false;
    if (pending->settled) { return pending->result; }
    return {false, true, id, {}};
}

void MoonlightManager::cancelCustomProbe() { ++customProbeGeneration_; }

void MoonlightManager::setCustomProbeEffectsForTest(HostLookup lookup,
                                                    PlainServerInfoProbeFn probeFn) {
    lookUpHost_ = std::move(lookup);
    customServerInfoProbe_ = std::move(probeFn);
}

void MoonlightManager::probeCustomResolvedHost(std::uint64_t gen, const QString& resolvedIp,
                                               const QString& displayHost, int httpPort,
                                               int httpsPort, const QString& trimmedName,
                                               CustomProbeCb cb, int timeoutMs) {
    if (gen != customProbeGeneration_) { return; }
    const int effectiveTimeoutMs =
        timeoutMs > 0 ? timeoutMs : MoonlightHttpClient::kPlainDeadlineMs;
    lastCustomProbeTimeoutMs_ = effectiveTimeoutMs;

    auto onReply = [this, gen, resolvedIp, displayHost, httpPort, httpsPort, trimmedName,
                    callback = std::move(cb)](const MoonlightXmlResponse& r) {
        if (gen != customProbeGeneration_) { return; }
        if (!r.reachable || !r.ok()) {
            const models::UserNotice error =
                (r.reachable && !r.statusMessage.isEmpty())
                    ? models::UserNotice{models::UserNoticeKind::RawDetail,
                                         r.statusMessage.toStdString()}
                    : models::UserNotice{models::UserNoticeKind::MoonlightHostUnreachable,
                                         displayHost.toStdString(), httpPort};
            qCWarning(lcMoonlightManager)
                << "custom probe failed for" << resolvedIp << "port" << httpPort << ":"
                << (r.reachable && !r.statusMessage.isEmpty() ? r.statusMessage
                                                              : QStringLiteral("unreachable"));
            if (callback) { callback({false, false, {}, {}, error}); }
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
                              {{QStringLiteral("uniqueid"), uniqueId}}, effectiveTimeoutMs,
                              std::move(onReply));
}

void MoonlightManager::probeCustomHost(const QString& address, const QString& name,
                                       CustomProbeCb cb, int timeoutMs) {
    cancelCustomProbe();
    const std::uint64_t gen = customProbeGeneration_;
    const auto parsed = parseHostPort(address.toStdString(), models::kMoonlightHttpPort);
    if (!parsed.has_value()) {
        qCWarning(lcMoonlightManager) << "custom probe: refused invalid address" << address;
        if (cb) {
            cb({false,
                false,
                {},
                {},
                models::UserNotice{models::UserNoticeKind::InvalidMoonlightAddress}});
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
        probeCustomResolvedHost(gen, hostQ, hostQ, httpPort, httpsPort, trimmedName, std::move(cb),
                                timeoutMs);
        return;
    }

    auto onResolved = [this, gen, hostQ, httpPort, httpsPort, trimmedName, timeoutMs,
                       callback = std::move(cb)](const QStringList& addresses) mutable {
        if (gen != customProbeGeneration_) { return; }
        std::vector<std::string> candidates;
        candidates.reserve(static_cast<std::size_t>(addresses.size()));
        for (const QString& a : addresses) { candidates.push_back(a.toStdString()); }
        const auto picked = pickMoonlightResolvedAddress(candidates);
        if (!picked.has_value()) {
            if (callback) {
                callback({false,
                          false,
                          {},
                          {},
                          models::UserNotice{models::UserNoticeKind::HostResolveFailed,
                                             hostQ.toStdString()}});
            }
            return;
        }
        probeCustomResolvedHost(gen, QString::fromStdString(*picked), hostQ, httpPort, httpsPort,
                                trimmedName, std::move(callback), timeoutMs);
    };

    lookUpHost_(hostQ, this, std::move(onResolved));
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
    if (id == activeMediaHostId_ && (session->phase() == moonlight::SessionPhase::Closed ||
                                     session->phase() == moonlight::SessionPhase::Failed ||
                                     session->phase() == moonlight::SessionPhase::Idle)) {
        activeMediaHostId_.clear();
        emit mediaSinkChanged();
    }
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
    QObject::connect(session, &MoonlightSession::adaptiveTriggersReceived, this,
                     [this, id](int n, const QByteArray& left, const QByteArray& right) {
                         emit adaptiveTriggersReceived(id, n, left, right);
                     });
    QObject::connect(session, &MoonlightSession::playerLedsReceived, this,
                     [this, id](int n, int mask) { emit playerLedsReceived(id, n, mask); });
    QObject::connect(session, &MoonlightSession::hdrModeChanged, this,
                     [this, id](bool enabled) { emit hdrModeChanged(id, enabled); });
    QObject::connect(session, &MoonlightSession::mediaReceiverChanged, this, [this, id] {
        if (id == activeMediaHostId_) { emit mediaSinkChanged(); }
    });
    QObject::connect(session, &MoonlightSession::serverInfoUpdated, this,
                     [this, id](const models::MoonlightHost& updated) {
                         for (const auto& remembered : repo_->hosts()) {
                             if (remembered.id() != id) { continue; }
                             models::MoonlightHost next = remembered;
                             if (!updated.macAddress.isEmpty()) {
                                 next.macAddress = updated.macAddress;
                             }
                             if (!updated.vendorToken.isEmpty()) {
                                 next.vendorToken = updated.vendorToken;
                             }
                             next.codecModeSupport = updated.codecModeSupport;
                             next.maxControllers = updated.maxControllers;
                             next.supportsOtpPairing = updated.supportsOtpPairing;
                             next.supportsVirtualDisplay = updated.supportsVirtualDisplay;
                             next.supportsDoubleRefresh = updated.supportsDoubleRefresh;
                             next.supportsClipboard = updated.supportsClipboard;
                             next.viewOnlyPermission = updated.viewOnlyPermission;
                             repo_->rememberHost(next);
                             break;
                         }
                         emit hostsChanged();
                     });
    QObject::connect(session, &MoonlightSession::appsDetailReady, this,
                     [this, id](const QList<MoonlightApp>& apps, bool ok, bool /*unauthorized*/) {
                         if (ok) { cachedAppsByHost_.insert(id, apps); }
                     });
    QObject::connect(
        session, &MoonlightSession::appListReady, this,
        [this, id](const QStringList& ids, const QStringList& titles, bool ok, bool unauthorized) {
            onSessionAppListReady(id, ids, titles, ok, unauthorized);
        });
    QObject::connect(session, &MoonlightSession::probeFinished, this,
                     [this, id](bool answered, const QString& uniqueId) {
                         onSessionProbeFinished(id, answered, uniqueId);
                     });
    installDirectHandlersOn(id, session);
}

void MoonlightManager::installDirectHandlersOn(const QString& id, MoonlightSession* session) {
    if (session == nullptr) { return; }
    std::optional<std::size_t> participant;
    if (const auto it = feedbackParticipants_.constFind(id);
        it != feedbackParticipants_.constEnd()) {
        participant = *it;
    } else {
        std::array<bool, kMaxFeedbackParticipants> used{};
        for (const std::size_t slot : feedbackParticipants_) {
            if (slot < kMaxFeedbackParticipants) { used[slot] = true; }
        }
        for (std::size_t cand = 0; cand < kMaxFeedbackParticipants; ++cand) {
            if (!used[cand]) {
                participant = cand;
                feedbackParticipants_.insert(id, cand);
                break;
            }
        }
    }
    // If all 32 lock-free GraceEpoch feedback slots are simultaneously occupied by live hosts,
    // leave the direct handlers empty so MoonlightSession falls back cleanly to queued Qt signals
    // instead of aliasing another host's GraceEpoch participant slot.
    if (!participant.has_value()) {
        session->setDirectRumbleHandler({});
        session->setDirectRgbLedHandler({});
        session->setDirectAdaptiveTriggersHandler({});
        session->setDirectPlayerLedsHandler({});
        return;
    }
    const std::size_t slot = *participant;
    auto hostId = std::make_shared<const std::string>(id.toStdString());
    if (directRumbleHandler_) {
        session->setDirectRumbleHandler([fn = directRumbleHandler_, slot,
                                         hostId](int n, std::uint16_t strong, std::uint16_t weak) {
            fn(slot, *hostId, n, strong, weak);
        });
    } else {
        session->setDirectRumbleHandler({});
    }
    if (directRgbLedHandler_) {
        session->setDirectRgbLedHandler([fn = directRgbLedHandler_, slot, hostId](
                                            int n, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
            fn(slot, *hostId, n, r, g, b);
        });
    } else {
        session->setDirectRgbLedHandler({});
    }
    if (directAdaptiveTriggersHandler_) {
        session->setDirectAdaptiveTriggersHandler(
            [fn = directAdaptiveTriggersHandler_, slot, hostId](
                int n, const std::array<std::uint8_t, 11>& left,
                const std::array<std::uint8_t, 11>& right) { fn(slot, *hostId, n, left, right); });
    } else {
        session->setDirectAdaptiveTriggersHandler({});
    }
    if (directPlayerLedsHandler_) {
        session->setDirectPlayerLedsHandler(
            [fn = directPlayerLedsHandler_, slot, hostId](int n, std::uint8_t mask) {
                fn(slot, *hostId, n, mask);
            });
    } else {
        session->setDirectPlayerLedsHandler({});
    }
}

void MoonlightManager::setDirectRumbleHandler(DirectRumbleHandler handler) {
    directRumbleHandler_ = std::move(handler);
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
        installDirectHandlersOn(it.key(), it.value());
    }
}

void MoonlightManager::setDirectRgbLedHandler(DirectRgbLedHandler handler) {
    directRgbLedHandler_ = std::move(handler);
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
        installDirectHandlersOn(it.key(), it.value());
    }
}

void MoonlightManager::setDirectAdaptiveTriggersHandler(DirectAdaptiveTriggersHandler handler) {
    directAdaptiveTriggersHandler_ = std::move(handler);
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
        installDirectHandlersOn(it.key(), it.value());
    }
}

void MoonlightManager::setDirectPlayerLedsHandler(DirectPlayerLedsHandler handler) {
    directPlayerLedsHandler_ = std::move(handler);
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
        installDirectHandlersOn(it.key(), it.value());
    }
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

void MoonlightManager::pairHostWithOtp(const QString& id, const QString& otp,
                                       const QString& passphrase) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        emit pairingFinished(id, false);
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        emit pairingFinished(id, false);
        return;
    }
    const bool identityMoved = clearForNewPairing(id, session);
    {
        auto& probe = probes_[id];
        probe.uniqueIdChanged = probe.uniqueIdChanged && !identityMoved;
        probe.pairingActive = true;
        probe.pairingRefused = false;
    }
    session->pairWithOtp(otp, passphrase);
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
    if (session != nullptr || (it != probes_.end() && (it->pairingActive || it->pairingRefused))) {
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

void MoonlightManager::connectHostWithOptions(const QString& id, const QString& appId,
                                              const MoonlightStreamOptions& options) {
    const auto host = hostById(id);
    if (!host.has_value()) {
        qCWarning(lcMoonlightManager) << "connectWithOptions:" << id << "resolves to no host";
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        qCWarning(lcMoonlightManager)
            << "connectWithOptions:" << id << "has no session to launch on";
        return;
    }
    QString effectiveAppId = appId;
    if (effectiveAppId.isEmpty()) { effectiveAppId = appToLaunch(*host); }
    if (options.decodeMedia) {
        if (!activeMediaHostId_.isEmpty() && activeMediaHostId_ != id) {
            if (auto* prev = sessions_.value(activeMediaHostId_, nullptr); prev != nullptr) {
                prev->quit();
            }
        }
        activeMediaHostId_ = id;
    }
    session->launchWithOptions(effectiveAppId, options);
    if (options.decodeMedia) { emit mediaSinkChanged(); }
}

void MoonlightManager::reconfigureActiveMedia(const QString& id, const QString& appId,
                                              const MoonlightStreamOptions& options) {
    const auto host = hostById(id);
    if (!host.has_value()) { return; }
    auto* session = ensureSession(*host);
    if (session == nullptr) { return; }
    QString effectiveAppId = appId;
    if (effectiveAppId.isEmpty()) { effectiveAppId = appToLaunch(*host); }
    activeMediaHostId_ = id;
    session->reconfigureStream(effectiveAppId, options);
    emit mediaSinkChanged();
}

void MoonlightManager::fetchAppArtwork(
    const QString& id, const QString& appId,
    std::function<void(const QByteArray& imageBytes, bool ok)> cb) {
    if (!cb || id.isEmpty() || appId.isEmpty()) { return; }
    const auto host = hostById(id);
    if (!host.has_value() || !host->paired) {
        cb({}, false);
        return;
    }
    auto* session = ensureSession(*host);
    if (session == nullptr) {
        cb({}, false);
        return;
    }
    session->fetchAppArtwork(appId, std::move(cb));
}

MoonlightSession* MoonlightManager::activeMediaSession() const {
    if (activeMediaHostId_.isEmpty()) { return nullptr; }
    return sessions_.value(activeMediaHostId_, nullptr);
}

source::screen::ScreenVideoSink* MoonlightManager::activeMediaVideoSink() const {
    auto* session = activeMediaSession();
    return session != nullptr ? session->mediaVideoSink() : nullptr;
}

std::shared_ptr<MoonlightControlChannel> MoonlightManager::activeMediaControlChannel() const {
    if (activeMediaHostId_.isEmpty()) { return nullptr; }
    auto* session = sessions_.value(activeMediaHostId_, nullptr);
    return session != nullptr ? session->controlChannel() : nullptr;
}

void MoonlightManager::setActiveMediaSoundEnabled(bool on) {
    if (activeMediaHostId_.isEmpty()) { return; }
    if (auto* session = sessions_.value(activeMediaHostId_, nullptr); session != nullptr) {
        session->setMediaSoundEnabled(on);
    }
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
        if (activeMediaHostId_ == id) {
            activeMediaHostId_.clear();
            emit mediaSinkChanged();
        }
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
    cachedAppsByHost_.remove(id);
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
    if (editAddressTargetId_ == id) { cancelEditHostAddress(); }
    discoveredMisses_.erase(id.toStdString());
    MoonlightSession* session = detachSessionFromStore(id);
    releaseRoutesAt(id);
    forgetLearnedState(id);
    retireSession(session);
    if (session != nullptr) {
        // Reclaim the GraceEpoch participant slot only after the retired session is destroyed
        // (and its MoonlightRx thread has joined), so no live thread can alias a recycled slot.
        QObject::connect(session, &QObject::destroyed, this, [this, id] {
            if (!sessions_.contains(id)) { feedbackParticipants_.remove(id); }
        });
    } else {
        feedbackParticipants_.remove(id);
    }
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
    auto hot = std::make_shared<MoonlightHotRoute>();
    hot->control = session->controlChannel();
    hot->motionGate = session->motionGate();
    hot->streaming = session->streamingFlag();
    hot->controllerNumber = *number;
    hot->activeGamepadMask.store(padSet.activeMask(), std::memory_order_release);
    hot->userMotionOn.store(userMotionOn, std::memory_order_release);
    hot->touchReaches.store(touchReaches, std::memory_order_release);
    hot->active.store(true, std::memory_order_release);

    Route route;
    route.session = session;
    route.controllerNumber = *number;
    route.hostId = hostId;
    route.hot = std::move(hot);
    routes_[key] = std::move(route);
    syncActiveMasksForHost(hostId);
    publishHotRoutes();
    emit routesChanged();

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
    const auto it = routes_.find(key);
    if (it == routes_.end()) {
        qCDebug(lcMoonlightManager) << "unbind:" << slotId << "was not routed at a Moonlight host";
        return;
    }
    Route route = std::move(it->second);
    routes_.erase(it);
    if (route.hot) { route.hot->active.store(false, std::memory_order_release); }

    auto& padSet = padSlots_[route.hostId];
    padSet.release(key);
    syncActiveMasksForHost(route.hostId);
    publishHotRoutes();
    emit routesChanged();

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

void MoonlightManager::publishHotRoutes() {
    auto next = std::make_unique<PublishedRoutes>();
    next->entries.reserve(routes_.size());
    for (const auto& [slotId, route] : routes_) {
        if (route.hot) { next->entries.push_back(PublishedRouteEntry{slotId, route.hot}); }
    }
    anyBound_.store(!next->entries.empty(), std::memory_order_release);
    publishedTable_.store(next.get(), std::memory_order_seq_cst);
    const std::unique_ptr<const PublishedRoutes> retired =
        std::exchange(publishedOwned_, std::move(next));
    routesGrace_.waitQuiescent();
}

void MoonlightManager::syncActiveMasksForHost(const QString& hostId) {
    const auto padIt = padSlots_.constFind(hostId);
    for (const auto& [slotId, route] : routes_) {
        if (route.hostId != hostId || !route.hot) { continue; }
        const std::uint16_t mask = padIt == padSlots_.constEnd()
                                       ? static_cast<std::uint16_t>(1U << route.controllerNumber)
                                       : padIt->activeMask();
        route.hot->activeGamepadMask.store(mask, std::memory_order_release);
    }
}

std::shared_ptr<MoonlightHotRoute> MoonlightManager::hotRouteFor(const QString& slotId) const {
    const auto it = routes_.find(slotId.toStdString());
    return it == routes_.end() ? nullptr : it->second.hot;
}

std::vector<MoonlightManager::ActiveBinding> MoonlightManager::activeBindings() const {
    std::vector<ActiveBinding> out;
    out.reserve(routes_.size());
    for (const auto& [slotId, route] : routes_) {
        MoonlightSession* const session = sessions_.value(route.hostId, nullptr);
        const bool live =
            session != nullptr && (session->phase() == moonlight::SessionPhase::Streaming ||
                                   session->phase() == moonlight::SessionPhase::Faltering);
        out.push_back(ActiveBinding{route.hostId.toStdString(),
                                    static_cast<int>(route.controllerNumber),
                                    QString::fromStdString(slotId), live});
    }
    return out;
}

std::shared_ptr<MoonlightHotRoute>
MoonlightManager::lookupHotRouteLockFree(const std::string& slotId) const {
    std::uint64_t taken = readerParticipants_.load(std::memory_order_relaxed);
    std::size_t participant = 0;
    for (;;) {
        if (taken == std::numeric_limits<std::uint64_t>::max()) {
            std::this_thread::yield();
            taken = readerParticipants_.load(std::memory_order_relaxed);
            continue;
        }
        participant = static_cast<std::size_t>(std::countr_one(taken));
        const std::uint64_t nextTaken = taken | (std::uint64_t{1} << participant);
        if (readerParticipants_.compare_exchange_weak(taken, nextTaken, std::memory_order_acquire,
                                                      std::memory_order_relaxed)) {
            break;
        }
    }
    std::shared_ptr<MoonlightHotRoute> result;
    {
        const thread::GraceGuard guard(routesGrace_, participant);
        if (const PublishedRoutes* table = publishedTable_.load(std::memory_order_acquire)) {
            for (const auto& entry : table->entries) {
                if (entry.slotId == slotId) {
                    result = entry.hot;
                    break;
                }
            }
        }
    }
    readerParticipants_.fetch_and(~(std::uint64_t{1} << participant), std::memory_order_release);
    return result;
}

std::optional<std::uint8_t>
MoonlightManager::numberOnSession(const QString& slotId, const MoonlightSession* session) const {
    const auto it = routes_.find(slotId.toStdString());
    if (it == routes_.end() || it->second.session != session) { return std::nullopt; }
    return it->second.controllerNumber;
}

// The pad the host builds next holds no contact, so the next frame is diffed from nothing.
void MoonlightManager::forgetTouchFrame(const QString& slotId) {
    const auto it = routes_.find(slotId.toStdString());
    if (it != routes_.end() && it->second.hot) {
        it->second.hot->touchResetEpoch.fetch_add(1, std::memory_order_release);
    }
}

// A stream that comes up has the host build every pad on it afresh, holding no contact.
void MoonlightManager::forgetTouchFramesOn(const MoonlightSession* session) {
    for (auto& entry : routes_) {
        if (entry.second.session == session && entry.second.hot) {
            entry.second.hot->touchResetEpoch.fetch_add(1, std::memory_order_release);
        }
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
    const auto it = routes_.find(slotId.toStdString());
    return it == routes_.end() ? QString() : it->second.hostId;
}

QString MoonlightManager::slotForController(const QString& hostId, int controllerNumber) const {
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
    if (!anyBound_.load(std::memory_order_acquire)) { return; }
    if (const auto hot = lookupHotRouteLockFree(slotId)) {
        hot->forwardReport(buttons, lt, rt, lx, ly, rx, ry);
    }
}

void MoonlightManager::forwardMotion(const std::string& slotId, std::int16_t gyroX,
                                     std::int16_t gyroY, std::int16_t gyroZ, std::int16_t accelX,
                                     std::int16_t accelY, std::int16_t accelZ) {
    if (!anyBound_.load(std::memory_order_acquire)) { return; }
    if (const auto hot = lookupHotRouteLockFree(slotId)) {
        hot->forwardMotion(gyroX, gyroY, gyroZ, accelX, accelY, accelZ);
    }
}

void MoonlightManager::forwardTouch(const std::string& slotId, bool finger0Active,
                                    std::uint8_t finger0Id, std::int16_t finger0X,
                                    std::int16_t finger0Y, bool finger1Active,
                                    std::uint8_t finger1Id, std::int16_t finger1X,
                                    std::int16_t finger1Y, bool buttonPressed) {
    if (!anyBound_.load(std::memory_order_acquire)) { return; }
    if (const auto hot = lookupHotRouteLockFree(slotId)) {
        hot->forwardTouch(finger0Active, finger0Id, finger0X, finger0Y, finger1Active, finger1Id,
                          finger1X, finger1Y, buttonPressed);
    }
}

void MoonlightManager::forwardBattery(const std::string& slotId, std::uint8_t level,
                                      std::uint8_t satelliteStatus) {
    if (!anyBound_.load(std::memory_order_acquire)) { return; }
    if (const auto hot = lookupHotRouteLockFree(slotId)) {
        hot->forwardBattery(level, satelliteStatus);
    }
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
    const auto it = routes_.find(slotId.toStdString());
    if (it != routes_.end() && it->second.hot) {
        it->second.hot->touchReaches.store(touchReaches, std::memory_order_release);
    }
}

void MoonlightManager::refreshMotionSwitches() {
    QStringList routed;
    for (const auto& entry : routes_) { routed.append(QString::fromStdString(entry.first)); }
    for (const auto& slotId : routed) { readMotionSwitch(slotId); }
}

bool MoonlightManager::motionSwitchAllows(const QString& slotId) const {
    return !motionSwitch_ || motionSwitch_(slotId);
}

void MoonlightManager::readMotionSwitch(const QString& slotId) {
    const bool on = motionSwitchAllows(slotId);
    const auto it = routes_.find(slotId.toStdString());
    if (it != routes_.end() && it->second.hot) {
        it->second.hot->userMotionOn.store(on, std::memory_order_release);
    }
}

} // namespace dish::net
