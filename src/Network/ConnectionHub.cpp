// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "ConnectionHub.h"

#include <QSet>

#include <algorithm>

namespace dish::net {

ConnectionHub::ConnectionHub(WifiConnectionManager* wifi, ConnectionStore* store, QObject* parent)
    : ConnectionHub(wifi, store, SlotCapabilityCallbacks{}, parent) {}

ConnectionHub::ConnectionHub(WifiConnectionManager* wifi, ConnectionStore* store,
                             SlotCapabilityCallbacks callbacks, QObject* parent)
    : QObject(parent), wifi_(wifi), store_(store), callbacks_(std::move(callbacks)) {
    QObject::connect(wifi_, &WifiConnectionManager::poolChanged, this, &ConnectionHub::rebuild);
    // A scan moves Idle paired entries between Ready and Saved, so every row's
    // LinkState has to be re-derived.
    QObject::connect(wifi_, &WifiConnectionManager::discoveredChanged, this,
                     &ConnectionHub::rebuild);
    // Otherwise a rejected controller-add leaves a phantom binding: the slot card
    // claims it is bound while the satellite has no controller for it.
    QObject::connect(wifi_, &WifiConnectionManager::slotRegistrationFailed, this,
                     &ConnectionHub::unbind);
    rebuild();
}

// Every id the screen can show: one that has a live connection object, one that is only
// remembered, or both.
QSet<QString>
ConnectionHub::knownIds(const QHash<QString, models::RememberedWifi>& remembered) const {
    QSet<QString> ids;
    for (auto it = wifi_->connections().begin(); it != wifi_->connections().end(); ++it) {
        ids.insert(it.key());
    }
    for (auto it = remembered.begin(); it != remembered.end(); ++it) { ids.insert(it.key()); }
    return ids;
}

// Every slot currently bound to `id`, in deterministic sorted order.
QStringList ConnectionHub::boundSlotsFor(const QString& id) const {
    QStringList out;
    for (auto it = bindings_.begin(); it != bindings_.end(); ++it) {
        if (it.value() == id) { out.append(it.key()); }
    }
    out.sort();
    return out;
}

WifiConnection::SlotAttachSpec ConnectionHub::makeAttachSpec(const QString& slotId) const {
    WifiConnection::SlotAttachSpec spec;
    spec.slotId = slotId;
    spec.hasLightbar = callbacks_.lightbar && callbacks_.lightbar(slotId);
    spec.hasMotion = callbacks_.motion && callbacks_.motion(slotId);
    spec.hasRumble = callbacks_.rumble && callbacks_.rumble(slotId);
    spec.hasTriggerEffects = callbacks_.triggerEffects && callbacks_.triggerEffects(slotId);
    spec.hasPlayerLeds = callbacks_.playerLeds && callbacks_.playerLeds(slotId);
    spec.hasMic = callbacks_.mic && callbacks_.mic(slotId);
    spec.hasSpeaker = callbacks_.speaker && callbacks_.speaker(slotId);
    spec.hasHapticAudio = callbacks_.hapticAudio && callbacks_.hapticAudio(slotId);
    spec.hasExtendedButtons = callbacks_.extendedButtons && callbacks_.extendedButtons(slotId);
    spec.controllerType = callbacks_.controllerType ? callbacks_.controllerType(slotId) : 0;
    spec.touchpadMode =
        callbacks_.touchpadMode ? callbacks_.touchpadMode(slotId) : proto::kTouchpadModeOff;
    return spec;
}

// Null for an id whose server record is not usable, which is how a half-written remembered entry
// leaves the list rather than showing as a nameless row.
std::optional<models::ConnectionSummary>
ConnectionHub::summaryFor(const QString& id,
                          const QHash<QString, models::RememberedWifi>& remembered,
                          const QSet<QString>& discoveredIds) const {
    auto* conn = wifi_->get(id);
    const models::DiscoveredServer server =
        (conn != nullptr) ? conn->server() : remembered.value(id).toDiscovered();
    if (!server.isValid()) { return std::nullopt; }

    models::ConnectionSummary s;
    s.id = id;
    s.label = server.name.isEmpty() ? server.ip : server.name;
    s.detail = QStringLiteral("%1 • UDP %2").arg(server.ip).arg(server.udpPort);
    s.trust = wifi_->trust(id);
    s.live = reducer::satelliteLinkState(
        presenceOf(conn != nullptr ? conn->state() : SessionState::Idle), s.trust,
        discoveredIds.contains(id));
    s.boundSlotIds = boundSlotsFor(id);
    if (!s.boundSlotIds.isEmpty()) { s.boundSlotId = s.boundSlotIds.first(); }
    return s;
}

void ConnectionHub::rebuild() {
    QHash<QString, models::RememberedWifi> remembered;
    for (const auto& r : store_->remembered()) { remembered.insert(r.id, r); }

    QSet<QString> discoveredIds;
    for (const auto& s : wifi_->discoveredServers()) { discoveredIds.insert(s.id()); }

    const QSet<QString> ids = knownIds(remembered);
    QList<models::ConnectionSummary> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        if (auto s = summaryFor(id, remembered, discoveredIds)) { out.append(std::move(*s)); }
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.label < b.label; });
    summaries_ = std::move(out);
    emit changed();
}

