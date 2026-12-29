// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/library/AppArtworkCache.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

#include <algorithm>
#include <vector>

namespace dish::source::library {

namespace {

bool startsWithBytes(const QByteArray& data, const unsigned char* sig, qsizetype len) noexcept {
    if (data.size() < len) { return false; }
    for (qsizetype i = 0; i < len; ++i) {
        if (static_cast<unsigned char>(data[i]) != sig[i]) { return false; }
    }
    return true;
}

bool startsWithAscii(const QByteArray& data, const char* sig, qsizetype len) noexcept {
    if (data.size() < len) { return false; }
    for (qsizetype i = 0; i < len; ++i) {
        if (data[i] != sig[i]) { return false; }
    }
    return true;
}

} // namespace

AppArtworkCache::AppArtworkCache(QString cacheDir, int memoryBudgetBytes, qint64 diskBudgetBytes)
    : cacheDir_(cacheDir.isEmpty() ? defaultCacheDirectory() : std::move(cacheDir)),
      diskBudgetBytes_(std::max<qint64>(diskBudgetBytes, 1024LL * 1024LL)),
      memoryCache_(std::max(memoryBudgetBytes, 1024 * 1024)) {}

QString AppArtworkCache::defaultCacheDirectory() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty()) { return QDir::tempPath() + QStringLiteral("/dish-art-cache"); }
    return base + QStringLiteral("/art");
}

QString AppArtworkCache::cacheDirectory() const { return cacheDir_; }

bool AppArtworkCache::hasValidImageMagic(const QByteArray& bytes) noexcept {
    if (bytes.size() < 4) { return false; }
    // PNG: 89 50 4E 47 0D 0A 1A 0A
    static constexpr unsigned char kPng[8] = {0x89U, 0x50U, 0x4EU, 0x47U,
                                              0x0DU, 0x0AU, 0x1AU, 0x0AU};
    if (startsWithBytes(bytes, kPng, 8)) { return true; }
    // JPEG: FF D8 FF
    static constexpr unsigned char kJpg[3] = {0xFFU, 0xD8U, 0xFFU};
    if (startsWithBytes(bytes, kJpg, 3)) { return true; }
    // WebP: RIFF....WEBP
    if (bytes.size() >= 12 && startsWithAscii(bytes, "RIFF", 4) && bytes[8] == 'W' &&
        bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
        return true;
    }
    // GIF: GIF87a / GIF89a
    if (bytes.size() >= 6 &&
        (startsWithAscii(bytes, "GIF87a", 6) || startsWithAscii(bytes, "GIF89a", 6))) {
        return true;
    }
    // BMP: BM
    if (bytes[0] == 'B' && bytes[1] == 'M') { return true; }
    // ICO: 00 00 01 00
    static constexpr unsigned char kIco[4] = {0x00U, 0x00U, 0x01U, 0x00U};
    return startsWithBytes(bytes, kIco, 4);
}

QSize AppArtworkCache::normalizeRequestedSize(const QSize& requestedSize) noexcept {
    if (!requestedSize.isValid() || requestedSize.isEmpty()) { return {}; }
    return {std::clamp(requestedSize.width(), 1, kMaxDecodeWidth),
            std::clamp(requestedSize.height(), 1, kMaxDecodeHeight)};
}

QImage AppArtworkCache::decodeScaledImage(const QByteArray& bytes, const QSize& requestedSize) {
    if (bytes.isEmpty() || static_cast<qint64>(bytes.size()) > kMaxArtFileBytes) { return {}; }
    if (!hasValidImageMagic(bytes)) { return {}; }
    QByteArray copy = bytes;
    QBuffer buffer(&copy);
    if (!buffer.open(QIODevice::ReadOnly)) { return {}; }

    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QSize nativeSize = reader.size();
    const QSize boundedReq = normalizeRequestedSize(requestedSize);
    if (nativeSize.isValid() && !nativeSize.isEmpty()) {
        QSize target = nativeSize;
        if (boundedReq.isValid()) {
            // KeepAspectRatioByExpanding prevents portrait covers from over-shrinking
            // when rendered inside wider tiles, while still never upscaling past native.
            const QSize expanded = nativeSize.scaled(boundedReq, Qt::KeepAspectRatioByExpanding);
            if (expanded.width() < nativeSize.width() && expanded.height() < nativeSize.height()) {
                target = expanded;
            }
        }
        if (target.width() > kMaxDecodeWidth || target.height() > kMaxDecodeHeight) {
            target = target.scaled(QSize(kMaxDecodeWidth, kMaxDecodeHeight), Qt::KeepAspectRatio);
        }
        if (target.isValid() && !target.isEmpty() && target != nativeSize) {
            reader.setScaledSize(target);
        }
    } else if (boundedReq.isValid()) {
        reader.setScaledSize(boundedReq);
    }
    return reader.read();
}

