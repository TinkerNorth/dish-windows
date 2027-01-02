// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Durable storage for the Moonlight path: the client's persistent identity
// (self-signed cert + key), the remembered host list, and the per-host pinned
// server certificate. Co-tenants the shared connection-store QSettings file,
// kept disjoint from the Satellite keys by the prefixes in SettingsKeys.h.
//
// The private key is stored wrapped by the platform cipher (DPAPI, scoped to
// the Windows account), exactly like the Satellite pairing key; the
// certificate beside it is public and stays as it is. A key an older build
// wrote in plaintext is wrapped in place on construction. `cipher` is injected
// for the tests; null means the real DPAPI.

#pragma once

#include "Models/MoonlightHost.h"
#include "core/moonlight/MoonlightIdentity.h"
#include "repository/InstallIdentity.h"
#include "repository/SecretCipher.h"

#include <QList>
#include <QSettings>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>

namespace dish::repository {

class MoonlightHostRepository {
  public:
    // nullptr backs it on the shared HKCU store; tests pass a temp QSettings.
    explicit MoonlightHostRepository(std::shared_ptr<QSettings> settings = nullptr,
                                     std::shared_ptr<source::SecretCipher> cipher = nullptr,
                                     std::shared_ptr<InstallIdentity> identity = nullptr);

    // The client's Moonlight identity, generated and persisted on first call.
    // nullopt only if generation failed (an OpenSSL error).
    std::optional<moonlight::Identity> getOrCreateIdentity();

    // The uniqueid every GameStream request carries, minted once per install.
    // Moonlight clients traditionally share one constant here, but a host keys
    // its pending pairings and session ownership on it, so two installs behind
    // one value collide the moment both pair with the same host. The other two
    // Dish clients mint theirs; this is the same sixteen hex digits.
    QString getOrCreateUniqueId();

    QList<models::MoonlightHost> hosts() const;
    void rememberHost(const models::MoonlightHost& host);
    void forgetHost(const QString& id);

    // Per-host TOFU pin of the server certificate PEM.
    std::optional<QString> serverCert(const QString& id) const;
    void setServerCert(const QString& id, const QString& certPem);
    // Drop the pin while keeping the host. The answer to a host that has
    // announced a new identity: the pin we hold is the OLD host's, so refusing
    // its certificate protects nothing and would leave the user with no way to
    // pair again at all. Forgetting the host clears it too.
    void clearServerCert(const QString& id);

    // The standing bindings. A binding survives the host being unreachable and
    // the pairing being lost, because it is an intent rather than a connection.
    QList<models::MoonlightBinding> bindings() const;
    std::optional<models::MoonlightBinding> binding(const QString& slotId) const;
    // A pad's slot id lasts one run. Records that name their pad wait under a
    // key no pad of this run can have until that pad appears again.
    void dropPadNumbers();
    void rememberBinding(const models::MoonlightBinding& binding);
    void forgetBinding(const QString& slotId);
    // Every binding that drove one host. A binding is an intent to drive THAT
    // host, so forgetting the host retires it rather than leaving it pointing at
    // a pairing that no longer exists.
    void forgetBindingsForHost(const QString& hostId);
    bool hostsCorrupt() const;
    bool bindingsCorrupt() const;

  private:
    std::optional<QList<models::MoonlightHost>> readHosts() const; // assumes mutex_ held
    void writeHosts(const QList<models::MoonlightHost>& hosts);
    std::optional<QList<models::MoonlightBinding>> readBindings() const; // assumes mutex_ held
    void writeBindings(const QList<models::MoonlightBinding>& bindings);

    std::shared_ptr<QSettings> settings_;
    std::shared_ptr<InstallIdentity> identity_;
    mutable std::mutex mutex_;
};

} // namespace dish::repository
