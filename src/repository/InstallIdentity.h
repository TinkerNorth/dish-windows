// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// InstallIdentity — THE ONE OWNER of this Windows installation's device identity
// (X-1 / WIN-10): Satellite's `deviceId`, the machine-binding mark `install_machine`,
// and Moonlight's `moonlight_uniqueid` + client certificate/private key.
//
// Settled once at startup before any repository or network manager reads identity.
// Handles all four canonical cases:
//   1. First run (MintFresh): mints fresh ids, writes local machine anchor & mark.
//   2. Same machine (Keep / Adopt): preserves ids, pairing keys, and Moonlight cert.
//   3. Copied / cloned install (Renew): clears device-bound secrets & old ids FIRST,
//      mints fresh ids, writes new local anchor, and records `install_machine` LAST.
//   4. Transient unreadable anchor/store (DeferUnreadable): preserves everything
//      untouched (X-15) and never wipes pairings.

#pragma once

#include "core/moonlight/MoonlightIdentity.h"
#include "core/reducer/InstallIdentityVerdict.h"
#include "repository/MachineAnchorPort.h"
#include "repository/SecretCipher.h"

#include <QSettings>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace dish::repository {

enum class InstallStanding : std::uint8_t {
    // Whatever the stores hold belongs to this PC.
    Own,
    // Renewal could not complete cleanly (e.g. QSettings or anchor write failed);
    // this run refuses to read/write prior pairing keys or mint Moonlight certs,
    // and leaves `install_machine` mismatched so the next start retries.
    Mixed,
};

struct SettledIdentity {
    InstallStanding standing = InstallStanding::Own;
    reducer::InstallIdentityVerdict verdict = reducer::InstallIdentityVerdict::Keep;
    bool renewed = false;
    QString deviceId;
    QString moonlightUniqueId;
};

class InstallIdentity {
  public:
    struct Generators {
        std::function<QString()> mintDeviceId;
        std::function<QString()> mintMoonlightUniqueId;
        std::function<std::string()> mintAnchorToken;
    };

    explicit InstallIdentity(std::shared_ptr<QSettings> settings = nullptr,
                             std::shared_ptr<MachineAnchorPort> anchor = nullptr,
                             std::shared_ptr<source::SecretCipher> cipher = nullptr,
                             Generators generators = {});

    // Runs once at startup before any store reads device identity or pairing keys.
    SettledIdentity settle();

    // Stable per-install Satellite device id (`deviceId`). One owner.
    QString deviceId();

    // Stable per-install Moonlight `uniqueid` (16 uppercase hex digits). One owner.
    QString moonlightUniqueId();

    // Persistent Moonlight client certificate + DPAPI-wrapped private key. One owner.
    // Returns nullopt under Mixed standing or OpenSSL generation failure.
    std::optional<moonlight::Identity> moonlightIdentity();

    InstallStanding standing() const;
    bool isMixedStanding() const { return standing() == InstallStanding::Mixed; }
    bool isDeferringPersistence() const;
    std::optional<SettledIdentity> lastSettled() const;

    static QString defaultMintDeviceId();
    static QString defaultMintMoonlightUniqueId();
    static std::string defaultMintAnchorToken();

  private:
    bool hasAnyDeviceBoundSecretsLocked() const;
    bool clearDeviceBoundStateLocked();
    void wrapLegacyMoonlightKeyLocked();
    QString readOrMintDeviceIdLocked(bool allowPersist);
    QString readOrMintMoonlightUniqueIdLocked(bool allowPersist);
    SettledIdentity settleKeepLocked();
    SettledIdentity settleDeferUnreadableLocked();
    SettledIdentity settleAdoptLocked(const reducer::InstallIdentitySnapshot& snap);
    SettledIdentity settleMintFreshLocked(const reducer::InstallIdentitySnapshot& snap);
    SettledIdentity settleRenewLocked(const reducer::InstallIdentitySnapshot& snap);

    std::shared_ptr<QSettings> settings_;
    std::shared_ptr<MachineAnchorPort> anchor_;
    std::shared_ptr<source::SecretCipher> cipher_;
    Generators generators_;

    mutable std::mutex mutex_;
    InstallStanding standing_ = InstallStanding::Own;
    bool deferPersistence_ = false;
    std::optional<SettledIdentity> settled_;
    QString cachedDeviceId_;
    QString cachedMoonlightUniqueId_;
};

} // namespace dish::repository
