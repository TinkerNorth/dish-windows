// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thread-safe bounded memory + persistent ETag disk cache for D-104 game
// box-art / hero / logo / icon assets (%LOCALAPPDATA%\Dish\cache\art\).
// Decodes with QImageReader::setScaledSize() off the GUI thread and validates
// image magic bytes before writing to disk. Lives in dish_core (outside all
// hot-path thread directories) so DishTests exercises it directly.

#pragma once

#include <QByteArray>
#include <QCache>
#include <QImage>
#include <QSize>
#include <QString>

#include <cstdint>
#include <mutex>
#include <optional>

namespace dish::source::library {

struct CachedArtDiskEntry {
    QImage image;
    QString etag;
};

class AppArtworkCache {
  public:
    static constexpr int kDefaultMemoryBudgetBytes = 64 * 1024 * 1024; // 64 MiB
    static constexpr qint64 kDefaultDiskBudgetBytes = 128LL * 1024LL * 1024LL;
    static constexpr int kMaxDecodeWidth = 1920;
    static constexpr int kMaxDecodeHeight = 1080;

    explicit AppArtworkCache(QString cacheDir = QString(),
                             int memoryBudgetBytes = kDefaultMemoryBudgetBytes,
                             qint64 diskBudgetBytes = kDefaultDiskBudgetBytes);
    ~AppArtworkCache() = default;

    AppArtworkCache(const AppArtworkCache&) = delete;
    AppArtworkCache& operator=(const AppArtworkCache&) = delete;

    QString cacheDirectory() const;

    // Magic-byte check for PNG, JPEG, WebP, BMP, GIF, and ICO payloads so error
    // responses or corrupt bytes never poison the cache.
    static bool hasValidImageMagic(const QByteArray& bytes) noexcept;

    // Decodes raw image bytes with aspect-preserving QImageReader::setScaledSize
    // downsampling bounded to requestedSize (and <= 1920x1080).
    static QImage decodeScaledImage(const QByteArray& bytes, const QSize& requestedSize);

    // Memory-only fast lookup (keyed by pcId, appId, variant, requestedSize).
    std::optional<QImage> lookupMemory(const QString& pcId, const QString& appId,
                                       const QString& variant, const QSize& requestedSize) const;

    // Returns stored ETag on disk (empty if not cached on disk).
    QString diskEtag(const QString& pcId, const QString& appId, const QString& variant) const;

    // Reads & decodes a disk-cached asset, populating the memory cache on hit.
    std::optional<CachedArtDiskEntry> lookupDisk(const QString& pcId, const QString& appId,
                                                 const QString& variant,
                                                 const QSize& requestedSize);

    // Validates magic bytes, persists raw bytes + ETag atomically on disk,
    // enforces disk budget, decodes scaled QImage, and stores in memory cache.
    std::optional<QImage> storeImageBytes(const QString& pcId, const QString& appId,
                                          const QString& variant, const QByteArray& rawBytes,
                                          const QString& etag, const QSize& requestedSize);

    void clearMemory();
    void clearAll();

  private:
    static QString defaultCacheDirectory();
    static QString hashKey(const QString& pcId, const QString& appId, const QString& variant);
    static QString memoryKey(const QString& hash, const QSize& requestedSize);
    static QSize normalizeRequestedSize(const QSize& requestedSize) noexcept;
    void pruneDiskBudgetLocked();

    QString cacheDir_;
    qint64 diskBudgetBytes_ = kDefaultDiskBudgetBytes;
    mutable std::mutex mutex_;
    mutable QCache<QString, QImage> memoryCache_;
};

} // namespace dish::source::library
