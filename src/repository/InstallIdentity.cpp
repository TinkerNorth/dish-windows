// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/InstallIdentity.h"

#include "repository/QSettingsJsonRows.h"
#include "repository/SecretValue.h"
#include "repository/SettingsKeys.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QStringList>
#include <QUuid>

#include <array>
#include <utility>

namespace dish::repository {

namespace {

Q_LOGGING_CATEGORY(lcDishIdentity, "dish.identity")

QString randomHexBytes(std::size_t byteCount, bool upper) {
    std::array<quint32, 8> words{};
    const std::size_t wordCount = (byteCount + sizeof(quint32) - 1U) / sizeof(quint32);
    QRandomGenerator::system()->fillRange(words.data(), static_cast<qsizetype>(wordCount));
    QByteArray hex =
        QByteArray(reinterpret_cast<const char*>(words.data()), static_cast<qsizetype>(byteCount))
            .toHex();
    if (upper) { hex = hex.toUpper(); }
    return QString::fromLatin1(hex);
}

} // namespace

QString InstallIdentity::defaultMintDeviceId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')).toLower();
}

QString InstallIdentity::defaultMintMoonlightUniqueId() { return randomHexBytes(8, true); }

std::string InstallIdentity::defaultMintAnchorToken() {
    return randomHexBytes(16, false).toStdString();
}

InstallIdentity::InstallIdentity(std::shared_ptr<QSettings> settings,
                                 std::shared_ptr<MachineAnchorPort> anchor,
                                 std::shared_ptr<source::SecretCipher> cipher,
                                 Generators generators)
    : settings_(settings
                    ? std::move(settings)
                    : std::make_shared<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish"))),
      anchor_(std::move(anchor)),
      cipher_(cipher ? std::move(cipher) : source::makeDefaultSecretCipher()),
      generators_(std::move(generators)) {
    if (!generators_.mintDeviceId) { generators_.mintDeviceId = &defaultMintDeviceId; }
    if (!generators_.mintMoonlightUniqueId) {
        generators_.mintMoonlightUniqueId = &defaultMintMoonlightUniqueId;
    }
    if (!generators_.mintAnchorToken) { generators_.mintAnchorToken = &defaultMintAnchorToken; }
    // When backed by a MachineAnchorPort, wait until settle() confirms Keep or Adopt
    // before touching QSettings so DeferUnreadable (X-15) and Mixed perform zero writes.
    if (anchor_ == nullptr) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (settings_->status() == QSettings::NoError) { wrapLegacyMoonlightKeyLocked(); }
    }
}

void InstallIdentity::wrapLegacyMoonlightKeyLocked() {
    const QString stored = settings_->value(QLatin1String(keys::kMoonlightKeyKey)).toString();
    if (stored.isEmpty() || secret::isWrapped(stored)) { return; }
    if (const auto wrapped = secret::wrap(*cipher_, stored)) {
        settings_->setValue(QLatin1String(keys::kMoonlightKeyKey), *wrapped);
    }
}

bool InstallIdentity::hasAnyDeviceBoundSecretsLocked() const {
    const QString sharedPrefix = QLatin1String(keys::kSharedKeyPrefix);
    const QString legacyPrefix = QLatin1String(keys::kLegacySharedKeyPrefix);
    for (const QString& key : settings_->allKeys()) {
        if (key.startsWith(sharedPrefix) || key.startsWith(legacyPrefix)) {
            if (!settings_->value(key).toString().isEmpty()) { return true; }
        }
    }
    if (!settings_->value(QLatin1String(keys::kMoonlightCertKey)).toString().isEmpty() ||
        !settings_->value(QLatin1String(keys::kMoonlightKeyKey)).toString().isEmpty() ||
        !settings_->value(QLatin1String(keys::kScreenGrantsKey)).toString().isEmpty()) {
        return true;
    }
    const auto hosts = loadJsonArray(*settings_, QLatin1String(keys::kMoonlightHostListKey));
    if (hosts.status == JsonLoadStatus::Ok) {
        for (const auto& entry : hosts.array) {
            if (entry.isObject() && entry.toObject().value(QStringLiteral("paired")).toBool()) {
                return true;
            }
        }
    }
    return false;
}

