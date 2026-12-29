// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thread-safe bounded memory + persistent ETag disk cache for D-104 game
// box-art / hero / logo / icon assets (%LOCALAPPDATA%\Dish\cache\art\).
// Decodes with QImageReader::setScaledSize() off the GUI thread and validates
// image magic bytes before writing to disk. Lives in dish_core (outside all
// hot-path thread directories) so DishTests exercises it directly.

#pragma once

#include "Models/Models.h"
#include "repository/OfflineAppLibraryStore.h"

#include <QByteArray>
#include <QCache>
#include <QImage>
#include <QList>
#include <QSize>
#include <QString>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>

namespace dish::source::library {

struct CachedArtDiskEntry {
    QImage image;
    QString etag;
    QString variant;
    QString aspect;
};

class AppArtworkCache : public repository::IOfflineAppLibraryStore {
  public:
    static constexpr int kDefaultMemoryBudgetBytes = 64 * 1024 * 1024; // 64 MiB
    static constexpr qint64 kDefaultDiskBudgetBytes = 128LL * 1024LL * 1024LL;
    static constexpr qint64 kMaxArtFileBytes = 4LL * 1024LL * 1024LL; // 4 MiB payload cap
    static constexpr int kMaxDecodeWidth = 1920;
    static constexpr int kMaxDecodeHeight = 1080;
    static constexpr int kMaxCachedLibraryAppsPerPc = 1000;

    explicit AppArtworkCache(QString cacheDir = QString(),
                             int memoryBudgetBytes = kDefaultMemoryBudgetBytes,
                             qint64 diskBudgetBytes = kDefaultDiskBudgetBytes);
    ~AppArtworkCache() override = default;

    AppArtworkCache(const AppArtworkCache&) = delete;
    AppArtworkCache& operator=(const AppArtworkCache&) = delete;

    QString cacheDirectory() const;

    // Magic-byte check for PNG, JPEG, WebP, BMP, GIF, and ICO payloads so error
    // responses or corrupt bytes never poison the cache.
    static bool hasValidImageMagic(const QByteArray& bytes) noexcept;

    // Decodes raw image bytes with aspect-preserving QImageReader::setScaledSize
    // downsampling bounded to requestedSize (and <= 1920x1080). Rejects payloads
    // larger than kMaxArtFileBytes before decoding.
    static QImage decodeScaledImage(const QByteArray& bytes, const QSize& requestedSize);

    // Memory-only fast lookup returning both decoded image and cached ETag
    // (zero disk I/O).
    std::optional<CachedArtDiskEntry> lookupMemoryEntry(const QString& pcId, const QString& appId,
                                                        const QString& variant,
                                                        const QSize& requestedSize) const;

    // Memory-only fast lookup returning just the decoded image (zero disk I/O).
    std::optional<QImage> lookupMemory(const QString& pcId, const QString& appId,
                                       const QString& variant, const QSize& requestedSize) const;

    // Returns stored ETag on disk (empty if not cached on disk).
    QString diskEtag(const QString& pcId, const QString& appId, const QString& variant) const;

    // Reads & decodes a disk-cached asset, populating the memory cache on hit.
    // Enforces kMaxArtFileBytes before reading from disk and evicts oversized files.
    std::optional<CachedArtDiskEntry> lookupDisk(const QString& pcId, const QString& appId,
                                                 const QString& variant,
                                                 const QSize& requestedSize);

    // Validates size <= kMaxArtFileBytes and magic bytes, persists raw bytes +
    // ETag atomically on disk, triggers off-mutex background LRU disk prune,
    // decodes scaled QImage, and stores image + ETag in the memory cache.
    std::optional<QImage> storeImageBytes(const QString& pcId, const QString& appId,
                                          const QString& variant, const QByteArray& rawBytes,
                                          const QString& etag, const QSize& requestedSize,
                                          const QString& resolvedVariant = QString(),
                                          const QString& resolvedAspect = QString());

    // Removes all cached memory & disk artwork + offline library metadata for a
    // forgotten PC.
    void purgeConnection(const QString& pcId) override;

    // Persistent offline /api/screen/library metadata cache (bounded to
    // kMaxCachedLibraryAppsPerPc per PC, evicted on Forget PC).
    void saveLibraryMetadata(const QString& pcId, const QList<models::ScreenAppDto>& apps) override;
    QList<models::ScreenAppDto> loadLibraryMetadata(const QString& pcId) const override;
    void purgeLibraryMetadata(const QString& pcId);

    void clearMemory();
    void clearAll();

  private:
    static QString defaultCacheDirectory();
    static QString pcHash(const QString& pcId);
    static QString hashKey(const QString& pcId, const QString& appId, const QString& variant);
    static QString memoryKey(const QString& hash, const QSize& requestedSize);
    static QSize normalizeRequestedSize(const QSize& requestedSize) noexcept;
    QString pcArtDir(const QString& pcId) const;
    QString libraryCacheDir() const;
    QString libraryCacheFile(const QString& pcId) const;
    void scheduleBackgroundPrune();
    static void pruneDiskBudgetAt(const QString& cacheDir, qint64 diskBudgetBytes);

    QString cacheDir_;
    qint64 diskBudgetBytes_ = kDefaultDiskBudgetBytes;
    mutable std::mutex mutex_;
    mutable QCache<QString, CachedArtDiskEntry> memoryCache_;
    std::shared_ptr<std::atomic<bool>> pruneRunning_ = std::make_shared<std::atomic<bool>>(false);
};

} // namespace dish::source::library