QString AppArtworkCache::pcHash(const QString& pcId) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(pcId.toUtf8());
    return QString::fromLatin1(hash.result().toHex().left(16));
}

QString AppArtworkCache::pcArtDir(const QString& pcId) const {
    return cacheDir_ + QLatin1Char('/') + pcHash(pcId);
}

QString AppArtworkCache::libraryCacheDir() const {
    return QDir(cacheDir_ + QStringLiteral("/../library-cache"))
        .cleanPath(cacheDir_ + QStringLiteral("/../library-cache"));
}

QString AppArtworkCache::libraryCacheFile(const QString& pcId) const {
    return libraryCacheDir() + QLatin1Char('/') + pcHash(pcId) + QStringLiteral(".json");
}

QString AppArtworkCache::hashKey(const QString& pcId, const QString& appId,
                                 const QString& variant) {
    const QByteArray pcUtf8 = pcId.toUtf8();
    const QByteArray appUtf8 = appId.toUtf8();
    const QByteArray varUtf8 =
        (variant.isEmpty() ? QStringLiteral("cover") : variant.toLower()).toUtf8();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    static constexpr char kNul = '\0';
    const auto feedField = [&hash](const QByteArray& field) {
        const QByteArray lenPrefix = QByteArray::number(field.size()) + ':';
        hash.addData(QByteArrayView(lenPrefix));
        hash.addData(QByteArrayView(field));
        hash.addData(QByteArrayView(&kNul, 1));
    };
    feedField(pcUtf8);
    feedField(appUtf8);
    feedField(varUtf8);
    return QString::fromLatin1(hash.result().toHex());
}

QString AppArtworkCache::memoryKey(const QString& hash, const QSize& requestedSize) {
    const QSize norm = normalizeRequestedSize(requestedSize);
    if (!norm.isValid()) { return hash; }
    return QStringLiteral("%1@%2x%3").arg(hash).arg(norm.width()).arg(norm.height());
}

std::optional<CachedArtDiskEntry>
AppArtworkCache::lookupMemoryEntry(const QString& pcId, const QString& appId,
                                   const QString& variant, const QSize& requestedSize) const {
    const QString key = memoryKey(hashKey(pcId, appId, variant), requestedSize);
    const std::lock_guard<std::mutex> lock(mutex_);
    if (const CachedArtDiskEntry* cached = memoryCache_.object(key);
        cached != nullptr && !cached->image.isNull()) {
        return *cached;
    }
    return std::nullopt;
}

std::optional<QImage> AppArtworkCache::lookupMemory(const QString& pcId, const QString& appId,
                                                    const QString& variant,
                                                    const QSize& requestedSize) const {
    if (auto entry = lookupMemoryEntry(pcId, appId, variant, requestedSize); entry.has_value()) {
        return std::move(entry->image);
    }
    return std::nullopt;
}

QString AppArtworkCache::diskEtag(const QString& pcId, const QString& appId,
                                  const QString& variant) const {
    const QString hash = hashKey(pcId, appId, variant);
    const std::lock_guard<std::mutex> lock(mutex_);
    QFile etagFile(pcArtDir(pcId) + QLatin1Char('/') + hash + QStringLiteral(".etag"));
    if (!etagFile.open(QIODevice::ReadOnly)) {
        etagFile.setFileName(cacheDir_ + QLatin1Char('/') + hash + QStringLiteral(".etag"));
        if (!etagFile.open(QIODevice::ReadOnly)) { return {}; }
    }
    return QString::fromUtf8(etagFile.readAll()).trimmed();
}

