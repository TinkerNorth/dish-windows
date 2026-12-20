// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/controllerdb/ControllerDbStore.h"

#include "core/controllerdb/DbFetch.h"
#include "core/controllerdb/DirectModel.h"
#include "source/controllerdb/ControllerDbJson.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QLoggingCategory>
#include <QSaveFile>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace dish::source::controllerdb {

namespace {

Q_LOGGING_CATEGORY(lcDishControllerDb, "dish.controllerdb")

constexpr const char* kCurrentFile = "current";
constexpr const char* kStringsPrefix = "strings/";
constexpr const char* kJsonSuffix = ".json";

// A path or a token of the core's, as Qt text.
QString pathOf(std::string_view path) {
    return QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size()));
}

QByteArray readWhole(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { return {}; }
    return file.readAll();
}

bool writeWhole(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) { return false; }
    const bool wrote = file.write(bytes) == bytes.size();
    return wrote && file.commit();
}

std::string sha256Hex(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
}

// "strings/pt-BR.json" is the pt-BR table; anything else is no strings file.
std::optional<std::string> stringsLocaleOf(const std::string& path) {
    const std::string prefix = kStringsPrefix;
    const std::string suffix = kJsonSuffix;
    const bool shaped = path.size() > prefix.size() + suffix.size() &&
                        path.compare(0, prefix.size(), prefix) == 0 &&
                        path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
    if (!shaped) { return std::nullopt; }
    return path.substr(prefix.size(), path.size() - prefix.size() - suffix.size());
}

// Each promised file this build fetches at its promised size and digest.
bool everyFileAsPromised(const cdb::DbManifest& manifest, const DbFiles& files) {
    for (const cdb::ManifestFile& promised : cdb::filesThisBuildFetches(manifest)) {
        const auto it = files.files.find(pathOf(promised.path));
        if (it == files.files.end()) { return false; }
        const QByteArray& bytes = it.value();
        if (!cdb::fileMatches(promised, sha256Hex(bytes), bytes.size())) { return false; }
    }
    return true;
}

std::optional<std::map<std::string, cdb::StringsTable>> stringsOf(const cdb::DbManifest& manifest,
                                                                  const DbFiles& files) {
    std::map<std::string, cdb::StringsTable> out;
    for (const cdb::ManifestFile& promised : cdb::filesThisBuildFetches(manifest)) {
        const std::optional<std::string> locale = stringsLocaleOf(promised.path);
        if (!locale.has_value()) { continue; }
        auto parsed = parseStringsTable(files.files.value(pathOf(promised.path)));
        auto* table = std::get_if<cdb::StringsTable>(&parsed);
        if (table == nullptr) { return std::nullopt; }
        out.emplace(*locale, std::move(*table));
    }
    return out;
}

} // namespace

QString controllerDbCacheRoot() {
    const QString base = qEnvironmentVariable("LOCALAPPDATA");
    if (base.isEmpty()) { return {}; }
    return QDir::fromNativeSeparators(base) + QStringLiteral("/Dish/controllers/v1");
}

DbFiles readDbFolder(const QString& dir) {
    DbFiles out;
    out.manifest = readWhole(dir + QLatin1Char('/') + pathOf(cdb::kManifestPath));
    for (const std::string_view path : cdb::kDbFilePaths) {
        const QString full = dir + QLatin1Char('/') + pathOf(path);
        if (!QFile::exists(full)) { continue; }
        out.files.insert(pathOf(path), readWhole(full));
    }
    return out;
}

cdb::CatalogPtr catalogFromFiles(const DbFiles& files, cdb::DbSource source) {
    auto parsedManifest = parseDbManifest(files.manifest);
    const auto* manifest = std::get_if<cdb::DbManifest>(&parsedManifest);
    if (manifest == nullptr || !cdb::manifestIsUsable(*manifest)) { return nullptr; }
    if (!everyFileAsPromised(*manifest, files)) { return nullptr; }

    auto parsedDb = parseControllerDb(files.files.value(pathOf(cdb::kRecordsPath)));
    auto* db = std::get_if<cdb::ControllerDb>(&parsedDb);
    if (db == nullptr || !cdb::recordsMatchManifest(*db, *manifest)) { return nullptr; }

    auto strings = stringsOf(*manifest, files);
    if (!strings.has_value()) { return nullptr; }
    return std::make_shared<const cdb::ControllerCatalog>(std::move(*db), std::move(*strings),
                                                          source);
}

ControllerDbStore::ControllerDbStore(source::ControllerDbPreferenceStore* prefs, QString bundledDir,
                                     QString cacheRoot)
    : arch::StateSource<ControllerDbStatus>(ControllerDbStatus{}), prefs_(prefs),
      bundledDir_(std::move(bundledDir)), cacheRoot_(std::move(cacheRoot)) {}

int ControllerDbStore::readBundledManifestVersion() const {
    if (bundledDir_.isEmpty()) { return 0; }
    const QByteArray manifestBytes =
        readWhole(bundledDir_ + QLatin1Char('/') + pathOf(cdb::kManifestPath));
    if (manifestBytes.isEmpty()) { return 0; }
    auto parsed = parseDbManifest(manifestBytes);
    const auto* manifest = std::get_if<cdb::DbManifest>(&parsed);
    if (manifest == nullptr || !cdb::manifestIsUsable(*manifest)) { return 0; }
    return manifest->dbVersion;
}

