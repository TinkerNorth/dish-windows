// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/UpdateViewModel.h"

#include "update/UpdateCoordinator.h"

#include <QGuiApplication>
#include <QLocale>
#include <QWindow>

#include <utility>

namespace dish::qml {

namespace {

QString updatePhaseToken(reducer::UpdatePhase phase) {
    switch (phase) {
    case reducer::UpdatePhase::Disabled:
        return QStringLiteral("disabled");
    case reducer::UpdatePhase::Idle:
        return QStringLiteral("idle");
    case reducer::UpdatePhase::Checking:
        return QStringLiteral("checking");
    case reducer::UpdatePhase::UpToDate:
        return QStringLiteral("upToDate");
    case reducer::UpdatePhase::Available:
        return QStringLiteral("available");
    case reducer::UpdatePhase::Downloading:
        return QStringLiteral("downloading");
    case reducer::UpdatePhase::Verifying:
        return QStringLiteral("verifying");
    case reducer::UpdatePhase::Ready:
        return QStringLiteral("ready");
    case reducer::UpdatePhase::Failed:
        return QStringLiteral("failed");
    }
    return {};
}

QString updateErrorTokenFor(reducer::UpdateError error) {
    switch (error) {
    case reducer::UpdateError::None:
        return {};
    case reducer::UpdateError::Offline:
        return QStringLiteral("offline");
    case reducer::UpdateError::Http:
        return QStringLiteral("http");
    case reducer::UpdateError::ManifestInvalid:
        return QStringLiteral("manifestInvalid");
    case reducer::UpdateError::Corrupt:
        return QStringLiteral("corrupt");
    case reducer::UpdateError::DiskFull:
        return QStringLiteral("diskFull");
    case reducer::UpdateError::Io:
        return QStringLiteral("io");
    case reducer::UpdateError::Stalled:
        return QStringLiteral("stalled");
    case reducer::UpdateError::ApplyFailed:
        return QStringLiteral("applyFailed");
    }
    return {};
}

QString updateNoticeToken(reducer::UpdateNotice notice) {
    switch (notice) {
    case reducer::UpdateNotice::Ready:
        return QStringLiteral("ready");
    case reducer::UpdateNotice::Available:
        return QStringLiteral("available");
    case reducer::UpdateNotice::Unsupported:
        return QStringLiteral("unsupported");
    case reducer::UpdateNotice::Updated:
        return QStringLiteral("updated");
    }
    return {};
}

constexpr const char* kReleasesPageUrl =
    "https://github.com/TinkerNorth/dish-windows/releases/latest";

} // namespace

UpdateViewModel::UpdateViewModel(UpdateViewModelPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)) {
    if (ports_.updates != nullptr) {
        updateSub_ = ports_.updates->status().subscribe(
            [this](const reducer::UpdateStatus& status) {
                const bool prefsMoved = status.checksEnabled != update_.checksEnabled ||
                                        status.autoDownload != update_.autoDownload;
                update_ = status;
                emit updateChanged();
                if (prefsMoved) { emit updatePrefsChanged(); }
            },
            true);
        QObject::connect(ports_.updates, &update::UpdateCoordinator::notice, this,
                         [this](reducer::UpdateNotice notice, const QString& version) {
                             emit updateNotice(updateNoticeToken(notice), version);
                         });
    }
    if (ports_.prefs != nullptr) {
        updatePrefsSub_ = ports_.prefs->state().subscribe(
            [this](const source::UpdatePreferences&) { emit updatePrefsChanged(); }, false);
    }
}

UpdateViewModel::~UpdateViewModel() {
    updateSub_ = {};
    updatePrefsSub_ = {};
}

QString UpdateViewModel::updatePhase() const { return updatePhaseToken(update_.phase); }

QString UpdateViewModel::updateVersion() const {
    return QString::fromStdString(update_.availableVersion);
}

double UpdateViewModel::updateProgress() const {
    switch (update_.phase) {
    case reducer::UpdatePhase::Downloading:
        if (update_.totalBytes == 0) { return -1.0; }
        return static_cast<double>(update_.receivedBytes) / static_cast<double>(update_.totalBytes);
    case reducer::UpdatePhase::Verifying:
        return -1.0;
    case reducer::UpdatePhase::Ready:
        return 1.0;
    default:
        return 0.0;
    }
}

QString UpdateViewModel::updateReceivedText() const {
    return QLocale().formattedDataSize(static_cast<qint64>(update_.receivedBytes));
}

QString UpdateViewModel::updateTotalText() const {
    return QLocale().formattedDataSize(static_cast<qint64>(update_.totalBytes));
}

QString UpdateViewModel::updateErrorToken() const {
    if (update_.phase != reducer::UpdatePhase::Failed) { return {}; }
    return updateErrorTokenFor(update_.error);
}

QString UpdateViewModel::updateNotesUrl() const { return QString::fromStdString(update_.notesUrl); }

QDateTime UpdateViewModel::updateLastCheck() const {
    return ports_.updates != nullptr ? ports_.updates->lastCheck() : QDateTime();
}

QString UpdateViewModel::updatedFromVersion() const {
    return ports_.updates != nullptr ? ports_.updates->updatedFromVersion() : QString();
}

void UpdateViewModel::setUpdateChecksEnabled(bool enabled) {
    if (ports_.prefs != nullptr) { ports_.prefs->setChecksEnabled(enabled); }
}

void UpdateViewModel::setUpdateAutoDownload(bool enabled) {
    if (ports_.prefs != nullptr) { ports_.prefs->setAutoDownload(enabled); }
}

void UpdateViewModel::checkForUpdatesNow() {
    if (ports_.updates != nullptr) { ports_.updates->checkNow(); }
}

void UpdateViewModel::downloadUpdateNow() {
    if (ports_.updates != nullptr) { ports_.updates->downloadNow(); }
}

void UpdateViewModel::restartToApplyUpdate() {
    if (ports_.updates != nullptr) { ports_.updates->armPendingRestart(); }
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow* window : windows) {
        if (window != nullptr && window->isVisible()) {
            window->close();
            return;
        }
    }
}

void UpdateViewModel::skipUpdate() {
    if (ports_.updates != nullptr) { ports_.updates->skipAvailableVersion(); }
}

void UpdateViewModel::openReleaseNotes() {
    const QString url = update_.notesUrl.empty() ? QString::fromLatin1(kReleasesPageUrl)
                                                 : QString::fromStdString(update_.notesUrl);
    if (ports_.openExternalUrl) { ports_.openExternalUrl(url); }
}

void UpdateViewModel::acknowledgeUpdated() {
    if (ports_.updates != nullptr) { ports_.updates->acknowledgeUpdated(); }
    emit updateChanged();
}

} // namespace dish::qml
