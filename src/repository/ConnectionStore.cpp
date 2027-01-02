// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/ConnectionStore.h"

#include "repository/SettingsKeys.h"

#include <QSet>
#include <QStringList>

#include <utility>

namespace dish::repository {

namespace {

// Must stay identical to WifiConnection::idFor (server.id()): the session
// manager files a satellite's pairing key under that id, so any divergence
// orphans the key.
QString idForServer(const models::DiscoveredServer& server) { return server.id(); }

bool isBlank(const QString& s) { return s.trimmed().isEmpty(); }

// One-time in-place upgrade: older installs kept the remembered list under
// "wifi_list" and pairing keys under "wifi_shared_key/<id>". Copying them into
// the current namespaces is what spares those users a forced re-pair.
// Idempotent: a value already under its current name is never overwritten.
void migrateLegacyNamespaces(QSettings& settings) {
    if (!settings.contains(QLatin1String(keys::kSatelliteListKey)) &&
        settings.contains(QLatin1String(keys::kLegacyWifiListKey))) {
        settings.setValue(QLatin1String(keys::kSatelliteListKey),
                          settings.value(QLatin1String(keys::kLegacyWifiListKey)));
    }
    const QString legacyPrefix = QLatin1String(keys::kLegacySharedKeyPrefix);
    QStringList legacyKeys;
    for (const auto& key : settings.allKeys()) {
        if (key.startsWith(legacyPrefix)) { legacyKeys.append(key); }
    }
    for (const auto& legacyKey : legacyKeys) {
        const QString id = legacyKey.mid(legacyPrefix.size());
        const QString newKey = QLatin1String(keys::kSharedKeyPrefix) + id;
        if (!settings.contains(newKey)) { settings.setValue(newKey, settings.value(legacyKey)); }
        // Dropped once the current name holds the key. The key repository wraps that one with
        // DPAPI, so a copy left here is the same secret in plaintext beside it, and the next
        // launch would carry it back after a Forget.
        settings.remove(legacyKey);
    }
}

} // namespace

ConnectionStore::ConnectionStore(std::shared_ptr<QSettings> settings,
                                 std::shared_ptr<InstallIdentity> identity)
    : settings_(settings
                    ? std::move(settings)
                    : std::make_shared<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish"))),
      identity_(identity ? std::move(identity) : std::make_shared<InstallIdentity>(settings_)),
      satellites_(nullptr), screenGrants_(nullptr), keys_(nullptr), pins_(nullptr) {
    const bool allowInitMutation =
        !identity_->isMixedStanding() && !identity_->isDeferringPersistence();
    if (allowInitMutation) { migrateLegacyNamespaces(*settings_); }
    satellites_ = std::make_unique<RememberedSatelliteRepository>(settings_);
    screenGrants_ = std::make_unique<RememberedScreenGrantRepository>(settings_, identity_);
    keys_ = std::make_unique<SatelliteSharedKeyRepository>(settings_, nullptr, allowInitMutation);
    pins_ = std::make_unique<SatellitePinRepository>(settings_);
}

QString ConnectionStore::getOrCreateDeviceId() { return identity_->deviceId(); }

QList<models::RememberedWifi> ConnectionStore::remembered() const {
    const auto all = satellites_->all();
    return {all.begin(), all.end()};
}

bool ConnectionStore::refreshKnownBox(const models::DiscoveredServer& server) {
    // A stable row is one that DID advertise a machineId; refreshing it in place
    // is what stops an ip:port ghost being minted beside it.
    for (const auto& row : satellites_->all()) {
        if (!isBlank(row.machineId) && row.ip == server.ip && row.udpPort == server.udpPort) {
            models::RememberedWifi refreshed = row;
            refreshed.name = server.name;
            refreshed.pairPort = server.pairPort;
            refreshed.httpPort = server.httpPort;
            if (!server.hostname.isEmpty()) { refreshed.hostname = server.hostname; }
            if (!server.macAddress.isEmpty()) { refreshed.macAddress = server.macAddress; }
            if (refreshed != row) { satellites_->put(refreshed.id, refreshed); }
            return true;
        }
    }
    return false;
}

ConnectionStore::InheritedFields
ConnectionStore::collapseLegacyGhosts(const models::DiscoveredServer& server, const QString& id) {
    // Carry each ghost's pairing key, hostname and MAC forward to the stable id,
    // but never over an existing one — the stable row's own key wins.
    InheritedFields inherited;
    for (const auto& row : satellites_->all()) {
        if (isBlank(row.machineId) && row.ip == server.ip && row.udpPort == server.udpPort) {
            if (inherited.hostname.isEmpty() && !row.hostname.isEmpty()) {
                inherited.hostname = row.hostname;
            }
            if (inherited.macAddress.isEmpty() && !row.macAddress.isEmpty()) {
                inherited.macAddress = row.macAddress;
            }
            keys_->move(row.id, id);
            screenGrants_->move(row.id, id);
            satellites_->remove(row.id);
        }
    }
    return inherited;
}

bool ConnectionStore::anotherRowUsesIp(const QString& ip, const QString& excludeId) const {
    if (ip.isEmpty()) { return false; }
    for (const auto& row : satellites_->all()) {
        if (row.id != excludeId && row.ip == ip) { return true; }
    }
    return false;
}

bool ConnectionStore::migratePinOnAddressChange(const std::optional<QString>& oldIp,
                                                const QString& newIp, const QString& movingId) {
    // Never overwrite a different trusted pin at `newIp`, and never drop `*oldIp`
    // while another remembered row still shares it or when the migration is refused.
    if (!oldIp.has_value() || *oldIp == newIp) { return true; }
    const auto oldPin = pins_->pinnedFingerprint(*oldIp);
    if (!oldPin.has_value()) { return true; }
    const auto newPin = pins_->pinnedFingerprint(newIp);
    if (newPin.has_value() && *newPin != *oldPin) { return false; }
    if (!newPin.has_value()) { pins_->pin(newIp, *oldPin); }
    if (!anotherRowUsesIp(*oldIp, movingId)) { pins_->forget(*oldIp); }
    return true;
}

void ConnectionStore::rememberSatellite(const models::DiscoveredServer& server) {
    // A beacon without a machineId never mints a fresh row.
    if (isBlank(server.machineId) && refreshKnownBox(server)) { return; }

    const QString id = idForServer(server);
    const auto existing = satellites_->get(id);
    const std::optional<QString> oldIp =
        existing.has_value() ? std::optional<QString>(existing->ip) : std::nullopt;
    if (!migratePinOnAddressChange(oldIp, server.ip, id)) { return; }

    InheritedFields inherited;
    if (!isBlank(server.machineId)) { inherited = collapseLegacyGhosts(server, id); }

    models::RememberedWifi row;
    row.id = id;
    row.name = server.name;
    row.ip = server.ip;
    row.udpPort = server.udpPort;
    row.pairPort = server.pairPort;
    row.httpPort = server.httpPort;
    row.machineId = server.machineId;
    if (!server.hostname.isEmpty()) {
        row.hostname = server.hostname;
    } else if (existing.has_value() && !existing->hostname.isEmpty()) {
        row.hostname = existing->hostname;
    } else {
        row.hostname = std::move(inherited.hostname);
    }
    if (!server.macAddress.isEmpty()) {
        row.macAddress = server.macAddress;
    } else if (existing.has_value() && !existing->macAddress.isEmpty()) {
        row.macAddress = existing->macAddress;
    } else {
        row.macAddress = std::move(inherited.macAddress);
    }
    if (!existing.has_value() || *existing != row) { satellites_->put(id, row); }
}

void ConnectionStore::refreshFromDiscovery(const QList<models::DiscoveredServer>& discovered) {
    const auto rows = satellites_->all();
    QSet<QString> knownIds;
    for (const auto& r : rows) { knownIds.insert(r.id); }

    for (const auto& server : discovered) {
        // A beacon without a machineId never re-points a remembered row.
        if (isBlank(server.machineId)) { continue; }
        const QString id = idForServer(server);
        bool eligible = knownIds.contains(id);
        if (!eligible) {
            // Or a legacy ip:port row this stable server is the upgrade of.
            for (const auto& r : rows) {
                if (isBlank(r.machineId) && r.ip == server.ip && r.udpPort == server.udpPort) {
                    eligible = true;
                    break;
                }
            }
        }
        if (eligible) { rememberSatellite(server); }
    }
}

RepointResult ConnectionStore::repointRememberedAddress(const QString& id, const QString& newIp) {
    const auto existing = satellites_->get(id);
    if (!existing.has_value() || newIp.isEmpty()) {
        return {RepointStatus::NotFound, std::nullopt};
    }
    return repointRememberedAddress(id, newIp, existing->hostname, 0, 0, 0);
}

RepointResult ConnectionStore::repointRememberedAddress(const QString& id, const QString& newIp,
                                                        const QString& newHostname, int newHttpPort,
                                                        int newPairPort, int newUdpPort) {
    const auto existing = satellites_->get(id);
    if (!existing.has_value() || newIp.isEmpty()) {
        return {RepointStatus::NotFound, std::nullopt};
    }

    models::RememberedWifi updated = *existing;
    updated.ip = newIp;
    updated.hostname = newHostname;
    if (newHttpPort > 0) { updated.httpPort = newHttpPort; }
    if (newPairPort > 0) { updated.pairPort = newPairPort; }
    if (newUdpPort > 0) { updated.udpPort = newUdpPort; }

    if (updated == *existing) { return {RepointStatus::Unchanged, *existing}; }

    const QString newId = idForServer(updated.toDiscovered());
    if (newId != id && satellites_->get(newId).has_value()) {
        return {RepointStatus::RowCollision, std::nullopt};
    }

    if (updated.ip != existing->ip && !migratePinOnAddressChange(existing->ip, newIp, id)) {
        return {RepointStatus::PinConflict, std::nullopt};
    }
    if (newId != id) {
        keys_->move(id, newId);
        screenGrants_->move(id, newId);
        updated.id = newId;
        satellites_->put(newId, updated);
        satellites_->remove(id);
    } else {
        satellites_->put(id, updated);
    }
    return {RepointStatus::Updated, std::move(updated)};
}

void ConnectionStore::forgetSatellite(const QString& id) {
    // Pin is keyed by IP; drop it via the row's IP before the row goes,
    // unless another remembered satellite still shares that IP.
    if (const auto row = satellites_->get(id)) {
        if (!anotherRowUsesIp(row->ip, id)) { pins_->forget(row->ip); }
    }
    // Key before row: a crash mid-forget then leaves a re-pairable row rather
    // than an orphaned key.
    keys_->remove(id);
    screenGrants_->remove(id);
    satellites_->remove(id);
}

std::optional<QString> ConnectionStore::satelliteSharedKey(const QString& id) const {
    if (identity_->isMixedStanding()) { return std::nullopt; }
    return keys_->get(id);
}

void ConnectionStore::setSatelliteSharedKey(const QString& id, const QString& keyHex) {
    if (identity_->isMixedStanding()) { return; }
    keys_->put(id, keyHex);
}

void ConnectionStore::refuseSatelliteSharedKey(const QString& id) {
    if (identity_->isMixedStanding()) { return; }
    keys_->refuse(id);
}

bool ConnectionStore::isSatelliteSharedKeyRefused(const QString& id) const {
    if (identity_->isMixedStanding()) { return false; }
    return keys_->isRefused(id);
}

} // namespace dish::repository
