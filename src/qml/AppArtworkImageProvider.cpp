// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppArtworkImageProvider.h"

#include "AppModel.h"
#include "Network/MoonlightManager.h"
#include "Network/WifiConnectionManager.h"

#include <QMetaObject>
#include <QPointer>
#include <QQuickTextureFactory>
#include <QThreadPool>
#include <QUrl>
#include <QUrlQuery>

#include <atomic>
#include <utility>

namespace dish::qml {

namespace {

struct ParsedArtRequest {
    bool valid = false;
    QString pcId;
    QString variant;
    QString appId;
    QString expectedEtag;
};

ParsedArtRequest parseArtId(const QString& rawId) {
    ParsedArtRequest out;
    const qsizetype qPos = rawId.indexOf(QLatin1Char('?'));
    const QString pathPart = qPos >= 0 ? rawId.left(qPos) : rawId;
    if (qPos >= 0) {
        const QUrlQuery query(rawId.mid(qPos + 1));
        out.expectedEtag = query.queryItemValue(QStringLiteral("etag"), QUrl::FullyDecoded);
    }
    const QStringList segs = pathPart.split(QLatin1Char('/'));
    if (segs.size() < 3) { return out; }
    out.pcId = QUrl::fromPercentEncoding(segs[0].toUtf8());
    out.variant = QUrl::fromPercentEncoding(segs[1].toUtf8()).toLower();
    out.appId = QUrl::fromPercentEncoding(segs.mid(2).join(QLatin1Char('/')).toUtf8());
    if (out.pcId.isEmpty() || out.appId.isEmpty()) { return out; }
    if (out.variant != QLatin1String("cover") && out.variant != QLatin1String("hero") &&
        out.variant != QLatin1String("logo") && out.variant != QLatin1String("icon")) {
        out.variant = QStringLiteral("cover");
    }
    out.valid = true;
    return out;
}

class AppArtworkResponse final : public QQuickImageResponse {
  public:
    AppArtworkResponse(QPointer<dish::AppModel> model,
                       std::shared_ptr<source::library::AppArtworkCache> cache,
                       ParsedArtRequest req, const QSize& requestedSize)
        : model_(std::move(model)), cache_(std::move(cache)), req_(std::move(req)),
          requestedSize_(requestedSize) {
        if (!req_.valid || !cache_) {
            finishWithImage({});
            return;
        }
        if (auto mem = cache_->lookupMemory(req_.pcId, req_.appId, req_.variant, requestedSize_);
            mem.has_value() &&
            (req_.expectedEtag.isEmpty() ||
             cache_->diskEtag(req_.pcId, req_.appId, req_.variant) == req_.expectedEtag)) {
            finishWithImage(std::move(*mem));
            return;
        }
        startDiskAndNetworkLookup();
    }

    QQuickTextureFactory* textureFactory() const override {
        if (image_.isNull()) { return nullptr; }
        return QQuickTextureFactory::textureFactoryForImage(image_);
    }

    void cancel() override { cancelled_.store(true, std::memory_order_release); }

  private:
    void finishWithImage(QImage img) {
        if (done_.exchange(true, std::memory_order_acq_rel)) { return; }
        QPointer<AppArtworkResponse> self(this);
        QMetaObject::invokeMethod(
            this,
            [self, img = std::move(img)]() mutable {
                if (self != nullptr) {
                    self->image_ = std::move(img);
                    emit self->finished();
                }
            },
            Qt::QueuedConnection);
    }

    void startDiskAndNetworkLookup() {
        QPointer<AppArtworkResponse> self(this);
        QPointer<dish::AppModel> model = model_;
        auto cache = cache_;
        const ParsedArtRequest req = req_;
        const QSize size = requestedSize_;
        QThreadPool::globalInstance()->start([self, model, cache, req, size] {
            if (self == nullptr || self->cancelled_.load(std::memory_order_acquire)) { return; }
            auto disk = cache->lookupDisk(req.pcId, req.appId, req.variant, size);
            if (disk.has_value() &&
                (req.expectedEtag.isEmpty() || disk->etag == req.expectedEtag)) {
                if (self != nullptr && !self->cancelled_.load(std::memory_order_acquire)) {
                    self->finishWithImage(std::move(disk->image));
                }
                return;
            }
            const QString cachedEtag = disk.has_value() ? disk->etag : QString();
            QImage staleFallback = disk.has_value() ? std::move(disk->image) : QImage();
            if (self == nullptr || self->cancelled_.load(std::memory_order_acquire)) { return; }
            if (model == nullptr) {
                self->finishWithImage(std::move(staleFallback));
                return;
            }
            // Dispatch authenticated HTTP/mTLS fetch strictly on AppModel's main GUI thread.
            QMetaObject::invokeMethod(
                model,
                [self, cachedEtag, staleFallback = std::move(staleFallback)]() mutable {
                    if (self != nullptr) {
                        self->fetchFromHost(cachedEtag, std::move(staleFallback));
                    }
                },
                Qt::QueuedConnection);
        });
    }