bool InstallIdentity::clearDeviceBoundStateLocked() {
    // 1. Drop old client names and Moonlight cert/key first.
    settings_->remove(QLatin1String(keys::kDeviceIdKey));
    settings_->remove(QLatin1String(keys::kMoonlightUniqueIdKey));
    settings_->remove(QLatin1String(keys::kMoonlightCertKey));
    settings_->remove(QLatin1String(keys::kMoonlightKeyKey));
    settings_->remove(QLatin1String(keys::kScreenGrantsKey));

    // 2. Remove every Satellite shared key (and any retired plaintext copy) completely so
    // remembered Satellites stand cleanly in NotPaired/Found rather than Refused/Stale (X-11).
    const QString sharedPrefix = QLatin1String(keys::kSharedKeyPrefix);
    const QString legacyPrefix = QLatin1String(keys::kLegacySharedKeyPrefix);
    QStringList keysToRemove;
    for (const QString& key : settings_->allKeys()) {
        if (key.startsWith(sharedPrefix) || key.startsWith(legacyPrefix)) {
            keysToRemove.append(key);
        }
    }
    for (const QString& key : keysToRemove) { settings_->remove(key); }

    // 3. Mark remembered Moonlight hosts unpaired while preserving host rows, MACs, and TOFU pins.
    // Corrupt JSON blobs are preserved untouched (X-15).
    const auto hosts = loadJsonArray(*settings_, QLatin1String(keys::kMoonlightHostListKey));
    if (hosts.status == JsonLoadStatus::Ok && !hosts.array.isEmpty()) {
        QJsonArray updated;
        bool changed = false;
        for (const auto& entry : hosts.array) {
            if (!entry.isObject()) {
                updated.append(entry);
                continue;
            }
            QJsonObject obj = entry.toObject();
            if (obj.value(QStringLiteral("paired")).toBool()) {
                obj.insert(QStringLiteral("paired"), false);
                changed = true;
            }
            updated.append(obj);
        }
        if (changed) {
            settings_->setValue(
                QLatin1String(keys::kMoonlightHostListKey),
                QString::fromUtf8(QJsonDocument(updated).toJson(QJsonDocument::Compact)));
        }
    }

    settings_->sync();
    if (settings_->status() != QSettings::NoError) { return false; }

    // Verify no old identity or pairing secret survived the clear.
    if (settings_->contains(QLatin1String(keys::kDeviceIdKey)) ||
        settings_->contains(QLatin1String(keys::kMoonlightUniqueIdKey)) ||
        settings_->contains(QLatin1String(keys::kMoonlightCertKey)) ||
        settings_->contains(QLatin1String(keys::kMoonlightKeyKey)) ||
        settings_->contains(QLatin1String(keys::kScreenGrantsKey))) {
        return false;
    }
    for (const QString& key : settings_->allKeys()) {
        if (key.startsWith(sharedPrefix) || key.startsWith(legacyPrefix)) { return false; }
    }
    return true;
}

QString InstallIdentity::readOrMintDeviceIdLocked(bool allowPersist) {
    if (!cachedDeviceId_.isEmpty()) { return cachedDeviceId_; }
    if (settings_->status() == QSettings::NoError) {
        const QString existing = settings_->value(QLatin1String(keys::kDeviceIdKey)).toString();
        if (!existing.isEmpty()) {
            cachedDeviceId_ = existing;
            return cachedDeviceId_;
        }
    }
    const QString fresh = generators_.mintDeviceId();
    cachedDeviceId_ = fresh;
    if (allowPersist && settings_->status() == QSettings::NoError) {
        settings_->setValue(QLatin1String(keys::kDeviceIdKey), fresh);
    }
    return cachedDeviceId_;
}

