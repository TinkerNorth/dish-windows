// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ConnectionCoordinator.h"

#include "Network/MoonlightManager.h"
#include "core/net/AutoProbe.h"
#include "source/net/HostAddressParser.h"

#include <QPointer>

#include <algorithm>
#include <memory>

namespace dish::composer {

ConnectionCoordinator::ConnectionCoordinator(net::WifiConnectionManager* wifi,
                                             net::ConnectionHub* hub, QObject* parent)
    : QObject(parent), wifi_(wifi), hub_(hub), sessions_({}), remembered_({}), discoveredIds_({}),
      bindings_({}), trust_({}) {
    composer_ = std::make_unique<ConnectionsComposer>(sessions_, remembered_, discoveredIds_,
                                                      bindings_, trust_);
    composerSub_ = composer_->state().subscribe(
        [this](const std::vector<ConnectionRow>&) { emit connectionsChanged(); },
        /*emitCurrent=*/false);

    // Trust first: a session that ends because the satellite refused the key
    // must not read "Ready" on the way to "Needs pairing".
    QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this, [this] {
        refreshTrust();
        refreshSessions();
        refreshRemembered();
    });
    QObject::connect(wifi_, &net::WifiConnectionManager::discoveredChanged, this, [this] {
        refreshTrust();
        refreshDiscovered();
        refreshRemembered();
    });
    // The 1 s latency tick refreshes sessions WITHOUT the poolChanged fan-out
    // (which re-runs the hub/AppModel rebuilds); distinct-until-changed then
    // passes only the readouts that actually moved.
    QObject::connect(wifi_, &net::WifiConnectionManager::poolTelemetryChanged, this,
                     [this] { refreshSessions(); });
    QObject::connect(hub_, &net::ConnectionHub::changed, this,
                     &ConnectionCoordinator::refreshBindings);

    // Eager, so a subscriber attached right after construction sees the current
    // world rather than waiting for the first signal.
    refreshTrust();
    refreshSessions();
    refreshRemembered();
    refreshDiscovered();
    refreshBindings();
}

ConnectionCoordinator::~ConnectionCoordinator() = default;

void ConnectionCoordinator::refreshTrust() {
    TrustById next;
    const auto put = [this, &next](const QString& id) {
        next[id.toStdString()] = wifi_->trust(id);
    };
    for (const QString& id : wifi_->connections().keys()) { put(id); }
    for (const auto& r : wifi_->remembered()) { put(r.id); }
    trust_.set(std::move(next));
}

void ConnectionCoordinator::refreshSessions() {
    std::vector<SessionSnapshot> next;
    const auto& conns = wifi_->connections();
    next.reserve(static_cast<std::size_t>(conns.size()));
    for (auto it = conns.begin(); it != conns.end(); ++it) {
        const net::WifiConnection* conn = it.value();
        if (conn == nullptr) { continue; }
        const auto& server = conn->server();
        SessionSnapshot s;
        s.id = conn->id().toStdString();
        s.presence = net::presenceOf(conn->state());
        s.silentlyFailed = conn->state() == net::SessionState::Stale;
        s.name = server.name.toStdString();
        s.ip = server.ip.toStdString();
        s.udpPort = server.udpPort;
        // Already display-rounded by the alive-poll, so exact == keys
        // distinct-until-changed on visible moves only.
        s.latencyOneWayMs = conn->latencyOneWayMs();
        s.latencySamples = conn->latencySamples();
        s.compat = conn->protocolCompat();
        s.maxControllers = conn->maxControllers();
        s.ownSlots = conn->ownSlots();
        s.otherSlots = conn->otherSlots();
        s.settledProtocol = conn->settledProtocolVersion();
        s.mouseControlStatus = conn->mouseControlStatus();
        s.pointerRefused = conn->pointerRefused();
        s.serverBusy = conn->serverBusy();
        s.identityChanged = conn->identityChanged();
        s.backendAvailable = conn->backendAvailable();
        const auto closeReason = conn->lastCloseReason();
        s.lastCloseReason = closeReason.has_value() ? static_cast<int>(*closeReason) : -1;
        if (const auto& caps = conn->lastCapabilities(); caps.has_value()) {
            s.serverVersion = caps->serverVersion.toStdString();
            s.backendName = caps->backendId.toStdString();
        }
        next.push_back(std::move(s));
    }
    std::sort(next.begin(), next.end(),
              [](const SessionSnapshot& a, const SessionSnapshot& b) { return a.id < b.id; });
    sessions_.set(std::move(next));
}

