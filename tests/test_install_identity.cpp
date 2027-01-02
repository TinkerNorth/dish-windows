// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// End-to-end tests for device-bound InstallIdentity (X-1 / WIN-10):
//   1. First run: mints fresh deviceId + moonlight_uniqueid, writes local anchor & mark.
//   2. Same device & pre-anchor upgrade: preserves identity, Satellite keys, Moonlight cert.
//   3. Copied / cloned install: clears device-bound secrets & old ids FIRST, preserves PC rows &
//      TOFU pins, writes new local anchor & mark LAST, handles Mixed standing on failure, and
//      reconciles keyless remembered Satellites cleanly into Found (X-11, zero auto-dial).
//   4. Transient unreadable anchor / corrupt store: never wipes pairings (X-15).
//   5. Real WindowsMachineAnchor contract over temp folder + Win32 exclusive lock.

#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "IsolatedModel.h"
#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/ConnectionStore.h"
#include "Network/HTTPClient.h"
#include "Network/WifiConnectionManager.h"
#include "QSettingsFixture.h"
#include "qml/AppViewModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/UserNoticeCopy.h"
#include "repository/ConnectionStore.h"
#include "repository/InstallIdentity.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/SettingsKeys.h"
#include "source/system/WindowsMachineAnchor.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QMap>
#include <QSettings>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using dish::reducer::AnchorRead;
using dish::reducer::AnchorReadStatus;
using dish::reducer::InstallIdentityVerdict;
using dish::repository::ConnectionStore;
using dish::repository::InstallIdentity;
using dish::repository::InstallStanding;
using dish::repository::MachineAnchorPort;
using dish::repository::MoonlightHostRepository;
using dish::repository::SettledIdentity;
using dish::test::makeSharedSettings;
namespace keys = dish::repository::keys;

namespace {

constexpr const char* kGuidPcA = "8F9A0C1E-51D2-4B6E-9A57-0D1F2E3A4B5C";
constexpr const char* kGuidPcB = "1B2C3D4E-6F70-4812-B3C4-D5E6F7089ABC";
const QString kSatKeyHex = QString(64, QLatin1Char('a'));

class ReversibleCipher final : public dish::source::SecretCipher {
  public:
    std::optional<QByteArray> protect(const QByteArray& plain) const override {
        QByteArray out = plain;
        for (char& ch : out) { ch = static_cast<char>(ch ^ 0x5A); }
        return out;
    }
    std::optional<QByteArray> unprotect(const QByteArray& blob) const override {
        return protect(blob);
    }
};

class ScriptedAnchor final : public MachineAnchorPort {
  public:
    explicit ScriptedAnchor(AnchorRead guid, AnchorRead local = {AnchorReadStatus::Missing, {}})
        : guid_(std::move(guid)), local_(std::move(local)) {}

    AnchorRead readMachineGuid() const override { return guid_; }
    AnchorRead readLocalAnchor() const override { return local_; }
    bool writeLocalAnchor(const std::string& token) override {
        if (onWrite) { onWrite(token); }
        ++writeCalls;
        if (!allowWrite) { return false; }
        local_ = {AnchorReadStatus::Ok, token};
        return true;
    }

    AnchorRead guid_;
    AnchorRead local_;
    bool allowWrite = true;
    int writeCalls = 0;
    std::function<void(const std::string&)> onWrite;
};

dish::models::DiscoveredServer deskSatellite() {
    dish::models::DiscoveredServer s;
    s.name = QStringLiteral("Desk PC");
    s.ip = QStringLiteral("10.0.0.5");
    s.machineId = QStringLiteral("desk-1");
    return s;
}

dish::models::MoonlightHost couchMoonlight() {
    dish::models::MoonlightHost h;
    h.name = QStringLiteral("Couch PC");
    h.ip = QStringLiteral("10.0.0.9");
    h.paired = true;
    return h;
}

void seedPairedState(const std::shared_ptr<QSettings>& settings,
                     const std::shared_ptr<InstallIdentity>& identity,
                     const std::shared_ptr<dish::source::SecretCipher>& cipher) {
    ConnectionStore satStore(settings, identity);
    const auto desk = deskSatellite();
    satStore.rememberSatellite(desk);
    satStore.setSatelliteSharedKey(desk.id(), kSatKeyHex);
    satStore.pins().pin(desk.ip, QStringLiteral("aa11bb22"));
    satStore.screenGrants().put(desk.id(), {desk.id(), true, {}});

    MoonlightHostRepository mlRepo(settings, cipher, identity);
    const auto mlIdentity = mlRepo.getOrCreateIdentity();
    REQUIRE(mlIdentity.has_value());
    const auto couch = couchMoonlight();
    mlRepo.rememberHost(couch);
    mlRepo.setServerCert(couch.id(), QStringLiteral("-----BEGIN CERTIFICATE-----\nPIN\n"));
}

} // namespace

