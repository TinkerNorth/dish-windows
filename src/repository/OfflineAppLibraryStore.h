// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QtCore-only offline library metadata persistence seam so composer/AppLibraryCoordinator
// never includes source/library/AppArtworkCache.h (<QImage> / Qt6::Gui).

#pragma once

#include "Models/Models.h"

#include <QList>
#include <QString>

namespace dish::repository {

class IOfflineAppLibraryStore {
  public:
    virtual ~IOfflineAppLibraryStore() = default;

    virtual void saveLibraryMetadata(const QString& pcId,
                                     const QList<models::ScreenAppDto>& apps) = 0;
    virtual QList<models::ScreenAppDto> loadLibraryMetadata(const QString& pcId) const = 0;
    virtual void purgeConnection(const QString& pcId) = 0;
};

} // namespace dish::repository
