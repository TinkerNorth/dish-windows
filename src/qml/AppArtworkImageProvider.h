// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Non-blocking QQuickAsyncImageProvider for `image://app-art/<pcId>/<variant>/<appId>?etag=...`
// backed by AppArtworkCache (bounded memory + %LOCALAPPDATA%\Dish\cache\art\ ETag disk cache)
// and authenticated Satellite / Moonlight artwork endpoints. Zero GUI-thread or
// render-thread blocking.

#pragma once

#include "source/library/AppArtworkCache.h"

#include <QPointer>
#include <QQuickAsyncImageProvider>

#include <memory>

namespace dish {
class AppModel;
}

namespace dish::qml {

class AppArtworkImageProvider final : public QQuickAsyncImageProvider {
  public:
    AppArtworkImageProvider(dish::AppModel* model,
                            std::shared_ptr<source::library::AppArtworkCache> cache);

    QQuickImageResponse* requestImageResponse(const QString& id,
                                              const QSize& requestedSize) override;

  private:
    QPointer<dish::AppModel> model_;
    std::shared_ptr<source::library::AppArtworkCache> cache_;
};

} // namespace dish::qml
