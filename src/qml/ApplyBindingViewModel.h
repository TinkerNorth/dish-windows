// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.apply`) over composer::ApplyBindingCoordinator. Lives
// in dish_app_qml (no QtQml dependency); ForeignTypes.h exposes it to QML.

#pragma once

#include <QObject>
#include <QString>

namespace dish::composer {
class ApplyBindingCoordinator;
} // namespace dish::composer

namespace dish::qml {

class ApplyBindingViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool applyInFlight READ applyInFlight NOTIFY applyChanged)
    Q_PROPERTY(QString applyConnectionState READ applyConnectionState NOTIFY applyChanged)
    Q_PROPERTY(QString applyDestinationState READ applyDestinationState NOTIFY applyChanged)
    Q_PROPERTY(int applyElapsedMs READ applyElapsedMs NOTIFY applyChanged)
    Q_PROPERTY(bool applyCancellable READ applyCancellable NOTIFY applyChanged)

  public:
    explicit ApplyBindingViewModel(composer::ApplyBindingCoordinator* coordinator,
                                   QObject* parent = nullptr);
    ~ApplyBindingViewModel() override = default;

    bool applyInFlight() const;
    QString applyConnectionState() const;
    QString applyDestinationState() const;
    int applyElapsedMs() const;
    bool applyCancellable() const;

    Q_INVOKABLE void applyBinding(const QString& slotId, const QString& connectionId, int type,
                                  const QString& desiredPath, bool motionOn, bool rumbleOn,
                                  int touchpadMode, bool micOn, bool speakerOn);
    Q_INVOKABLE void cancelApply();

  signals:
    void applyChanged();
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);

  private:
    composer::ApplyBindingCoordinator* coordinator_ = nullptr;
};

} // namespace dish::qml