    void fetchFromHost(const QString& cachedEtag, QImage staleFallback) {
        if (cancelled_.load(std::memory_order_acquire) || model_ == nullptr) {
            finishWithImage(std::move(staleFallback));
            return;
        }
        QPointer<AppArtworkResponse> self(this);
        const bool isMoonlight = req_.pcId.startsWith(QLatin1String("ml:"));

        if (isMoonlight) {
            if (model_->moonlight() == nullptr || req_.variant != QLatin1String("cover")) {
                finishWithImage(std::move(staleFallback));
                return;
            }
            model_->moonlight()->fetchAppArtwork(
                req_.pcId, req_.appId,
                [self, staleFallback = std::move(staleFallback)](const QByteArray& bytes,
                                                                 bool ok) mutable {
                    if (self == nullptr || self->cancelled_.load(std::memory_order_acquire)) {
                        return;
                    }
                    if (!ok || bytes.isEmpty()) {
                        self->finishWithImage(std::move(staleFallback));
                        return;
                    }
                    self->decodeAndStoreOnPool(bytes, QString(), std::move(staleFallback));
                });
            return;
        }

        if (model_->wifi() == nullptr) {
            finishWithImage(std::move(staleFallback));
            return;
        }
        const bool sent = model_->wifi()->fetchScreenAppArt(
            req_.pcId, req_.appId, req_.variant, cachedEtag,
            [self, staleFallback = std::move(staleFallback)](
                int status, bool timedOut, const QByteArray& bytes, const QString& etag) mutable {
                if (self == nullptr || self->cancelled_.load(std::memory_order_acquire)) { return; }
                if (status == 304 && !staleFallback.isNull()) {
                    self->finishWithImage(std::move(staleFallback));
                    return;
                }
                if (timedOut || status != 200 || bytes.isEmpty()) {
                    self->finishWithImage(std::move(staleFallback));
                    return;
                }
                self->decodeAndStoreOnPool(bytes, etag, std::move(staleFallback));
            });
        if (!sent) { finishWithImage(std::move(staleFallback)); }
    }

    void decodeAndStoreOnPool(QByteArray rawBytes, QString etag, QImage staleFallback) {
        QPointer<AppArtworkResponse> self(this);
        auto cache = cache_;
        const ParsedArtRequest req = req_;
        const QSize size = requestedSize_;
        QThreadPool::globalInstance()->start(
            [self, cache, req, size, rawBytes = std::move(rawBytes), etag = std::move(etag),
             staleFallback = std::move(staleFallback)]() mutable {
                if (self == nullptr || self->cancelled_.load(std::memory_order_acquire)) { return; }
                const QString effectiveEtag = etag.isEmpty() ? req.expectedEtag : etag;
                if (auto stored = cache->storeImageBytes(req.pcId, req.appId, req.variant, rawBytes,
                                                         effectiveEtag, size);
                    stored.has_value()) {
                    if (self != nullptr) { self->finishWithImage(std::move(*stored)); }
                    return;
                }
                if (self != nullptr) { self->finishWithImage(std::move(staleFallback)); }
            });
    }

    QPointer<dish::AppModel> model_;
    std::shared_ptr<source::library::AppArtworkCache> cache_;
    ParsedArtRequest req_;
    QSize requestedSize_;
    QImage image_;
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> done_{false};
};

} // namespace

AppArtworkImageProvider::AppArtworkImageProvider(
    dish::AppModel* model, std::shared_ptr<source::library::AppArtworkCache> cache)
    : model_(model), cache_(std::move(cache)) {}

QQuickImageResponse* AppArtworkImageProvider::requestImageResponse(const QString& id,
                                                                   const QSize& requestedSize) {
    return new AppArtworkResponse(model_, cache_, parseArtId(id), requestedSize);
}

} // namespace dish::qml
