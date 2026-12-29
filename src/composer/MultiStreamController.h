// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bridges MultiStreamSessionReducer and ScreenSessionCoordinator v8 control
// plane: multi-stream snapshot projection, privacy-safe viewer discovery,
// offline Native Dish TV filtering, and unified Play/Join entry routing.

#pragma once

#include "core/reducer/MultiStreamSessionReducer.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace dish::source::screen {
class ScreenSessionCoordinator;
} // namespace dish::source::screen

namespace dish::composer {

class MultiStreamController : public QObject {
    Q_OBJECT

  public:
    explicit MultiStreamController(source::screen::ScreenSessionCoordinator* coordinator,
                                   QObject* parent = nullptr);

    QVariantMap multiStreamInfoFor(const QString& pcId, bool isMoonlightHost) const;
    QVariantList dedupedCastTargetsFor(const QString& pcId, bool isMoonlightHost) const;
    dish::reducer::MultiStreamPcState buildReducerState(const QString& pcId, bool isMoonlightHost,
                                                        bool localPlayOpen) const;
    dish::reducer::MultiStreamCtaProjection deriveCtaFor(const QString& pcId, bool isMoonlightHost,
                                                         bool localPlayOpen) const;

    void refreshDisplays(const QString& pcId);
    void refreshRoster(const QString& pcId);
    void joinSharedStream(const QString& pcId, const QString& displayId,
                          const QString& targetStreamId);
    void startVirtualDisplayStream(const QString& pcId, const QString& appId);
    void startPhysicalDisplayStream(const QString& pcId, const QString& displayId,
                                    const QString& appId);
    void takeoverStreamAdmin(const QString& pcId, const QString& appId);
    void leaveOwnStream(const QString& pcId);
    void setViewerInputPolicy(const QString& pcId, const QString& streamId,
                              const QString& inputPolicy);
    void setRosterPanicMute(const QString& pcId, bool paused);
    void removeViewerFromStream(const QString& pcId, const QString& streamId);
    void setAudioRoute(const QString& pcId, const QString& v8Route,
                       const QString& audioSource = QString());

  private:
    source::screen::ScreenSessionCoordinator* coordinator_ = nullptr;
};

} // namespace dish::composer