std::optional<CachedArtDiskEntry> AppArtworkCache::lookupDisk(const QString& pcId,
                                                              const QString& appId,
                                                              const QString& variant,
                                                              const QSize& requestedSize) {
    const QString hash = hashKey(pcId, appId, variant);
    const QString pcDir = pcArtDir(pcId);
    QString activeBinPath;
    QString activeEtagPath;
    QByteArray rawBytes;
    QString etag;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const QString memKey = memoryKey(hash, requestedSize);
        if (const CachedArtDiskEntry* cached = memoryCache_.object(memKey);
            cached != nullptr && !cached->image.isNull()) {
            return *cached;
        }

        activeBinPath = pcDir + QLatin1Char('/') + hash + QStringLiteral(".bin");
        activeEtagPath = pcDir + QLatin1Char('/') + hash + QStringLiteral(".etag");
        QFile binFile(activeBinPath);
        if (!binFile.open(QIODevice::ReadOnly)) {
            activeBinPath = cacheDir_ + QLatin1Char('/') + hash + QStringLiteral(".bin");
            activeEtagPath = cacheDir_ + QLatin1Char('/') + hash + QStringLiteral(".etag");
            binFile.setFileName(activeBinPath);
            if (!binFile.open(QIODevice::ReadOnly)) { return std::nullopt; }
        }
        const qint64 diskSize = binFile.size();
        if (diskSize <= 0 || diskSize > kMaxArtFileBytes) {
            binFile.close();
            QFile::remove(activeBinPath);
            QFile::remove(activeEtagPath);
            return std::nullopt;
        }
        rawBytes = binFile.readAll();
        binFile.close();
        if (static_cast<qint64>(rawBytes.size()) > kMaxArtFileBytes) {
            QFile::remove(activeBinPath);
            QFile::remove(activeEtagPath);
            return std::nullopt;
        }

        QFile etagFile(activeEtagPath);
        if (etagFile.open(QIODevice::ReadOnly)) {
            etag = QString::fromUtf8(etagFile.readAll()).trimmed();
        }
    }

    // Decode outside mutex_ so concurrent image reads never block each other.
    QImage img = decodeScaledImage(rawBytes, requestedSize);
    if (img.isNull()) {
        // Delete corrupt cached bytes so future fetches re-download cleanly.
        const std::lock_guard<std::mutex> lock(mutex_);
        QFile::remove(activeBinPath);
        QFile::remove(activeEtagPath);
        return std::nullopt;
    }

    // Touch mtime on hit so disk eviction follows true LRU order.
    {
        QFile touchFile(activeBinPath);
        if (touchFile.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
            static_cast<void>(touchFile.setFileTime(QDateTime::currentDateTimeUtc(),
                                                    QFileDevice::FileModificationTime));
        }
    }

    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const int cost =
            static_cast<int>(std::clamp<qsizetype>(img.sizeInBytes(), 1, memoryCache_.maxCost()));
        memoryCache_.insert(memoryKey(hash, requestedSize),
                            new CachedArtDiskEntry{img, etag, variant, QString()}, cost);
    }
    return CachedArtDiskEntry{std::move(img), std::move(etag), variant, QString()};
}

std::optional<QImage>
AppArtworkCache::storeImageBytes(const QString& pcId, const QString& appId, const QString& variant,
                                 const QByteArray& rawBytes, const QString& etag,
                                 const QSize& requestedSize, const QString& resolvedVariant,
                                 const QString& resolvedAspect) {
    if (rawBytes.isEmpty() || static_cast<qint64>(rawBytes.size()) > kMaxArtFileBytes) {
        return std::nullopt;
    }
    if (!hasValidImageMagic(rawBytes)) { return std::nullopt; }
    QImage img = decodeScaledImage(rawBytes, requestedSize);
    if (img.isNull()) { return std::nullopt; }

    const QString hash = hashKey(pcId, appId, variant);
    const QString pcDir = pcArtDir(pcId);
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        QDir().mkpath(pcDir);

        const QString binPath = pcDir + QLatin1Char('/') + hash + QStringLiteral(".bin");
        QSaveFile binOut(binPath);
        if (binOut.open(QIODevice::WriteOnly)) {
            binOut.write(rawBytes);
            binOut.commit();
        }

        const QString etagPath = pcDir + QLatin1Char('/') + hash + QStringLiteral(".etag");
        if (!etag.isEmpty()) {
            QSaveFile etagOut(etagPath);
            if (etagOut.open(QIODevice::WriteOnly)) {
                etagOut.write(etag.toUtf8());
                etagOut.commit();
            }
        } else {
            QFile::remove(etagPath);
        }

        const int cost =
            static_cast<int>(std::clamp<qsizetype>(img.sizeInBytes(), 1, memoryCache_.maxCost()));
        memoryCache_.insert(
            memoryKey(hash, requestedSize),
            new CachedArtDiskEntry{img, etag, resolvedVariant.isEmpty() ? variant : resolvedVariant,
                                   resolvedAspect},
            cost);
    }
    // Prune disk budget asynchronously off mutex_ so concurrent lookups never stall.
    scheduleBackgroundPrune();
    return img;
}