QString InstallIdentity::readOrMintMoonlightUniqueIdLocked(bool allowPersist) {
    if (!cachedMoonlightUniqueId_.isEmpty()) { return cachedMoonlightUniqueId_; }
    if (settings_->status() == QSettings::NoError) {
        const QString existing =
            settings_->value(QLatin1String(keys::kMoonlightUniqueIdKey)).toString();
        if (!existing.isEmpty()) {
            cachedMoonlightUniqueId_ = existing;
            return cachedMoonlightUniqueId_;
        }
    }
    const QString fresh = generators_.mintMoonlightUniqueId();
    cachedMoonlightUniqueId_ = fresh;
    if (allowPersist && settings_->status() == QSettings::NoError) {
        settings_->setValue(QLatin1String(keys::kMoonlightUniqueIdKey), fresh);
    }
    return cachedMoonlightUniqueId_;
}

SettledIdentity InstallIdentity::settleKeepLocked() {
    if (settings_->status() == QSettings::NoError) { wrapLegacyMoonlightKeyLocked(); }
    SettledIdentity result;
    result.standing = InstallStanding::Own;
    result.renewed = false;
    result.deviceId = readOrMintDeviceIdLocked(/*allowPersist=*/true);
    result.moonlightUniqueId = readOrMintMoonlightUniqueIdLocked(/*allowPersist=*/true);
    return result;
}

SettledIdentity InstallIdentity::settleDeferUnreadableLocked() {
    qCWarning(lcDishIdentity)
        << "install anchor or settings unreadable; keeping existing identity and pairings";
    deferPersistence_ = true;
    SettledIdentity result;
    result.standing = InstallStanding::Own;
    result.renewed = false;
    result.deviceId = readOrMintDeviceIdLocked(/*allowPersist=*/false);
    result.moonlightUniqueId = readOrMintMoonlightUniqueIdLocked(/*allowPersist=*/false);
    return result;
}

SettledIdentity InstallIdentity::settleAdoptLocked(const reducer::InstallIdentitySnapshot& snap) {
    if (settings_->status() == QSettings::NoError) { wrapLegacyMoonlightKeyLocked(); }
    SettledIdentity result;
    result.standing = InstallStanding::Own;
    result.renewed = false;
    result.deviceId = readOrMintDeviceIdLocked(/*allowPersist=*/true);
    result.moonlightUniqueId = readOrMintMoonlightUniqueIdLocked(/*allowPersist=*/true);
    const std::string anchorToken = snap.localAnchor.status == reducer::AnchorReadStatus::Ok
                                        ? snap.localAnchor.value
                                        : generators_.mintAnchorToken();
    const bool anchorReady = snap.localAnchor.status == reducer::AnchorReadStatus::Ok ||
                             (anchor_ != nullptr && anchor_->writeLocalAnchor(anchorToken));
    if (anchorReady && settings_->status() == QSettings::NoError) {
        const std::string mark =
            reducer::computeInstallMachineMark(snap.machineGuid.value, anchorToken);
        settings_->setValue(QLatin1String(keys::kInstallMachineKey), QString::fromStdString(mark));
        settings_->sync();
    }
    return result;
}

SettledIdentity
InstallIdentity::settleMintFreshLocked(const reducer::InstallIdentitySnapshot& snap) {
    SettledIdentity result;
    result.standing = InstallStanding::Own;
    result.renewed = false;
    const QString freshDev = generators_.mintDeviceId();
    const QString freshMl = generators_.mintMoonlightUniqueId();
    cachedDeviceId_ = freshDev;
    cachedMoonlightUniqueId_ = freshMl;
    settings_->setValue(QLatin1String(keys::kDeviceIdKey), freshDev);
    settings_->setValue(QLatin1String(keys::kMoonlightUniqueIdKey), freshMl);
    const std::string anchorToken = generators_.mintAnchorToken();
    if (anchor_ != nullptr && anchor_->writeLocalAnchor(anchorToken) &&
        settings_->status() == QSettings::NoError) {
        const std::string mark =
            reducer::computeInstallMachineMark(snap.machineGuid.value, anchorToken);
        settings_->setValue(QLatin1String(keys::kInstallMachineKey), QString::fromStdString(mark));
        settings_->sync();
    }
    result.deviceId = freshDev;
    result.moonlightUniqueId = freshMl;
    return result;
}