void ConnectionCoordinator::refreshRemembered() {
    std::vector<RememberedSnapshot> next;
    const auto remembered = wifi_->remembered();
    next.reserve(static_cast<std::size_t>(remembered.size()));
    for (const auto& r : remembered) {
        RememberedSnapshot s;
        s.id = r.id.toStdString();
        s.name = r.name.toStdString();
        s.ip = r.ip.toStdString();
        s.udpPort = r.udpPort;
        next.push_back(std::move(s));
    }
    std::sort(next.begin(), next.end(),
              [](const RememberedSnapshot& a, const RememberedSnapshot& b) { return a.id < b.id; });
    remembered_.set(std::move(next));
}

void ConnectionCoordinator::refreshDiscovered() {
    std::vector<std::string> next;
    const auto discovered = wifi_->discoveredServers();
    next.reserve(static_cast<std::size_t>(discovered.size()));
    for (const auto& s : discovered) { next.push_back(s.id().toStdString()); }
    std::sort(next.begin(), next.end());
    next.erase(std::unique(next.begin(), next.end()), next.end());
    discoveredIds_.set(std::move(next));
}

void ConnectionCoordinator::refreshBindings() {
    std::vector<Binding> next;
    const auto bindings = hub_->bindings();
    next.reserve(static_cast<std::size_t>(bindings.size()));
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        next.push_back({it.key().toStdString(), it.value().toStdString()});
    }
    std::sort(next.begin(), next.end(),
              [](const Binding& a, const Binding& b) { return a.slotId < b.slotId; });
    bindings_.set(std::move(next));
}

std::optional<ConnectionRow> ConnectionCoordinator::summary(const std::string& id) const {
    const auto rows = composer_->state().value();
    for (const auto& r : rows) {
        if (r.id == id) { return r; }
    }
    return std::nullopt;
}

void ConnectionCoordinator::bind(const QString& slotId, const QString& connectionId) {
    hub_->bind(slotId, connectionId);
}

void ConnectionCoordinator::unbind(const QString& slotId) { hub_->unbind(slotId); }

void ConnectionCoordinator::forgetConnection(const QString& connectionId) {
    // Unbind before forgetting: the detach needs the host still on file.
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        if (it.value() == connectionId) { hub_->unbind(it.key()); }
    }
    wifi_->forget(connectionId);
    // forget() only fires poolChanged when there was a LIVE connection to drop,
    // so a remembered-but-offline satellite would otherwise linger in the list.
    refreshRemembered();
    refreshSessions();
}

void ConnectionCoordinator::autoReconnectAll() { wifi_->autoReconnectAll(); }

void ConnectionCoordinator::reconnectConnection(const QString& connectionId) {
    // A currently-discovered endpoint has a guaranteed-current IP, so prefer it.
    for (const auto& s : wifi_->discoveredServers()) {
        if (s.id() == connectionId) {
            wifi_->connectTo(s);
            return;
        }
    }
    // Otherwise do both: a discovery pass relearns a box that moved, and the
    // last-known address is tried immediately in case it did not. Either way the
    // user never has to rescan by hand.
    wifi_->startDiscovery();
    for (const auto& r : wifi_->remembered()) {
        if (r.id == connectionId) {
            wifi_->reconnectRemembered(r, net::ConnectIntent::UserInitiated);
            return;
        }
    }
}

void ConnectionCoordinator::reconnectConnectionForWake(const QString& connectionId) {
    // Lift any prior explicit-disconnect hold for this PC, then poll silently
    // (AutoReconnect) so unreachable/refused attempts during boot emit zero
    // error toasts (D-116).
    wifi_->clearUserDisconnectHold(connectionId);
    for (const auto& s : wifi_->discoveredServers()) {
        if (s.id() == connectionId) {
            wifi_->connectTo(s, net::ConnectIntent::AutoReconnect);
            return;
        }
    }
    wifi_->startDiscovery();
    for (const auto& r : wifi_->remembered()) {
        if (r.id == connectionId) {
            wifi_->reconnectRemembered(r, net::ConnectIntent::AutoReconnect);
            return;
        }
    }
}

void ConnectionCoordinator::disconnectConnection(const QString& connectionId) {
    wifi_->disconnect(connectionId);
}

void ConnectionCoordinator::prepareForSleep() {
    cancelCustomConnection();
    wifi_->prepareForSleep();
    if (moonlight_ != nullptr) { moonlight_->prepareForSleep(); }
}