TEST_CASE("InstallIdentity Case 1: first run mints fresh ids and binds to local anchor",
          "[identity][win10]") {
    const auto settings = makeSharedSettings();
    const auto anchor =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcA});
    const auto cipher = std::make_shared<ReversibleCipher>();

    InstallIdentity id(settings, anchor, cipher);
    const SettledIdentity settled = id.settle();

    CHECK(settled.standing == InstallStanding::Own);
    CHECK(settled.verdict == InstallIdentityVerdict::MintFresh);
    CHECK_FALSE(settled.renewed);
    CHECK(dish::reducer::isValidDeviceId(settled.deviceId.toStdString()));
    CHECK(dish::reducer::isValidMoonlightUniqueId(settled.moonlightUniqueId.toStdString()));
    CHECK(anchor->writeCalls == 1);
    CHECK(anchor->local_.status == AnchorReadStatus::Ok);
    const QString mark = settings->value(QLatin1String(keys::kInstallMachineKey)).toString();
    CHECK(dish::reducer::isValidSha256Hex(mark.toStdString()));
    // Raw MachineGuid must never be stored in QSettings.
    for (const QString& key : settings->allKeys()) {
        CHECK_FALSE(
            settings->value(key).toString().contains(QLatin1String(kGuidPcA), Qt::CaseInsensitive));
    }
}

TEST_CASE("InstallIdentity Case 2: same device & pre-anchor upgrade preserve all pairings",
          "[identity][win10]") {
    const auto settings = makeSharedSettings();
    const auto cipher = std::make_shared<ReversibleCipher>();
    const auto anchor =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcA});

    // Simulate a pre-WIN-10 install (deviceId + keys + Moonlight cert exist, no install_machine).
    const auto legacyIdentity = std::make_shared<InstallIdentity>(settings, nullptr, cipher);
    const QString origDev = legacyIdentity->deviceId();
    const QString origMlUid = legacyIdentity->moonlightUniqueId();
    seedPairedState(settings, legacyIdentity, cipher);
    const auto origMlCert = legacyIdentity->moonlightIdentity();
    REQUIRE(origMlCert.has_value());
    REQUIRE_FALSE(settings->contains(QLatin1String(keys::kInstallMachineKey)));

    // First launch on WIN-10 build adopts existing identity and writes anchor + mark.
    auto adopted = std::make_shared<InstallIdentity>(settings, anchor, cipher);
    const SettledIdentity adoptRes = adopted->settle();
    CHECK(adoptRes.standing == InstallStanding::Own);
    CHECK(adoptRes.verdict == InstallIdentityVerdict::Adopt);
    CHECK_FALSE(adoptRes.renewed);
    CHECK(adoptRes.deviceId == origDev);
    CHECK(adoptRes.moonlightUniqueId == origMlUid);
    CHECK(anchor->writeCalls == 1);

    // Subsequent launches on the same PC hit Keep without rewriting the anchor.
    for (int run = 0; run < 3; ++run) {
        auto next = std::make_shared<InstallIdentity>(settings, anchor, cipher);
        const SettledIdentity keepRes = next->settle();
        CHECK(keepRes.standing == InstallStanding::Own);
        CHECK(keepRes.verdict == InstallIdentityVerdict::Keep);
        CHECK_FALSE(keepRes.renewed);
        CHECK(keepRes.deviceId == origDev);
        CHECK(keepRes.moonlightUniqueId == origMlUid);
    }
    CHECK(anchor->writeCalls == 1);

    ConnectionStore satStore(settings, adopted);
    CHECK(satStore.satelliteSharedKey(deskSatellite().id()) == kSatKeyHex);
    CHECK(satStore.screenGrants().get(deskSatellite().id()).has_value());
    MoonlightHostRepository mlRepo(settings, cipher, adopted);
    const auto keptCert = mlRepo.getOrCreateIdentity();
    REQUIRE(keptCert.has_value());
    CHECK(keptCert->certPem == origMlCert->certPem);
    REQUIRE(mlRepo.hosts().size() == 1);
    CHECK(mlRepo.hosts().front().paired);
}

