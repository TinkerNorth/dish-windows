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

namespace {

// Kept at the Qt boundary so the composer and reducers carry no Network
// dependency.
reducer::SessionPresence presenceOf(net::SessionState state) {
    switch (state) {
    case net::SessionState::Idle:
        return reducer::SessionPresence::Idle;
    case net::SessionState::Linking:
        return reducer::SessionPresence::Linking;
    case net::SessionState::Live:
        return reducer::SessionPresence::Live;
    case net::SessionState::Faltering:
        return reducer::SessionPresence::Faltering;
    case net::SessionState::Stale:
    default:
        return reducer::SessionPresence::Stale;
    }
}

} // namespace

ConnectionCoordinator::ConnectionCoordinator(net::WifiConnectionManager* wifi,
                                             net::ConnectionHub* hub, QObject* parent)
    : QObject(parent), wifi_(wifi), hub_(hub), sessions_({}), remembered_({}), discoveredIds_({}),
      bindings_({}), staleIds_({}) {
    composer_ = std::make_unique<ConnectionsComposer>(sessions_, remembered_, discoveredIds_,
                                                      bindings_, staleIds_);
    composerSub_ = composer_->state().subscribe(
        [this](const std::vector<ConnectionRow>&) { emit connectionsChanged(); },
        /*emitCurrent=*/false);

    QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this, [this] {
        refreshSessions();
        refreshRemembered();
    });
    QObject::connect(wifi_, &net::WifiConnectionManager::discoveredChanged, this, [this] {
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
    refreshSessions();
    refreshRemembered();
    refreshDiscovered();
    refreshBindings();
}

ConnectionCoordinator::~ConnectionCoordinator() = default;

void ConnectionCoordinator::refreshSessions() {
    std::vector<SessionSnapshot> next;
    std::vector<std::string> stale;
    const auto& conns = wifi_->connections();
    next.reserve(static_cast<std::size_t>(conns.size()));
    for (auto it = conns.begin(); it != conns.end(); ++it) {
        const net::WifiConnection* conn = it.value();
        if (conn == nullptr) { continue; }
        const auto& server = conn->server();
        SessionSnapshot s;
        s.id = conn->id().toStdString();
        s.presence = presenceOf(conn->state());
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
        // Mark the id stale too, so a remembered row at the same id keeps
        // reading "Needs pairing" after the live row is gone.
        if (conn->state() == net::SessionState::Stale) {
            stale.push_back(conn->id().toStdString());
        }
    }
    std::sort(next.begin(), next.end(),
              [](const SessionSnapshot& a, const SessionSnapshot& b) { return a.id < b.id; });
    std::sort(stale.begin(), stale.end());
    sessions_.set(std::move(next));
    staleIds_.set(std::move(stale));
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

void ConnectionCoordinator::disconnectConnection(const QString& connectionId) {
    wifi_->disconnect(connectionId);
}

void ConnectionCoordinator::prepareForSleep() { wifi_->prepareForSleep(); }

void ConnectionCoordinator::resumeFromSleep() { wifi_->resumeFromSleep(); }

void ConnectionCoordinator::cancelCustomConnection() {
    ++customConnGeneration_;
    if (wifi_ != nullptr) { wifi_->cancelCustomConnect(); }
    if (moonlight_ != nullptr) { moonlight_->cancelCustomProbe(); }
    if (customConnectionBusy_) {
        customConnectionBusy_ = false;
        emit customConnectionChanged();
    }
}

bool ConnectionCoordinator::addCustomConnection(const QString& transport, const QString& address,
                                                const QString& name, int udpPort) {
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
                                                    res.errorMessage);
            });
    } else {
        if (wifi_ == nullptr) {
            customConnectionBusy_ = false;
            emit customConnectionChanged();
            return false;
        }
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
                                                    kind, res.errorMessage);
            },
            udpPort);
    }
    return sync->settled ? sync->ok : true;
}

bool ConnectionCoordinator::addCustomConnectionAuto(const QString& address, const QString& name,
                                                    const QString& protocolOverride, int udpPort) {
    const auto parsed = dish::net::parseAddressTarget(address.toStdString());
    if (!parsed.valid) {
        emit customConnectionFinished(false, QStringLiteral("auto"), QString(), QString(), false,
                                      CustomConnectionErrorKind::InvalidAddress, QString());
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
    if (plan.size() == 1U) {
        const auto kind = plan.front().protocol;
        if (kind == dish::net::HostProtocolKind::GameStream ||
            kind == dish::net::HostProtocolKind::Punktfunk) {
            return addCustomConnection(QStringLiteral("moonlight"), address, name, udpPort);
        }
        return addCustomConnection(QStringLiteral("satellite"), address, name, udpPort);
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
        if (st->satDone && st->satRes.ok) {
            st->finished = true;
            if (self->moonlight_ != nullptr) { self->moonlight_->cancelCustomProbe(); }
            self->customConnectionBusy_ = false;
            emit self->customConnectionChanged();
            emit self->customConnectionFinished(
                true, QStringLiteral("satellite"), st->satRes.serverId, st->satRes.serverLabel,
                st->satRes.needsPairing, CustomConnectionErrorKind::None, QString());
            return;
        }
        if (st->satDone && !st->satRes.ok && st->moonDone && st->moonRes.ok) {
            st->finished = true;
            self->customConnectionBusy_ = false;
            emit self->customConnectionChanged();
            emit self->customConnectionFinished(
                true, QStringLiteral("moonlight"), st->moonRes.hostId, st->moonRes.hostLabel,
                st->moonRes.needsPairing, CustomConnectionErrorKind::None, QString());
            return;
        }
        if (st->satDone && st->moonDone) {
            st->finished = true;
            self->customConnectionBusy_ = false;
            emit self->customConnectionChanged();
            if (st->moonRes.ok) {
                emit self->customConnectionFinished(
                    true, QStringLiteral("moonlight"), st->moonRes.hostId, st->moonRes.hostLabel,
                    st->moonRes.needsPairing, CustomConnectionErrorKind::None, QString());
            } else {
                emit self->customConnectionFinished(
                    false, QStringLiteral("auto"), QString(), QString(), false,
                    CustomConnectionErrorKind::UnreachableAll, QString());
            }
        }
    };

    if (wifi_ != nullptr) {
        wifi_->connectCustomAddress(
            address, name,
            [st, settle](const net::WifiConnectionManager::CustomSatelliteResult& res) {
                st->satDone = true;
                st->satRes = res;
                settle();
            },
            udpPort);
    } else {
        st->satDone = true;
    }

    if (!st->finished) {
        if (moonlight_ != nullptr) {
            moonlight_->probeCustomHost(
                address, name,
                [st, settle](const net::MoonlightManager::CustomMoonlightResult& res) {
                    st->moonDone = true;
                    st->moonRes = res;
                    settle();
                });
        } else {
            st->moonDone = true;
        }
        settle();
    }
    return true;
}

} // namespace dish::composer