void ConnectionCoordinator::resumeFromSleep() {
    wifi_->resumeFromSleep();
    if (moonlight_ != nullptr) { moonlight_->resumeFromSleep(); }
}

void ConnectionCoordinator::cancelCustomConnection() {
    ++customConnGeneration_;
    wifi_->cancelCustomConnect();
    if (moonlight_ != nullptr) { moonlight_->cancelCustomProbe(); }
    if (customConnectionBusy_) {
        customConnectionBusy_ = false;
        emit customConnectionChanged();
    }
}

bool ConnectionCoordinator::addCustomConnection(const QString& transport, const QString& address,
                                                const QString& name, int udpPort, int timeoutMs) {
    cancelCustomConnection();
    const std::uint64_t gen = ++customConnGeneration_;
    const QString cleanTransport = (transport == QLatin1String("moonlight"))
                                       ? QStringLiteral("moonlight")
                                       : QStringLiteral("satellite");
    customConnectionBusy_ = true;
    emit customConnectionChanged();

    struct SyncTrack {
        bool settled = false;
        bool ok = true;
    };
    auto sync = std::make_shared<SyncTrack>();
    QPointer<ConnectionCoordinator> self(this);
    if (cleanTransport == QLatin1String("moonlight")) {
        if (moonlight_ == nullptr) {
            customConnectionBusy_ = false;
            emit customConnectionChanged();
            return false;
        }
        moonlight_->probeCustomHost(
            address, name,
            [self, gen, sync](const net::MoonlightManager::CustomMoonlightResult& res) {
                if (self == nullptr || gen != self->customConnGeneration_) { return; }
                sync->settled = true;
                sync->ok = res.ok;
                if (self->customConnectionBusy_) {
                    self->customConnectionBusy_ = false;
                    emit self->customConnectionChanged();
                }
                const auto kind = res.ok ? CustomConnectionErrorKind::None
                                         : CustomConnectionErrorKind::TransportMessage;
                emit self->customConnectionFinished(res.ok, QStringLiteral("moonlight"), res.hostId,
                                                    res.hostLabel, res.needsPairing, kind,
                                                    res.error);
            },
            timeoutMs);
    } else {
        wifi_->connectCustomAddress(
            address, name,
            [self, gen, sync](const net::WifiConnectionManager::CustomSatelliteResult& res) {
                if (self == nullptr || gen != self->customConnGeneration_) { return; }
                sync->settled = true;
                sync->ok = res.ok;
                if (self->customConnectionBusy_) {
                    self->customConnectionBusy_ = false;
                    emit self->customConnectionChanged();
                }
                const auto kind = res.ok ? CustomConnectionErrorKind::None
                                         : CustomConnectionErrorKind::TransportMessage;
                emit self->customConnectionFinished(res.ok, QStringLiteral("satellite"),
                                                    res.serverId, res.serverLabel, res.needsPairing,
                                                    kind, res.error);
            },
            udpPort, timeoutMs);
    }
    return sync->settled ? sync->ok : true;
}