void AppArtworkCache::purgeConnection(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        memoryCache_.clear();
        QDir pcDir(pcArtDir(pcId));
        if (pcDir.exists()) { pcDir.removeRecursively(); }
    }
    purgeLibraryMetadata(pcId);
}

void AppArtworkCache::saveLibraryMetadata(const QString& pcId,
                                          const QList<models::ScreenAppDto>& apps) {
    if (pcId.isEmpty()) { return; }
    QJsonArray arr;
    const int limit = std::min<int>(static_cast<int>(apps.size()), kMaxCachedLibraryAppsPerPc);
    for (int i = 0; i < limit; ++i) { arr.append(apps[i].toJson()); }
    const QJsonObject root{
        {"schemaVersion", 1},
        {"pcId", pcId},
        {"apps", arr},
    };
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    const std::lock_guard<std::mutex> lock(mutex_);
    QDir().mkpath(libraryCacheDir());
    QSaveFile out(libraryCacheFile(pcId));
    if (out.open(QIODevice::WriteOnly)) {
        out.write(payload);
        out.commit();
    }
}

QList<models::ScreenAppDto> AppArtworkCache::loadLibraryMetadata(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    QByteArray raw;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        QFile in(libraryCacheFile(pcId));
        if (!in.open(QIODevice::ReadOnly)) { return {}; }
        raw = in.readAll();
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) { return {}; }
    const QJsonArray arr = doc.object().value(QLatin1String("apps")).toArray();
    QList<models::ScreenAppDto> out;
    const int limit = std::min<int>(static_cast<int>(arr.size()), kMaxCachedLibraryAppsPerPc);
    out.reserve(limit);
    for (int i = 0; i < limit; ++i) {
        if (arr[i].isObject()) { out.append(models::ScreenAppDto::fromJson(arr[i].toObject())); }
    }
    return out;
}

void AppArtworkCache::purgeLibraryMetadata(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    const std::lock_guard<std::mutex> lock(mutex_);
    QFile::remove(libraryCacheFile(pcId));
}

void AppArtworkCache::clearMemory() {
    const std::lock_guard<std::mutex> lock(mutex_);
    memoryCache_.clear();
}

void AppArtworkCache::clearAll() {
    const std::lock_guard<std::mutex> lock(mutex_);
    memoryCache_.clear();
    QDir dir(cacheDir_);
    if (dir.exists()) {
        const QFileInfoList entries =
            dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo& fi : entries) {
            if (fi.isDir()) {
                QDir(fi.absoluteFilePath()).removeRecursively();
            } else {
                QFile::remove(fi.absoluteFilePath());
            }
        }
    }
    QDir libDir(libraryCacheDir());
    if (libDir.exists()) { libDir.removeRecursively(); }
}

void AppArtworkCache::scheduleBackgroundPrune() {
    if (pruneRunning_->exchange(true, std::memory_order_acq_rel)) { return; }
    const QString dirCopy = cacheDir_;
    const qint64 budgetCopy = diskBudgetBytes_;
    auto flag = pruneRunning_;
    if (auto* pool = QThreadPool::globalInstance(); pool != nullptr) {
        pool->start([dirCopy, budgetCopy, flag = std::move(flag)]() {
            pruneDiskBudgetAt(dirCopy, budgetCopy);
            flag->store(false, std::memory_order_release);
        });
    } else {
        pruneDiskBudgetAt(dirCopy, budgetCopy);
        flag->store(false, std::memory_order_release);
    }
}

void AppArtworkCache::pruneDiskBudgetAt(const QString& cacheDir, qint64 diskBudgetBytes) {
    QDir dir(cacheDir);
    if (!dir.exists()) { return; }
    qint64 totalBytes = 0;
    std::vector<QFileInfo> sorted;
    QDirIterator it(cacheDir, QStringList{QStringLiteral("*.bin")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        totalBytes += fi.size();
        sorted.push_back(fi);
    }
    if (totalBytes <= diskBudgetBytes) { return; }

    std::sort(sorted.begin(), sorted.end(), [](const QFileInfo& a, const QFileInfo& b) {
        return a.lastModified() < b.lastModified();
    });
    for (const QFileInfo& fi : sorted) {
        if (totalBytes <= diskBudgetBytes) { break; }
        totalBytes -= fi.size();
        const QString base = fi.completeBaseName();
        QFile::remove(fi.absoluteFilePath());
        QFile::remove(fi.absolutePath() + QLatin1Char('/') + base + QStringLiteral(".etag"));
    }
}

} // namespace dish::source::library
