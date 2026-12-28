// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Non-blocking QQuickAsyncImageProvider for `image://app-art/<pcId>/<variant>/<appId>?etag=...`
// backed by AppArtworkCache (bounded memory + %LOCALAPPDATA%\Dish\cache\art\ ETag disk cache)
// and authenticated Satellite / Moonlight artwork endpoints. Zero GUI-thread or
// render-thread blocking.

#pragma once

#include "source/library/AppArtworkCache.h"

#include <QMetaObject>
#include <QQuickAsyncImageProvider>

#include <memory>

namespace dish {
class AppModel;
}

namespace dish::qml {

struct AppArtworkProviderContext;

class AppArtworkImageProvider final : public QQuickAsyncImageProvider {
  public:
    AppArtworkImageProvider(dish::AppModel* model,
                            std::shared_ptr<source::library::AppArtworkCache> cache);
    ~AppArtworkImageProvider() override;

    QQuickImageResponse* requestImageResponse(const QString& id,
                                              const QSize& requestedSize) override;

  private:
    std::shared_ptr<AppArtworkProviderContext> ctx_;
    QMetaObject::Connection modelDestroyedConn_;
};

} // namespace dish::qml