bool ConnectionCoordinator::addCustomConnectionAuto(const QString& address, const QString& name,
                                                    const QString& protocolOverride, int udpPort) {
    const auto parsed = dish::net::parseAddressTarget(address.toStdString());
    if (!parsed.valid) {
        emit customConnectionFinished(false, QStringLiteral("auto"), QString(), QString(), false,
                                      CustomConnectionErrorKind::InvalidAddress,
                                      models::UserNotice{});
        return false;
    }

    auto overrideEnum = dish::net::ExplicitProtocolChoice::Auto;
    if (protocolOverride == QLatin1String("satellite")) {
        overrideEnum = dish::net::ExplicitProtocolChoice::Satellite;
    } else if (protocolOverride == QLatin1String("moonlight") ||
               protocolOverride == QLatin1String("gamestream")) {
        overrideEnum = dish::net::ExplicitProtocolChoice::GameStream;
    } else if (protocolOverride == QLatin1String("punktfunk")) {
        overrideEnum = dish::net::ExplicitProtocolChoice::Punktfunk;
    }

    const auto plan = dish::net::buildAutoProbePlan(parsed, overrideEnum);
    if (plan.empty()) {
        emit customConnectionFinished(false, QStringLiteral("auto"), QString(), QString(), false,
                                      CustomConnectionErrorKind::InvalidAddress,
                                      models::UserNotice{});
        return false;
    }
    if (plan.size() == 1U) {
        const auto& target = plan.front();
        if (target.protocol == dish::net::HostProtocolKind::GameStream ||
            target.protocol == dish::net::HostProtocolKind::Punktfunk) {
            return addCustomConnection(QStringLiteral("moonlight"), address, name, udpPort,
                                       target.timeoutMs);
        }
        return addCustomConnection(QStringLiteral("satellite"), address, name, udpPort,
                                   target.timeoutMs);
    }

    int satTimeoutMs = dish::net::kAutoProbeLanTimeoutMs;
    int moonTimeoutMs = dish::net::kAutoProbeLanTimeoutMs;
    for (const auto& target : plan) {
        if (target.protocol == dish::net::HostProtocolKind::Satellite) {
            satTimeoutMs = target.timeoutMs;
        } else if (target.protocol == dish::net::HostProtocolKind::GameStream) {
            moonTimeoutMs = target.timeoutMs;
        }
    }

    cancelCustomConnection();
    const std::uint64_t gen = ++customConnGeneration_;
    customConnectionBusy_ = true;
    emit customConnectionChanged();

    struct ParallelProbeState {
        bool satDone = false;
        bool moonDone = false;
        bool finished = false;
        net::WifiConnectionManager::CustomSatelliteResult satRes;
        net::MoonlightManager::CustomMoonlightResult moonRes;
    };
    auto st = std::make_shared<ParallelProbeState>();
    QPointer<ConnectionCoordinator> self(this);

    auto settle = [self, gen, st]() {
        if (self == nullptr || gen != self->customConnGeneration_ || st->finished) { return; }
        // A paired Satellite holds the highest possible probePriority (1050) and can finish
        // immediately without waiting for the Moonlight probe to time out.
        if (st->satDone && st->satRes.ok && !st->satRes.needsPairing) {
            st->finished = true;
            if (self->moonlight_ != nullptr) { self->moonlight_->cancelCustomProbe(); }
            self->customConnectionBusy_ = false;
            emit self->customConnectionChanged();
            emit self->customConnectionFinished(
                true, QStringLiteral("satellite"), st->satRes.serverId, st->satRes.serverLabel,
                st->satRes.needsPairing, CustomConnectionErrorKind::None, models::UserNotice{});
            return;
        }
        if (!st->satDone || !st->moonDone) { return; }

        st->finished = true;
        self->customConnectionBusy_ = false;
        emit self->customConnectionChanged();

        std::vector<dish::net::ProbeAnswer> answers;
        if (st->satRes.ok) {
            dish::net::ProbeAnswer satAns{};
            satAns.protocol = dish::net::HostProtocolKind::Satellite;
            satAns.paired = !st->satRes.needsPairing;
            answers.push_back(satAns);
        }
        if (st->moonRes.ok) {
            dish::net::ProbeAnswer moonAns{};
            moonAns.protocol = dish::net::HostProtocolKind::GameStream;
            moonAns.paired = !st->moonRes.needsPairing;
            answers.push_back(moonAns);
        }
        const auto outcome = dish::net::resolveAutoProbeOutcome(std::move(answers));
        if (outcome.kind == dish::net::AutoProbeOutcome::Kind::Unreachable) {
            emit self->customConnectionFinished(false, QStringLiteral("auto"), QString(), QString(),
                                                false, CustomConnectionErrorKind::UnreachableAll,
                                                models::UserNotice{});
            return;
        }
        if (outcome.primary.protocol == dish::net::HostProtocolKind::Satellite) {
            emit self->customConnectionFinished(
                true, QStringLiteral("satellite"), st->satRes.serverId, st->satRes.serverLabel,
                st->satRes.needsPairing, CustomConnectionErrorKind::None, models::UserNotice{});
            return;
        }
        emit self->customConnectionFinished(true, QStringLiteral("moonlight"), st->moonRes.hostId,
                                            st->moonRes.hostLabel, st->moonRes.needsPairing,
                                            CustomConnectionErrorKind::None, models::UserNotice{});
    };

    wifi_->connectCustomAddress(
        address, name,
        [st, settle](const net::WifiConnectionManager::CustomSatelliteResult& res) {
            st->satDone = true;
            st->satRes = res;
            settle();
        },
        udpPort, satTimeoutMs);

    if (!st->finished) {
        if (moonlight_ != nullptr) {
            moonlight_->probeCustomHost(
                address, name,
                [st, settle](const net::MoonlightManager::CustomMoonlightResult& res) {
                    st->moonDone = true;
                    st->moonRes = res;
                    settle();
                },
                moonTimeoutMs);
        } else {
            st->moonDone = true;
        }
        settle();
    }
    return true;
}

} // namespace dish::composer