TEST_CASE("InstallIdentity Case 3: copied install renews ids, clears secrets, keeps PC rows & pins",
          "[identity][win10]") {
    const auto settings = makeSharedSettings();
    const auto cipher = std::make_shared<ReversibleCipher>();
    const auto anchorPcA =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcA});

    auto idA = std::make_shared<InstallIdentity>(settings, anchorPcA, cipher);
    const SettledIdentity settledA = idA->settle();
    REQUIRE(settledA.verdict == InstallIdentityVerdict::MintFresh);
    seedPairedState(settings, idA, cipher);
    const auto certA = idA->moonlightIdentity();
    REQUIRE(certA.has_value());
    // Seed a retired plaintext key to prove renewal sweeps legacy secrets too.
    settings->setValue(QLatin1String(keys::kLegacySharedKeyPrefix) + QStringLiteral("mid:attic"),
                       kSatKeyHex);
    const QString markPcA = settings->value(QLatin1String(keys::kInstallMachineKey)).toString();

    SECTION("roamed HKCU (missing local anchor) onto PC B") {
        const auto anchorPcB =
            std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcB});
        // Verify strict ordering: secrets & old ids are gone BEFORE anchor is written, and
        // install_machine still holds PC A's mark until writeLocalAnchor finishes.
        bool verifiedOrder = false;
        anchorPcB->onWrite = [&](const std::string&) {
            CHECK(settings->value(QLatin1String(keys::kInstallMachineKey)).toString() == markPcA);
            CHECK_FALSE(settings->contains(QLatin1String(keys::kDeviceIdKey)));
            CHECK_FALSE(settings->contains(QLatin1String(keys::kMoonlightUniqueIdKey)));
            CHECK_FALSE(settings->contains(QLatin1String(keys::kMoonlightCertKey)));
            CHECK_FALSE(settings->contains(QLatin1String(keys::kMoonlightKeyKey)));
            CHECK_FALSE(settings->contains(QLatin1String(keys::kScreenGrantsKey)));
            CHECK_FALSE(
                settings->contains(QLatin1String(keys::kSharedKeyPrefix) + deskSatellite().id()));
            verifiedOrder = true;
        };

        auto idB = std::make_shared<InstallIdentity>(settings, anchorPcB, cipher);
        const SettledIdentity settledB = idB->settle();
        CHECK(verifiedOrder);
        CHECK(settledB.standing == InstallStanding::Own);
        CHECK(settledB.verdict == InstallIdentityVerdict::Renew);
        CHECK(settledB.renewed);
        CHECK(settledB.deviceId != settledA.deviceId);
        CHECK(settledB.moonlightUniqueId != settledA.moonlightUniqueId);
        CHECK(settings->value(QLatin1String(keys::kInstallMachineKey)).toString() != markPcA);

        // Device-bound secrets cleared; remembered PCs and host TOFU pins preserved!
        ConnectionStore satStore(settings, idB);
        CHECK_FALSE(satStore.satelliteSharedKey(deskSatellite().id()).has_value());
        CHECK_FALSE(satStore.isSatelliteSharedKeyRefused(deskSatellite().id()));
        CHECK_FALSE(satStore.satelliteSharedKey(QStringLiteral("mid:attic")).has_value());
        CHECK_FALSE(satStore.screenGrants().get(deskSatellite().id()).has_value());
        REQUIRE(satStore.remembered().size() == 1);
        CHECK(satStore.remembered().front().id == deskSatellite().id());
        CHECK(satStore.pins().pinnedFingerprint(deskSatellite().ip) == QStringLiteral("aa11bb22"));

        MoonlightHostRepository mlRepo(settings, cipher, idB);
        REQUIRE(mlRepo.hosts().size() == 1);
        CHECK_FALSE(mlRepo.hosts().front().paired);
        CHECK(mlRepo.serverCert(couchMoonlight().id()).has_value());
        const auto certB = mlRepo.getOrCreateIdentity();
        REQUIRE(certB.has_value());
        CHECK(certB->certPem != certA->certPem);

        // Next start on PC B settles as Keep with the renewed identity.
        auto idB2 = std::make_shared<InstallIdentity>(settings, anchorPcB, cipher);
        const SettledIdentity keptB = idB2->settle();
        CHECK(keptB.verdict == InstallIdentityVerdict::Keep);
        CHECK_FALSE(keptB.renewed);
        CHECK(keptB.deviceId == settledB.deviceId);
        CHECK(keptB.moonlightUniqueId == settledB.moonlightUniqueId);
    }

    SECTION("full profile copy (HKCU + copied local anchor) onto PC B still renews") {
        const auto anchorPcBWithCopiedFile = std::make_shared<ScriptedAnchor>(
            AnchorRead{AnchorReadStatus::Ok, kGuidPcB}, anchorPcA->local_);
        auto idB = std::make_shared<InstallIdentity>(settings, anchorPcBWithCopiedFile, cipher);
        const SettledIdentity settledB = idB->settle();
        CHECK(settledB.standing == InstallStanding::Own);
        CHECK(settledB.verdict == InstallIdentityVerdict::Renew);
        CHECK(settledB.renewed);
        CHECK(settledB.deviceId != settledA.deviceId);
    }

    SECTION("anchor write failure during renewal enters Mixed standing, does not claim renewed, "
            "blocks pairing/writes, and retries next launch (B3)") {
        const auto anchorFail =
            std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcB});
        anchorFail->allowWrite = false;

        auto mixedId = std::make_shared<InstallIdentity>(settings, anchorFail, cipher);
        const SettledIdentity mixed = mixedId->settle();
        CHECK(mixed.standing == InstallStanding::Mixed);
        CHECK(mixed.verdict == InstallIdentityVerdict::Renew);
        CHECK_FALSE(mixed.renewed);
        CHECK(settings->value(QLatin1String(keys::kInstallMachineKey)).toString() == markPcA);
        CHECK_FALSE(settings->contains(QLatin1String(keys::kDeviceIdKey)));
        CHECK_FALSE(settings->contains(QLatin1String(keys::kMoonlightUniqueIdKey)));
        CHECK_FALSE(mixedId->moonlightIdentity().has_value());

        // ConnectionStore blocks pairing keys, refusals, and screen grants while Mixed.
        ConnectionStore guarded(settings, mixedId);
        guarded.setSatelliteSharedKey(deskSatellite().id(), kSatKeyHex);
        CHECK_FALSE(guarded.satelliteSharedKey(deskSatellite().id()).has_value());
        guarded.refuseSatelliteSharedKey(deskSatellite().id());
        CHECK_FALSE(guarded.isSatelliteSharedKeyRefused(deskSatellite().id()));
        guarded.screenGrants().put(deskSatellite().id(), {deskSatellite().id(), true, {}});
        CHECK_FALSE(guarded.screenGrants().get(deskSatellite().id()).has_value());
        CHECK(guarded.screenGrants().all().empty());

        // MoonlightHostRepository hides paired state and refuses host writes while Mixed.
        MoonlightHostRepository guardedMl(settings, cipher, mixedId);
        auto extra = couchMoonlight();
        extra.ip = QStringLiteral("10.0.0.99");
        extra.uuid = QStringLiteral("ml-extra-uuid");
        extra.paired = true;
        guardedMl.rememberHost(extra);
        CHECK(guardedMl.hosts().size() == 1);
        CHECK_FALSE(guardedMl.hosts().front().paired);

        // WifiConnectionManager blocks PIN, reverse, and user connect pairing attempts with
        // ZERO HTTP /api/pair traffic and an honest InstallIdentityResetIncomplete error.
        dish::test::ensureApp();
        dish::net::ConnectionStore netStore(settings, mixedId);
        auto* rest = new dish::test::FakeSatelliteRest;
        dish::test::FakeWifiEffects fx;
        dish::net::WifiConnectionManager wifi(&netStore, new dish::net::HTTPClient(rest, nullptr),
                                              fx.effects(), nullptr);
        std::vector<dish::models::UserNoticeKind> notices;
        QObject::connect(&wifi, &dish::net::WifiConnectionManager::connectionEvent, &wifi,
                         [&](const dish::net::ConnectionEvent& ev) {
                             if (ev.kind == dish::net::ConnectionEventKind::Error) {
                                 notices.push_back(ev.error.kind);
                             }
                         });
        wifi.pairWithPin(deskSatellite(), QStringLiteral("1234"));
        wifi.requestReversePairing(deskSatellite());
        wifi.connectTo(deskSatellite(), dish::net::ConnectIntent::UserInitiated);
        CHECK(rest->requests().empty());
        REQUIRE(notices.size() == 3);
        for (const auto kind : notices) {
            CHECK(kind == dish::models::UserNoticeKind::InstallIdentityResetIncomplete);
        }

        // Once anchor writes succeed, next start completes renewal to Own.
        anchorFail->allowWrite = true;
        auto recovered = std::make_shared<InstallIdentity>(settings, anchorFail, cipher);
        const SettledIdentity ok = recovered->settle();
        CHECK(ok.standing == InstallStanding::Own);
        CHECK(ok.verdict == InstallIdentityVerdict::Renew);
        CHECK(ok.renewed);
        CHECK(settings->value(QLatin1String(keys::kInstallMachineKey)).toString() != markPcA);
    }

    SECTION("clear failure (read-only settings) enters Mixed Path A and hides surviving copied "
            "secrets, refusals, grants, and Moonlight paired flags (B3)") {
        // Seed a refusal on another host and flush everything to the temp INI file.
        settings->setValue(QLatin1String(keys::kSharedKeyPrefix) + QStringLiteral("mid:refused"),
                           QString());
        settings->sync();

        const std::wstring iniPath = settings->fileName().toStdWString();
        std::shared_ptr<InstallIdentity> mixedId;
        {
            const DWORD origAttrs = ::GetFileAttributesW(iniPath.c_str());
            REQUIRE(origAttrs != INVALID_FILE_ATTRIBUTES);
            REQUIRE(::SetFileAttributesW(iniPath.c_str(), origAttrs | FILE_ATTRIBUTE_READONLY) !=
                    FALSE);
            struct RestoreAttrs {
                std::wstring path;
                DWORD attrs;
                ~RestoreAttrs() { ::SetFileAttributesW(path.c_str(), attrs); }
            } restore{iniPath, origAttrs};

            auto roSettings =
                std::make_shared<QSettings>(settings->fileName(), QSettings::IniFormat);
            const auto anchorPcB =
                std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcB});
            mixedId = std::make_shared<InstallIdentity>(roSettings, anchorPcB, cipher);
            const SettledIdentity mixed = mixedId->settle();
            CHECK(mixed.standing == InstallStanding::Mixed);
            CHECK(mixed.verdict == InstallIdentityVerdict::Renew);
            CHECK_FALSE(mixed.renewed);
            CHECK_FALSE(mixedId->moonlightIdentity().has_value());
        }

        // Copy the untouched on-disk INI to a fresh path so QSettings opens an independent clean
        // QConfFile (NoError) holding the exact copied secrets, grants, refusals, and paired=true
        // Moonlight row that survived the failed clear — yet Mixed standing hides every single one.
        QTemporaryDir copyDir;
        REQUIRE(copyDir.isValid());
        const QString iniCopy = copyDir.filePath(QStringLiteral("copied-state.ini"));
        REQUIRE(QFile::copy(settings->fileName(), iniCopy));
        auto readableOnDisk = std::make_shared<QSettings>(iniCopy, QSettings::IniFormat);
        REQUIRE(readableOnDisk->status() == QSettings::NoError);
        REQUIRE(
            readableOnDisk->contains(QLatin1String(keys::kSharedKeyPrefix) + deskSatellite().id()));
        REQUIRE(readableOnDisk->contains(QLatin1String(keys::kScreenGrantsKey)));

        ConnectionStore guarded(readableOnDisk, mixedId);
        CHECK_FALSE(guarded.satelliteSharedKey(deskSatellite().id()).has_value());
        CHECK_FALSE(guarded.isSatelliteSharedKeyRefused(QStringLiteral("mid:refused")));
        CHECK_FALSE(guarded.screenGrants().get(deskSatellite().id()).has_value());
        CHECK(guarded.screenGrants().all().empty());

        MoonlightHostRepository guardedMl(readableOnDisk, cipher, mixedId);
        REQUIRE(guardedMl.hosts().size() == 1);
        CHECK_FALSE(guardedMl.hosts().front().paired);
    }
}

