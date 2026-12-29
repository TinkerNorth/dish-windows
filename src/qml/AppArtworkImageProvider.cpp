// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppArtworkImageProvider.h"

#include "app/AppModel.h"
#include "Network/MoonlightManager.h"
#include "Network/WifiConnectionManager.h"

#include <QMetaObject>
#include <QQuickTextureFactory>
#include <QThreadPool>
#include <QUrl>
#include <QUrlQuery>

#include <deque>
#include <functional>
#include <mutex>
#include <utility>

namespace dish::qml {

struct AppArtworkProviderContext {
    static constexpr int kMaxConcurrentFetches = 4;

    AppArtworkProviderContext(dish::AppModel* m,
                              std::shared_ptr<source::library::AppArtworkCache> c)
        : model(m), cache(std::move(c)) {}

    std::mutex mutex;
    dish::AppModel* model = nullptr;
    std::shared_ptr<source::library::AppArtworkCache> cache;
    struct PendingFetch {
        std::function<void()> run;
        std::function<void()> cancel;
    };

    // Bounded 4-slot LIFO network fetch queue (GUI thread only) so rapidly
    // scrolled virtualized library grids prioritize currently visible tiles.
    int inFlightFetches = 0;
    std::deque<PendingFetch> lifoQueue;
};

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
    struct SharedState {
        std::mutex mutex;
        AppArtworkResponse* owner = nullptr;
        QImage image;
        QImage staleFallback;
        bool cancelled = false;
        bool finishedEmitted = false;
    };

    AppArtworkResponse(std::shared_ptr<AppArtworkProviderContext> ctx, ParsedArtRequest req,
                       const QSize& requestedSize)
        : state_(std::make_shared<SharedState>()) {
        state_->owner = this;

        std::shared_ptr<source::library::AppArtworkCache> cache;
        if (ctx) {
            const std::lock_guard<std::mutex> lock(ctx->mutex);
            cache = ctx->cache;
        }
        if (!req.valid || !cache) {
            complete(state_, QImage());
            return;
        }
        // Pure memory-cache fast path: ETag is cached alongside the image so
        // memory hits never touch the disk.
        if (auto mem = cache->lookupMemoryEntry(req.pcId, req.appId, req.variant, requestedSize);
            mem.has_value() && (req.expectedEtag.isEmpty() || mem->etag == req.expectedEtag)) {
            complete(state_, std::move(mem->image));
            return;
        }
        startDiskAndNetworkLookup(std::move(ctx), state_, std::move(req), requestedSize);
    }

    ~AppArtworkResponse() override {
        const std::lock_guard<std::mutex> lock(state_->mutex);
        state_->owner = nullptr;
        state_->staleFallback = QImage();
    }

