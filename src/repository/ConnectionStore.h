// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ConnectionStore — Coordinator over the three trust+identity repos (remembered
// list, pairing keys, cert pins). It re-exposes them by reference (never
// mirrored) so the TLS seam and the session manager read the SAME stores, and it
// owns the identity rules:
//
//   * machineId is the stable identity — a box re-appearing at a new IP under
//     the same machineId folds its legacy "ip:port" ghost row and carries the
//     cert pin + pairing key across, so an address change never forces a re-pair.
//   * a beacon WITHOUT a machineId refreshes an existing stable row at the same
//     address in place rather than minting an "ip:port" ghost.
//   * forget() drops the row + its pairing key + its cert pin together.

#pragma once

#include "Models/Models.h"
#include "repository/InstallIdentity.h"
#include "repository/RememberedSatelliteRepository.h"
#include "repository/RememberedScreenGrantRepository.h"
#include "repository/SatellitePinRepository.h"
#include "repository/SatelliteSharedKeyRepository.h"

#include <QList>
#include <QSettings>
#include <QString>

#include <cstdint>
#include <memory>
#include <optional>

namespace dish::repository {

enum class RepointStatus : std::uint8_t {
    Updated,
    Unchanged,
    NotFound,
    RowCollision,
    PinConflict,
};

struct RepointResult {
    RepointStatus status = RepointStatus::NotFound;
    std::optional<models::RememberedWifi> row;

    bool ok() const {
        return status == RepointStatus::Updated || status == RepointStatus::Unchanged;
    }
};

class ConnectionStore {
  public:
    // nullptr backs all repos on the shared HKCU store; tests pass one
    // shared QSettings so namespace isolation and migration stay observable.
    // `identity` is the single settled InstallIdentity owner when supplied by
    // the composition root (AppModel).
    explicit ConnectionStore(std::shared_ptr<QSettings> settings = nullptr,
                             std::shared_ptr<InstallIdentity> identity = nullptr);

    // The stable per-install device id (the X-Device-Id machineId). One owner.
    QString getOrCreateDeviceId();

    InstallIdentity& installIdentity() { return *identity_; }
    const InstallIdentity& installIdentity() const { return *identity_; }

    SatellitePinRepository& pins() { return *pins_; }
    SatelliteSharedKeyRepository& sharedKeys() { return *keys_; }
    RememberedSatelliteRepository& satellites() { return *satellites_; }
    RememberedScreenGrantRepository& screenGrants() { return *screenGrants_; }

    QList<models::RememberedWifi> remembered() const;

    // Upsert a satellite seen by discovery / confirmed by a session, applying the
    // identity rules above. Idempotent: an identical row is not re-written.
    void rememberSatellite(const models::DiscoveredServer& server);

    // Re-point ONLY already-remembered rows from a fresh scan. Never adds an
    // un-remembered satellite; a beacon without a machineId never re-points.
    void refreshFromDiscovery(const QList<models::DiscoveredServer>& discovered);

    // Re-points a remembered satellite to `newIp` after asynchronous hostname
    // re-resolution, migrating its TLS pin (and pairing key + id when the row
    // has no machineId). Refuses with PinConflict when `newIp` already trusts a
    // different fingerprint, and RowCollision when a legacy id already exists.
    RepointResult repointRememberedAddress(const QString& id, const QString& newIp);

    // Re-points a remembered satellite's IP, optional hostname, and ports
    // (0 leaves a port unchanged), preserving TLS pin safety and migrating
    // legacy keys/ids when needed.
    RepointResult repointRememberedAddress(const QString& id, const QString& newIp,
                                           const QString& newHostname, int newHttpPort,
                                           int newPairPort, int newUdpPort);

    void forgetSatellite(const QString& id);

    std::optional<QString> satelliteSharedKey(const QString& id) const;
    void setSatelliteSharedKey(const QString& id, const QString& keyHex);
    // The satellite no longer takes the key (a terminal 401, close-notify(unpaired)): drops it,
    // leaving the row + cert pin, and keeps that it was refused until there is a new one.
    void refuseSatelliteSharedKey(const QString& id);
    bool isSatelliteSharedKeyRefused(const QString& id) const;

  private:
    struct InheritedFields {
        QString hostname;
        QString macAddress;
    };

    // Refresh an existing STABLE row at the server's address in place. Returns
    // true if it handled the server.
    bool refreshKnownBox(const models::DiscoveredServer& server);
    InheritedFields collapseLegacyGhosts(const models::DiscoveredServer& server, const QString& id);
    bool anotherRowUsesIp(const QString& ip, const QString& excludeId) const;
    // The cert pin is keyed by IP, so it has to follow the box to a new address.
    // Returns false (leaving both pins intact) when `newIp` already trusts a
    // different fingerprint than `*oldIp`.
    bool migratePinOnAddressChange(const std::optional<QString>& oldIp, const QString& newIp,
                                   const QString& movingId);

    std::shared_ptr<QSettings> settings_;
    std::shared_ptr<InstallIdentity> identity_;
    std::unique_ptr<RememberedSatelliteRepository> satellites_;
    std::unique_ptr<RememberedScreenGrantRepository> screenGrants_;
    std::unique_ptr<SatelliteSharedKeyRepository> keys_;
    std::unique_ptr<SatellitePinRepository> pins_;
};

} // namespace dish::repository