TEST_CASE("InstallIdentity Case 4: transient unreadable anchor or corrupt mark never wipes",
          "[identity][win10][x15]") {
    const auto settings = makeSharedSettings();
    const auto cipher = std::make_shared<ReversibleCipher>();
    const auto anchorPcA =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcA});

    auto idA = std::make_shared<InstallIdentity>(settings, anchorPcA, cipher);
    const SettledIdentity settledA = idA->settle();
    seedPairedState(settings, idA, cipher);
    const auto certA = idA->moonlightIdentity();
    REQUIRE(certA.has_value());
    const QString markBefore = settings->value(QLatin1String(keys::kInstallMachineKey)).toString();

    SECTION("transient MachineGuid read failure") {
        const auto badGuid =
            std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Unreadable, {}},
                                             AnchorRead{AnchorReadStatus::Missing, {}});
        auto idNext = std::make_shared<InstallIdentity>(settings, badGuid, cipher);
        const SettledIdentity deferred = idNext->settle();
        CHECK(deferred.standing == InstallStanding::Own);
        CHECK(deferred.verdict == InstallIdentityVerdict::DeferUnreadable);
        CHECK_FALSE(deferred.renewed);
        CHECK(deferred.deviceId == settledA.deviceId);
        CHECK(deferred.moonlightUniqueId == settledA.moonlightUniqueId);
        CHECK(badGuid->writeCalls == 0);
        CHECK(settings->value(QLatin1String(keys::kInstallMachineKey)).toString() == markBefore);
    }

    SECTION("transient local anchor I/O error (e.g. AV lock)") {
        const auto lockedAnchor =
            std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcB},
                                             AnchorRead{AnchorReadStatus::Unreadable, {}});
        auto idNext = std::make_shared<InstallIdentity>(settings, lockedAnchor, cipher);
        const SettledIdentity deferred = idNext->settle();
        CHECK(deferred.verdict == InstallIdentityVerdict::DeferUnreadable);
        CHECK_FALSE(deferred.renewed);
        CHECK(deferred.deviceId == settledA.deviceId);
        CHECK(lockedAnchor->writeCalls == 0);
    }

    SECTION("corrupt install_machine mark in QSettings") {
        settings->setValue(QLatin1String(keys::kInstallMachineKey),
                           QStringLiteral("corrupt-not-sha256"));
        auto idNext = std::make_shared<InstallIdentity>(settings, anchorPcA, cipher);
        const SettledIdentity deferred = idNext->settle();
        CHECK(deferred.verdict == InstallIdentityVerdict::DeferUnreadable);
        CHECK_FALSE(deferred.renewed);
        CHECK(deferred.deviceId == settledA.deviceId);
        CHECK(settings->value(QLatin1String(keys::kInstallMachineKey)).toString() ==
              QStringLiteral("corrupt-not-sha256"));
    }

    // In every unreadable case above, Satellite keys and Moonlight pairings stayed intact.
    ConnectionStore satStore(settings, idA);
    CHECK(satStore.satelliteSharedKey(deskSatellite().id()) == kSatKeyHex);
    MoonlightHostRepository mlRepo(settings, cipher, idA);
    REQUIRE(mlRepo.hosts().size() == 1);
    CHECK(mlRepo.hosts().front().paired);
    const auto certStill = mlRepo.getOrCreateIdentity();
    REQUIRE(certStill.has_value());
    CHECK(certStill->certPem == certA->certPem);
}