void ControllerDbStore::load() {
    bundled_.reset();
    active_.reset();
    lastLoadPasses_ = 0;

    bundledVersion_ = readBundledManifestVersion();
    cdb::CatalogPtr cached = loadCacheIfNewerThan(bundledVersion_, lastLoadPasses_);
    if (cached != nullptr && cached->dbVersion() > bundledVersion_) {
        active_ = std::move(cached);
        publish();
        qCInfo(lcDishControllerDb).nospace()
            << "controller database: bundled dbVersion " << bundledVersion_ << " with "
            << active_->db().records.size() << " records; in force dbVersion "
            << active_->dbVersion() << " (cache)";
        return;
    }

    bundled_ = catalogFromFiles(readDbFolder(bundledDir_), cdb::DbSource::Bundled);
    ++lastLoadPasses_;
    if (bundled_ == nullptr) {
        bundledVersion_ = 0;
        qCWarning(lcDishControllerDb) << "the bundled controller database did not verify";
    } else {
        bundledVersion_ = bundled_->dbVersion();
    }
    active_ = cdb::chooseActive(bundled_, cached);
    publish();
    // Once at start, so an image whose dish.exe lost the compiled-in resource (bundled version 0)
    // fails the bundle smoke test instead of shipping. When a newer cache won in single-pass load,
    // bundledVersion_ was already verified from the bundled manifest and active_ supplies the
    // non-zero record count without parsing the 390 KB bundled JSON a second time.
    const qsizetype reportedRecords =
        bundled_ != nullptr
            ? static_cast<qsizetype>(bundled_->db().records.size())
            : (active_ != nullptr ? static_cast<qsizetype>(active_->db().records.size()) : 0);
    const int activeVersion = active_ != nullptr ? active_->dbVersion() : 0;
    qCInfo(lcDishControllerDb).nospace()
        << "controller database: bundled dbVersion " << bundledVersion_ << " with "
        << reportedRecords << " records; in force dbVersion " << activeVersion;
}

cdb::CatalogPtr ControllerDbStore::bundled() const {
    if (bundled_ == nullptr && !bundledDir_.isEmpty()) {
        bundled_ = catalogFromFiles(readDbFolder(bundledDir_), cdb::DbSource::Bundled);
    }
    return bundled_;
}

cdb::CatalogPtr ControllerDbStore::fallbackFor(const cdb::CatalogPtr& active) const {
    if (bundled_ != nullptr) { return bundled_; }
    if (active == nullptr || active->source() != cdb::DbSource::Cache) { return nullptr; }
    for (const cdb::ControllerRecord& record : active->db().records) {
        if (cdb::isInert(record) || record.verification == cdb::Verification::Flagged) {
            return bundled();
        }
    }
    return nullptr;
}

cdb::CatalogPtr ControllerDbStore::loadCacheIfNewerThan(int minExclusiveVersion,
                                                        int& passes) const {
    if (cacheRoot_.isEmpty()) { return nullptr; }
    const QByteArray current =
        readWhole(cacheRoot_ + QLatin1Char('/') + QLatin1String(kCurrentFile)).trimmed();
    if (current.isEmpty()) { return nullptr; }
    bool ok = false;
    const int cachedVersion = current.toInt(&ok);
    if (ok && cachedVersion <= minExclusiveVersion) { return nullptr; }
    const QString folder = cacheRoot_ + QLatin1Char('/') + QString::fromLatin1(current);
    ++passes;
    return catalogFromFiles(readDbFolder(folder), cdb::DbSource::Cache);
}

// The folder first, `current` last: until that rename lands, the database in force is untouched.
bool ControllerDbStore::commit(const DbFiles& files, const cdb::CatalogPtr& catalog) {
    if (cacheRoot_.isEmpty() || catalog == nullptr) { return false; }
    const QString version = QString::number(catalog->dbVersion());
    const QString folder = cacheRoot_ + QLatin1Char('/') + version;
    if (!QDir().mkpath(folder + QStringLiteral("/strings"))) { return false; }
    if (!writeWhole(folder + QLatin1Char('/') + pathOf(cdb::kManifestPath), files.manifest)) {
        return false;
    }
    for (const auto& [path, bytes] : files.files.asKeyValueRange()) {
        if (!writeWhole(folder + QLatin1Char('/') + path, bytes)) { return false; }
    }
    if (!writeWhole(cacheRoot_ + QLatin1Char('/') + QLatin1String(kCurrentFile),
                    version.toLatin1())) {
        return false;
    }
    // The folders the swap retired; one an antivirus holds is tried again at the next commit.
    const QDir root(cacheRoot_);
    for (const QString& name : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (name != version) { QDir(root.filePath(name)).removeRecursively(); }
    }
    active_ = catalog;
    publish();
    return true;
}

void ControllerDbStore::setChecking(bool checking) {
    ControllerDbStatus next = state().value();
    next.checking = checking;
    setState(next);
}

void ControllerDbStore::recordCheck(std::int64_t atMs, cdb::CheckResult result) {
    prefs_->setLastCheck(ControllerDbLastCheck{atMs, pathOf(cdb::checkResultToken(result))});
    publish();
    // Every result, so the installed-app smoke test can tell a check that reached the host over
    // TLS (upToDate, updated) from one that did not (offline).
    const int activeVersion = active_ != nullptr ? active_->dbVersion() : 0;
    qCInfo(lcDishControllerDb).nospace().noquote()
        << "controller database: check " << pathOf(cdb::checkResultToken(result))
        << "; in force dbVersion " << activeVersion;
}

void ControllerDbStore::publish() {
    ControllerDbStatus next = state().value();
    next.bundledVersion = bundled_ != nullptr ? bundled_->dbVersion() : bundledVersion_;
    next.activeVersion = active_ != nullptr ? active_->dbVersion() : 0;
    next.source = active_ != nullptr ? active_->source() : cdb::DbSource::Bundled;
    const ControllerDbLastCheck last = prefs_->lastCheck();
    next.lastCheckAtMs = last.atMs;
    next.lastCheckResult = cdb::checkResultFrom(last.result.toStdString());
    setState(next);
}

} // namespace dish::source::controllerdb