SettledIdentity InstallIdentity::settleRenewLocked(const reducer::InstallIdentitySnapshot& snap) {
    SettledIdentity result;
    result.renewed = false;
    // Clear old device-bound names and secrets FIRST. `install_machine` stays mismatched
    // until every secret is cleared and the new local anchor is written.
    if (!clearDeviceBoundStateLocked()) {
        qCWarning(lcDishIdentity) << "copied install detected, but clearing prior secrets failed; "
                                     "entering mixed standing and retrying next start";
        standing_ = InstallStanding::Mixed;
        deferPersistence_ = true;
        cachedDeviceId_ = generators_.mintDeviceId();
        cachedMoonlightUniqueId_ = generators_.mintMoonlightUniqueId();
        result.standing = InstallStanding::Mixed;
        result.deviceId = cachedDeviceId_;
        result.moonlightUniqueId = cachedMoonlightUniqueId_;
        return result;
    }

    const QString freshDev = generators_.mintDeviceId();
    const QString freshMl = generators_.mintMoonlightUniqueId();
    cachedDeviceId_ = freshDev;
    cachedMoonlightUniqueId_ = freshMl;

    const std::string anchorToken = generators_.mintAnchorToken();
    if (anchor_ == nullptr || !anchor_->writeLocalAnchor(anchorToken) ||
        settings_->status() != QSettings::NoError) {
        qCWarning(lcDishIdentity) << "copied install detected, but writing new local anchor "
                                     "failed; entering mixed standing and retrying next start";
        standing_ = InstallStanding::Mixed;
        deferPersistence_ = true;
        result.standing = InstallStanding::Mixed;
        result.deviceId = freshDev;
        result.moonlightUniqueId = freshMl;
        return result;
    }

    settings_->setValue(QLatin1String(keys::kDeviceIdKey), freshDev);
    settings_->setValue(QLatin1String(keys::kMoonlightUniqueIdKey), freshMl);
    const std::string newMark =
        reducer::computeInstallMachineMark(snap.machineGuid.value, anchorToken);
    settings_->setValue(QLatin1String(keys::kInstallMachineKey), QString::fromStdString(newMark));
    settings_->sync();
    if (settings_->status() != QSettings::NoError) {
        standing_ = InstallStanding::Mixed;
        deferPersistence_ = true;
        result.standing = InstallStanding::Mixed;
        result.renewed = false;
    } else {
        qCInfo(lcDishIdentity) << "copied install detected; renewed device identity cleanly";
        standing_ = InstallStanding::Own;
        result.standing = InstallStanding::Own;
        result.renewed = true;
    }
    result.deviceId = freshDev;
    result.moonlightUniqueId = freshMl;
    return result;
}