TEST_CASE("InstallIdentity DeferUnreadable performs zero QSettings mutations even with legacy "
          "plaintext keys and retired namespaces (X-15 / B3)",
          "[identity][win10][x15]") {
    const auto settings = makeSharedSettings();
    const auto cipher = std::make_shared<ReversibleCipher>();
    const QString legacyCert = QStringLiteral("legacy-cert-placeholder");
    const QString legacyKey = QStringLiteral("legacy-plaintext-key-placeholder");
    const QString legacySatKey = QString(64, QLatin1Char('c'));

    settings->setValue(QLatin1String(keys::kMoonlightCertKey), legacyCert);
    settings->setValue(QLatin1String(keys::kMoonlightKeyKey), legacyKey);
    settings->setValue(QLatin1String(keys::kLegacyWifiListKey), QStringLiteral("[]"));
    settings->setValue(QLatin1String(keys::kLegacySharedKeyPrefix) + QStringLiteral("mid:legacy"),
                       legacySatKey);
    settings->setValue(QLatin1String(keys::kSharedKeyPrefix) + QStringLiteral("mid:plain"),
                       legacySatKey);
    settings->sync();

    auto snapshotSettings = [&]() {
        QMap<QString, QVariant> snap;
        for (const QString& k : settings->allKeys()) { snap.insert(k, settings->value(k)); }
        return snap;
    };
    const auto before = snapshotSettings();

    const auto unreadableAnchor = std::make_shared<ScriptedAnchor>(
        AnchorRead{AnchorReadStatus::Unreadable, {}}, AnchorRead{AnchorReadStatus::Missing, {}});
    auto id = std::make_shared<InstallIdentity>(settings, unreadableAnchor, cipher);
    const SettledIdentity deferred = id->settle();
    REQUIRE(deferred.verdict == InstallIdentityVerdict::DeferUnreadable);
    REQUIRE(id->isDeferringPersistence());

    ConnectionStore satStore(settings, id);
    MoonlightHostRepository mlRepo(settings, cipher, id);
    (void)satStore.remembered();
    (void)mlRepo.hosts();
    settings->sync();

    CHECK(snapshotSettings() == before);
    CHECK(settings->value(QLatin1String(keys::kMoonlightKeyKey)).toString() == legacyKey);
    CHECK(settings->contains(QLatin1String(keys::kLegacySharedKeyPrefix) +
                             QStringLiteral("mid:legacy")));
    CHECK(settings->value(QLatin1String(keys::kSharedKeyPrefix) + QStringLiteral("mid:plain"))
              .toString() == legacySatKey);
}