    QQuickTextureFactory* textureFactory() const override {
        QImage img;
        {
            const std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->cancelled) { return nullptr; }
            img = state_->image;
        }
        if (img.isNull()) { return nullptr; }
        return QQuickTextureFactory::textureFactoryForImage(img);
    }

    // Qt QQuickImageResponse contract: even when cancelled, finished() MUST be
    // emitted exactly once on the response's owning thread so QQuickPixmapReader
    // can reclaim the response and never hang shutdown.
    void cancel() override {
        {
            const std::lock_guard<std::mutex> lock(state_->mutex);
            state_->cancelled = true;
        }
        complete(state_, QImage());
    }

  private:
    void emitFinishedSignal() { emit finished(); }

    static bool isCancelledOrDone(const std::shared_ptr<SharedState>& state) {
        const std::lock_guard<std::mutex> lock(state->mutex);
        return state->cancelled || state->finishedEmitted || state->owner == nullptr;
    }

    static void complete(const std::shared_ptr<SharedState>& state, QImage img) {
        const std::lock_guard<std::mutex> lock(state->mutex);
        if (state->finishedEmitted) { return; }
        state->finishedEmitted = true;
        state->image = state->cancelled ? QImage() : std::move(img);
        state->staleFallback = QImage();
        AppArtworkResponse* const target = state->owner;
        if (target == nullptr) { return; }
        // Queue while holding state->mutex so ~AppArtworkResponse cannot destroy
        // `target` before QMetaObject::invokeMethod finishes posting the event.
        QMetaObject::invokeMethod(
            target,
            [state]() {
                AppArtworkResponse* live = nullptr;
                {
                    const std::lock_guard<std::mutex> innerLock(state->mutex);
                    live = state->owner;
                }
                if (live != nullptr) { live->emitFinishedSignal(); }
            },
            Qt::QueuedConnection);
    }

    static void completeWithFallback(const std::shared_ptr<SharedState>& state) {
        QImage fallback;
        {
            const std::lock_guard<std::mutex> lock(state->mutex);
            if (state->finishedEmitted) { return; }
            fallback = std::move(state->staleFallback);
            state->staleFallback = QImage();
        }
        complete(state, std::move(fallback));
    }

    static void startDiskAndNetworkLookup(std::shared_ptr<AppArtworkProviderContext> ctx,
                                          std::shared_ptr<SharedState> state, ParsedArtRequest req,
                                          const QSize& size) {
        QThreadPool::globalInstance()->start(
            [ctx = std::move(ctx), state = std::move(state), req = std::move(req), size]() mutable {
                if (isCancelledOrDone(state)) { return; }
                std::shared_ptr<source::library::AppArtworkCache> cache;
                {
                    const std::lock_guard<std::mutex> lock(ctx->mutex);
                    cache = ctx->cache;
                }
                if (!cache) {
                    complete(state, QImage());
                    return;
                }
                auto disk = cache->lookupDisk(req.pcId, req.appId, req.variant, size);
                if (disk.has_value() &&
                    (req.expectedEtag.isEmpty() || disk->etag == req.expectedEtag)) {
                    complete(state, std::move(disk->image));
                    return;
                }
                const QString cachedEtag = disk.has_value() ? disk->etag : QString();
                if (disk.has_value()) {
                    const std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->cancelled || state->finishedEmitted) { return; }
                    state->staleFallback = std::move(disk->image);
                }
                if (isCancelledOrDone(state)) { return; }

                // Enqueue authenticated HTTP/mTLS fetch onto AppModel's main GUI
                // thread through the bounded 4-slot LIFO queue.
                bool queued = false;
                {
                    const std::lock_guard<std::mutex> lock(ctx->mutex);
                    if (ctx->model != nullptr) {
                        queued = QMetaObject::invokeMethod(
                            ctx->model,
                            [ctx, state, req = std::move(req), size, cachedEtag]() mutable {
                                enqueueLifoFetchOnMainThread(std::move(ctx), std::move(state),
                                                             std::move(req), size, cachedEtag);
                            },
                            Qt::QueuedConnection);
                    }
                }
                if (!queued) { completeWithFallback(state); }
            });
    }

    static void pumpLifoQueueOnMainThread(const std::shared_ptr<AppArtworkProviderContext>& ctx) {
        if (!ctx) { return; }
        while (ctx->inFlightFetches < AppArtworkProviderContext::kMaxConcurrentFetches &&
               !ctx->lifoQueue.empty()) {
            // LIFO: pop newest (most recently visible) tile first.
            auto pending = std::move(ctx->lifoQueue.back());
            ctx->lifoQueue.pop_back();
            if (pending.run) { pending.run(); }
        }
    }

    static void enqueueLifoFetchOnMainThread(std::shared_ptr<AppArtworkProviderContext> ctx,
                                             std::shared_ptr<SharedState> state,
                                             ParsedArtRequest req, const QSize& size,
                                             const QString& cachedEtag) {
        if (isCancelledOrDone(state)) { return; }
        if (!ctx) {
            completeWithFallback(state);
            return;
        }
        AppArtworkProviderContext::PendingFetch pending;
        pending.cancel = [state]() { completeWithFallback(state); };
        pending.run = [ctx, state = std::move(state), req = std::move(req), size,
                       cachedEtag]() mutable {
            fetchFromHostOnMainThread(std::move(ctx), std::move(state), std::move(req), size,
                                      cachedEtag);
        };
        ctx->lifoQueue.push_back(std::move(pending));
        // Cap queued backlog so rapid scrolling across 500+ games completes evicted
        // off-screen responses with fallback instead of leaking QQuickImageResponse.
        constexpr std::size_t kMaxQueuedFetches = 64U;
        while (ctx->lifoQueue.size() > kMaxQueuedFetches) {
            auto evicted = std::move(ctx->lifoQueue.front());
            ctx->lifoQueue.pop_front();
            if (evicted.cancel) { evicted.cancel(); }
        }
        pumpLifoQueueOnMainThread(ctx);
    }

    static void fetchFromHostOnMainThread(std::shared_ptr<AppArtworkProviderContext> ctx,
                                          std::shared_ptr<SharedState> state, ParsedArtRequest req,
                                          const QSize& size, const QString& cachedEtag) {
        if (isCancelledOrDone(state)) { return; }
        dish::AppModel* model = nullptr;
        {
            const std::lock_guard<std::mutex> lock(ctx->mutex);
            model = ctx->model;
        }
        if (model == nullptr) {
            completeWithFallback(state);
            return;
        }

        const auto releaseSlot = [ctx]() {
            if (!ctx) { return; }
            if (ctx->inFlightFetches > 0) { --ctx->inFlightFetches; }
            pumpLifoQueueOnMainThread(ctx);
        };

        const bool isMoonlight = req.pcId.startsWith(QLatin1String("ml:"));
        if (isMoonlight) {
            if (model->moonlight() == nullptr || req.variant != QLatin1String("cover")) {
                completeWithFallback(state);
                return;
            }
            const QString pcId = req.pcId;
            const QString appId = req.appId;
            ++ctx->inFlightFetches;
            model->moonlight()->fetchAppArtwork(
                pcId, appId,
                [ctx = std::move(ctx), state = std::move(state), req = std::move(req), size,
                 releaseSlot](const QByteArray& bytes, bool ok) mutable {
                    releaseSlot();
                    if (isCancelledOrDone(state)) { return; }
                    if (!ok || bytes.isEmpty()) {
                        completeWithFallback(state);
                        return;
                    }
                    decodeAndStoreOnPool(std::move(ctx), std::move(state), std::move(req), size,
                                         bytes, QString(), QString(), QString());
                });
            return;
        }

        if (model->wifi() == nullptr) {
            completeWithFallback(state);
            return;
        }
        const QString pcId = req.pcId;
        const QString appId = req.appId;
        const QString variant = req.variant;
        ++ctx->inFlightFetches;
        const bool sent = model->wifi()->fetchScreenAppArtWithMeta(
            pcId, appId, variant, cachedEtag,
            [ctx = std::move(ctx), state, req = std::move(req), size,
             releaseSlot](int status, bool timedOut, const QByteArray& bytes, const QString& etag,
                          const QString& artVariant, const QString& artAspect) mutable {
                releaseSlot();
                if (isCancelledOrDone(state)) { return; }
                if (status == 304 || timedOut || status != 200 || bytes.isEmpty()) {
                    completeWithFallback(state);
                    return;
                }
                decodeAndStoreOnPool(std::move(ctx), std::move(state), std::move(req), size, bytes,
                                     etag, artVariant, artAspect);
            });
        if (!sent) {
            releaseSlot();
            completeWithFallback(state);
        }
    }

    static void decodeAndStoreOnPool(std::shared_ptr<AppArtworkProviderContext> ctx,
                                     std::shared_ptr<SharedState> state, ParsedArtRequest req,
                                     const QSize& size, QByteArray rawBytes, QString etag,
                                     QString resolvedVariant, QString resolvedAspect) {
        QThreadPool::globalInstance()->start(
            [ctx = std::move(ctx), state = std::move(state), req = std::move(req), size,
             rawBytes = std::move(rawBytes), etag = std::move(etag),
             resolvedVariant = std::move(resolvedVariant),
             resolvedAspect = std::move(resolvedAspect)]() mutable {
                if (isCancelledOrDone(state)) { return; }
                std::shared_ptr<source::library::AppArtworkCache> cache;
                {
                    const std::lock_guard<std::mutex> lock(ctx->mutex);
                    cache = ctx->cache;
                }
                if (!cache) {
                    completeWithFallback(state);
                    return;
                }
                const QString effectiveEtag = etag.isEmpty() ? req.expectedEtag : etag;
                if (auto stored = cache->storeImageBytes(req.pcId, req.appId, req.variant, rawBytes,
                                                         effectiveEtag, size, resolvedVariant,
                                                         resolvedAspect);
                    stored.has_value()) {
                    complete(state, std::move(*stored));
                    return;
                }
                completeWithFallback(state);
            });
    }

    std::shared_ptr<SharedState> state_;
};

} // namespace

AppArtworkImageProvider::AppArtworkImageProvider(
    dish::AppModel* model, std::shared_ptr<source::library::AppArtworkCache> cache)
    : ctx_(std::make_shared<AppArtworkProviderContext>(model, std::move(cache))) {
    if (model != nullptr) {
        const std::weak_ptr<AppArtworkProviderContext> weakCtx(ctx_);
        modelDestroyedConn_ = QObject::connect(
            model, &QObject::destroyed, model,
            [weakCtx]() {
                if (const auto locked = weakCtx.lock()) {
                    const std::lock_guard<std::mutex> lock(locked->mutex);
                    locked->model = nullptr;
                }
            },
            Qt::DirectConnection);
    }
}

AppArtworkImageProvider::~AppArtworkImageProvider() {
    QObject::disconnect(modelDestroyedConn_);
    if (ctx_) {
        const std::lock_guard<std::mutex> lock(ctx_->mutex);
        ctx_->model = nullptr;
    }
}

QQuickImageResponse* AppArtworkImageProvider::requestImageResponse(const QString& id,
                                                                   const QSize& requestedSize) {
    return new AppArtworkResponse(ctx_, parseArtId(id), requestedSize);
}

} // namespace dish::qml