QHash<QString, QString> ConnectionHub::bindings() const {
    std::lock_guard<thread::TrackedMutex> lock(bindingsMtx_);
    return bindings_;
}

void ConnectionHub::publishBindings(QHash<QString, QString> next) {
    std::lock_guard<thread::TrackedMutex> lock(bindingsMtx_);
    bindings_ = std::move(next);
}

std::optional<models::ConnectionSummary> ConnectionHub::summary(const QString& id) const {
    for (const auto& s : summaries_) {
        if (s.id == id) { return s; }
    }
    return std::nullopt;
}

void ConnectionHub::bind(const QString& slotId, const QString& connectionId) {
    QHash<QString, QString> current = bindings_;
    const QString previous = current.value(slotId);
    if (!previous.isEmpty() && previous != connectionId) {
        if (auto* const old = wifi_->get(previous)) { old->detachSlot(slotId); }
    }
    // Satellite supports up to 16 simultaneous controllers per host (hostSlotCapacity);
    // never evict other local slots bound to the same Satellite connection.
    current.insert(slotId, connectionId);
    publishBindings(std::move(current));
    rebuild();
    const WifiConnection::SlotAttachSpec spec = makeAttachSpec(slotId);
    if (auto* c = wifi_->get(connectionId)) {
        c->attachSlot(spec.slotId, spec.controllerType, spec.hasLightbar, spec.hasMotion,
                      spec.hasRumble, spec.touchpadMode, spec.hasTriggerEffects, spec.hasPlayerLeds,
                      spec.hasMic, spec.hasSpeaker, spec.hasHapticAudio, spec.hasExtendedButtons);
    }
}

void ConnectionHub::bindBatch(const QStringList& slotIds, const QString& connectionId) {
    if (slotIds.isEmpty()) { return; }
    if (slotIds.size() == 1) {
        bind(slotIds.first(), connectionId);
        return;
    }
    QHash<QString, QString> current = bindings_;
    for (const QString& slotId : slotIds) {
        const QString previous = current.value(slotId);
        if (!previous.isEmpty() && previous != connectionId) {
            if (auto* const old = wifi_->get(previous)) { old->detachSlot(slotId); }
        }
        current.insert(slotId, connectionId);
    }
    publishBindings(std::move(current));
    rebuild();
    if (auto* c = wifi_->get(connectionId)) {
        QList<WifiConnection::SlotAttachSpec> specs;
        specs.reserve(slotIds.size());
        for (const QString& slotId : slotIds) { specs.append(makeAttachSpec(slotId)); }
        c->attachSlotsBatch(specs);
    }
}

void ConnectionHub::unbind(const QString& slotId) {
    if (!bindings_.contains(slotId)) { return; }
    QHash<QString, QString> remaining = bindings_;
    const auto cid = remaining.take(slotId);
    publishBindings(std::move(remaining));
    if (auto* c = wifi_->get(cid)) { c->detachSlot(slotId); }
    rebuild();
}

std::optional<models::ConnectionSummary>
ConnectionHub::boundConnection(const QString& slotId) const {
    const auto cid = bindings_.value(slotId);
    if (cid.isEmpty()) { return std::nullopt; }
    return summary(cid);
}

} // namespace dish::net