TEST_CASE("InstallIdentity cold-start reconciliation: renewed install puts remembered Satellite "
          "in Found, never auto-dials, and emits startup renewal notice (X-1 + X-11)",
          "[identity][win10][x11][appmodel]") {
    dish::test::ensureApp();
    const auto settings = makeSharedSettings();
    const auto anchorA =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcA});

    dish::test::FakeWifiEffects wifiA;
    QString deviceIdA;
    {
        auto modelA = dish::test::isolatedModel(wifiA, std::make_unique<dish::test::AlwaysAwake>(),
                                                std::chrono::milliseconds{0}, anchorA, settings);
        CHECK_FALSE(modelA->identityRenewed());
        deviceIdA = modelA->wifi()->deviceId();
        const auto desk = deskSatellite();
        modelA->store()->remember(desk);
        modelA->store()->setSharedKey(kSatKeyHex, desk.id());
    }

    // Boot on PC B with the copied settings and an empty local anchor.
    const auto anchorB =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcB});
    dish::test::FakeWifiEffects wifiB;
    auto modelB = dish::test::isolatedModel(wifiB, std::make_unique<dish::test::AlwaysAwake>(),
                                            std::chrono::milliseconds{0}, anchorB, settings);
    CHECK(modelB->identityRenewed());
    CHECK(modelB->wifi()->deviceId() != deviceIdA);
    CHECK(modelB->wifi()->trust(deskSatellite().id()) == dish::reducer::SatelliteTrust::NotPaired);

    // Cold-start auto-reconnect must NOT dial a keyless remembered Satellite.
    modelB->wifi()->autoReconnectAll();
    CHECK(modelB->wifi()->get(deskSatellite().id()) == nullptr);

    // In the UI view model, the remembered Satellite stands cleanly in Found (never Paired)
    // and announceStartupNotices() emits a warning toast.
    dish::qml::AppViewModel vm(modelB.get());
    CHECK(vm.connections()->savedConnectionCards(false).isEmpty());
    const QVariantList found = vm.connections()->discoveredServers();
    REQUIRE(found.size() == 1);
    CHECK(found.front().toMap().value(QStringLiteral("id")).toString() == deskSatellite().id());
    CHECK(found.front().toMap().value(QStringLiteral("remembered")).toBool());

    QString toastMsg;
    QString toastSeverity;
    QObject::connect(&vm, &dish::qml::AppViewModel::actionToast, &vm,
                     [&](const QString& msg, const QString& sev, const QString&, const QString&) {
                         toastMsg = msg;
                         toastSeverity = sev;
                     });
    vm.announceStartupNotices();
    CHECK(toastMsg ==
          dish::qml::formatUserNotice({dish::models::UserNoticeKind::InstallIdentityRenewed}));
    CHECK(toastSeverity == QStringLiteral("warning"));

    // Startup under Mixed standing posts the reset-incomplete notice, NEVER the renewed notice.
    const auto anchorFail =
        std::make_shared<ScriptedAnchor>(AnchorRead{AnchorReadStatus::Ok, kGuidPcA});
    anchorFail->allowWrite = false;
    dish::test::FakeWifiEffects wifiMixed;
    auto modelMixed =
        dish::test::isolatedModel(wifiMixed, std::make_unique<dish::test::AlwaysAwake>(),
                                  std::chrono::milliseconds{0}, anchorFail, settings);
    CHECK_FALSE(modelMixed->identityRenewed());
    CHECK(modelMixed->identityMixed());

    dish::qml::AppViewModel vmMixed(modelMixed.get());
    QString mixedToast;
    QString mixedSeverity;
    QObject::connect(&vmMixed, &dish::qml::AppViewModel::actionToast, &vmMixed,
                     [&](const QString& msg, const QString& sev, const QString&, const QString&) {
                         mixedToast = msg;
                         mixedSeverity = sev;
                     });
    vmMixed.announceStartupNotices();
    CHECK(mixedToast == dish::qml::formatUserNotice(
                            {dish::models::UserNoticeKind::InstallIdentityResetIncomplete}));
    CHECK(mixedSeverity == QStringLiteral("warning"));
}