SettledIdentity InstallIdentity::settle() {
    std::lock_guard<std::mutex> lock(mutex_);
    cachedDeviceId_.clear();
    cachedMoonlightUniqueId_.clear();
    deferPersistence_ = false;
    standing_ = InstallStanding::Own;

    const bool settingsUnreadable = settings_->status() != QSettings::NoError;
    reducer::InstallIdentitySnapshot snap;
    snap.settingsUnreadable = settingsUnreadable;

    if (!settingsUnreadable) {
        const QString mark = settings_->value(QLatin1String(keys::kInstallMachineKey)).toString();
        if (!mark.isEmpty()) { snap.recordedMark = mark.toStdString(); }
        const QString existingDev = settings_->value(QLatin1String(keys::kDeviceIdKey)).toString();
        const QString existingMl =
            settings_->value(QLatin1String(keys::kMoonlightUniqueIdKey)).toString();
        snap.hasExistingDeviceId = reducer::isValidDeviceId(existingDev.toStdString());
        snap.hasExistingMoonlightId = reducer::isValidMoonlightUniqueId(existingMl.toStdString());
        snap.hasExistingSecrets = hasAnyDeviceBoundSecretsLocked();
    }

    if (anchor_ != nullptr) {
        snap.machineGuid = anchor_->readMachineGuid();
        snap.localAnchor = anchor_->readLocalAnchor();
    } else {
        snap.machineGuid = {reducer::AnchorReadStatus::Unreadable, {}};
        snap.localAnchor = {reducer::AnchorReadStatus::Unreadable, {}};
    }

    const reducer::InstallIdentityVerdict verdict = reducer::resolveInstallIdentityVerdict(snap);
    SettledIdentity result;
    switch (verdict) {
    case reducer::InstallIdentityVerdict::Keep:
        result = settleKeepLocked();
        break;
    case reducer::InstallIdentityVerdict::DeferUnreadable:
        result = settleDeferUnreadableLocked();
        break;
    case reducer::InstallIdentityVerdict::Adopt:
        result = settleAdoptLocked(snap);
        break;
    case reducer::InstallIdentityVerdict::MintFresh:
        result = settleMintFreshLocked(snap);
        break;
    case reducer::InstallIdentityVerdict::Renew:
        result = settleRenewLocked(snap);
        break;
    }
    result.verdict = verdict;

    settled_ = result;
    return result;
}

QString InstallIdentity::deviceId() {
    std::lock_guard<std::mutex> lock(mutex_);
    return readOrMintDeviceIdLocked(/*allowPersist=*/!deferPersistence_ &&
                                    standing_ == InstallStanding::Own);
}

QString InstallIdentity::moonlightUniqueId() {
    std::lock_guard<std::mutex> lock(mutex_);
    return readOrMintMoonlightUniqueIdLocked(/*allowPersist=*/!deferPersistence_ &&
                                             standing_ == InstallStanding::Own);
}

std::optional<moonlight::Identity> InstallIdentity::moonlightIdentity() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (standing_ == InstallStanding::Mixed) { return std::nullopt; }
    if (settings_->status() == QSettings::NoError) {
        const QString cert = settings_->value(QLatin1String(keys::kMoonlightCertKey)).toString();
        const QString storedKey =
            settings_->value(QLatin1String(keys::kMoonlightKeyKey)).toString();
        if (!cert.isEmpty() && !storedKey.isEmpty()) {
            // A key this account cannot open is no identity at all: mint a fresh one below
            // unless we are deferring persistence on an unreadable anchor/store.
            if (const auto key = secret::unwrap(*cipher_, storedKey)) {
                moonlight::Identity id;
                id.certPem = cert.toStdString();
                id.privateKeyPem = key->toStdString();
                return id;
            }
        }
    }
    auto fresh = moonlight::generateIdentity();
    if (!fresh) { return std::nullopt; }
    if (!deferPersistence_ && settings_->status() == QSettings::NoError) {
        settings_->setValue(QLatin1String(keys::kMoonlightCertKey),
                            QString::fromStdString(fresh->certPem));
        const QString keyPem = QString::fromStdString(fresh->privateKeyPem);
        const auto wrapped = secret::wrap(*cipher_, keyPem);
        settings_->setValue(QLatin1String(keys::kMoonlightKeyKey), wrapped ? *wrapped : keyPem);
    }
    return fresh;
}

InstallStanding InstallIdentity::standing() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return standing_;
}

bool InstallIdentity::isDeferringPersistence() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return deferPersistence_;
}

std::optional<SettledIdentity> InstallIdentity::lastSettled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settled_;
}

} // namespace dish::repository
