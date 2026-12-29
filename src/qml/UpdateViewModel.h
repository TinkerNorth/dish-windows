// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.updates`) for the auto-updater surface. Lives in
// dish_app_qml (no QtQml dependency); ForeignTypes.h exposes it to QML.

#pragma once

#include "architecture/Observable.h"
#include "core/reducer/UpdateMachine.h"
#include "source/store/UpdatePreferenceStore.h"

#include <QDateTime>
#include <QObject>
#include <QString>

#include <functional>

namespace dish::update {
class UpdateCoordinator;
} // namespace dish::update

namespace dish::qml {

struct UpdateViewModelPorts {
    update::UpdateCoordinator* updates = nullptr;
    source::UpdatePreferenceStore* prefs = nullptr;
    std::function<void(const QString&)> openExternalUrl;
};

class UpdateViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString updatePhase READ updatePhase NOTIFY updateChanged)
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(double updateProgress READ updateProgress NOTIFY updateChanged)
    Q_PROPERTY(QString updateReceivedText READ updateReceivedText NOTIFY updateChanged)
    Q_PROPERTY(QString updateTotalText READ updateTotalText NOTIFY updateChanged)
    Q_PROPERTY(QString updateErrorToken READ updateErrorToken NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotesUrl READ updateNotesUrl NOTIFY updateChanged)
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY updateChanged)
    Q_PROPERTY(bool updatePortable READ updatePortable NOTIFY updateChanged)
    Q_PROPERTY(bool updateMeteredDeferred READ updateMeteredDeferred NOTIFY updateChanged)
    Q_PROPERTY(QDateTime updateLastCheck READ updateLastCheck NOTIFY updateChanged)
    Q_PROPERTY(QString updatedFromVersion READ updatedFromVersion NOTIFY updateChanged)
    Q_PROPERTY(bool updateChecksEnabled READ updateChecksEnabled WRITE setUpdateChecksEnabled NOTIFY
                   updatePrefsChanged)
    Q_PROPERTY(bool updateAutoDownload READ updateAutoDownload WRITE setUpdateAutoDownload NOTIFY
                   updatePrefsChanged)

  public:
    explicit UpdateViewModel(UpdateViewModelPorts ports, QObject* parent = nullptr);
    ~UpdateViewModel() override;

    QString updatePhase() const;
    QString updateVersion() const;
    double updateProgress() const;
    QString updateReceivedText() const;
    QString updateTotalText() const;
    QString updateErrorToken() const;
    QString updateNotesUrl() const;
    bool updateRequired() const { return update_.required; }
    bool updatePortable() const { return update_.portable; }
    bool updateMeteredDeferred() const { return update_.meteredDeferred; }
    QDateTime updateLastCheck() const;
    QString updatedFromVersion() const;
    bool updateChecksEnabled() const { return update_.checksEnabled; }
    Q_INVOKABLE void setUpdateChecksEnabled(bool enabled);
    bool updateAutoDownload() const { return update_.autoDownload; }
    Q_INVOKABLE void setUpdateAutoDownload(bool enabled);

    Q_INVOKABLE void checkForUpdatesNow();
    Q_INVOKABLE void downloadUpdateNow();
    Q_INVOKABLE void restartToApplyUpdate();
    Q_INVOKABLE void skipUpdate();
    Q_INVOKABLE void openReleaseNotes();
    Q_INVOKABLE void acknowledgeUpdated();

  signals:
    void updateChanged();
    void updatePrefsChanged();
    void updateNotice(const QString& token, const QString& version);

  private:
    UpdateViewModelPorts ports_;
    reducer::UpdateStatus update_{};
    arch::Observable<reducer::UpdateStatus>::Subscription updateSub_;
    arch::Observable<source::UpdatePreferences>::Subscription updatePrefsSub_;
};

} // namespace dish::qml