TEST_CASE("WindowsMachineAnchor contract: Missing, atomic write/read, corrupt, and Win32 lock",
          "[identity][win10][anchor]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::filesystem::path anchorFile =
        std::filesystem::path(dir.path().toStdWString()) / L"sub" / L"install-anchor";
    dish::source::WindowsMachineAnchor anchor(anchorFile,
                                              AnchorRead{AnchorReadStatus::Ok, kGuidPcA});

    // Missing file returns Missing (never Unreadable).
    CHECK(anchor.readLocalAnchor().status == AnchorReadStatus::Missing);

    // Atomic write + read round-trip.
    const std::string anchorHex = std::string(16, 'a') + std::string(16, 'b');
    REQUIRE(anchor.writeLocalAnchor(anchorHex));
    const AnchorRead ok = anchor.readLocalAnchor();
    CHECK(ok.status == AnchorReadStatus::Ok);
    CHECK(ok.value == anchorHex);

    // Exclusively locked file (share mode 0) returns Unreadable (ERROR_SHARING_VIOLATION).
    HANDLE lock = ::CreateFileW(anchorFile.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    const AnchorRead locked = anchor.readLocalAnchor();
    ::CloseHandle(lock);
    CHECK(locked.status == AnchorReadStatus::Unreadable);

    // Corrupt non-hex file content returns Unreadable (never Missing).
    {
        std::ofstream out(anchorFile, std::ios::binary | std::ios::trunc);
        out << "corrupted-garbage-bytes";
    }
    CHECK(anchor.readLocalAnchor().status == AnchorReadStatus::Unreadable);

    // Replace failure (target is a directory) returns false and leaks ZERO .tmp* files (B4).
    const std::filesystem::path dirTarget =
        std::filesystem::path(dir.path().toStdWString()) / L"blocked" / L"install-anchor";
    std::error_code ec;
    REQUIRE(std::filesystem::create_directories(dirTarget, ec));
    dish::source::WindowsMachineAnchor blockedAnchor(dirTarget,
                                                     AnchorRead{AnchorReadStatus::Ok, kGuidPcA});
    CHECK_FALSE(blockedAnchor.writeLocalAnchor(anchorHex));
    int leakedTmpCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dirTarget.parent_path(), ec)) {
        const std::wstring name = entry.path().filename().wstring();
        if (name.find(L".tmp.") != std::wstring::npos) { ++leakedTmpCount; }
    }
    CHECK(leakedTmpCount == 0);

    // Default HKLM MachineGuid read succeeds on Windows without elevation.
    const dish::source::WindowsMachineAnchor realAnchor;
    const AnchorRead realGuid = realAnchor.readMachineGuid();
    CHECK(realGuid.status == AnchorReadStatus::Ok);
    CHECK_FALSE(dish::reducer::normalizeMachineGuid(realGuid.value).empty());
}
