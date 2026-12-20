// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Single-instance activation and dish:// deep-link forwarder (N-12).
// Primary acquires the session-local Win32 mutex and listens on a QLocalServer;
// a secondary instance connects, grants AllowSetForegroundWindow to the primary
// PID, forwards its optional dish:// URI, and exits cleanly.

#pragma once

#include <QObject>
#include <QString>

#include <memory>

class QLocalServer;

namespace dish::source {

class SingleInstanceGuard final : public QObject {
    Q_OBJECT
  public:
    static constexpr const char* kDefaultMutexName = "Local\\TinkerNorth.Dish.SingleInstance";
    static constexpr const char* kDefaultServerName = "TinkerNorth.Dish.SingleInstance";

    explicit SingleInstanceGuard(QString mutexName = QString::fromLatin1(kDefaultMutexName),
                                 QString serverName = QString::fromLatin1(kDefaultServerName),
                                 QObject* parent = nullptr);
    ~SingleInstanceGuard() override;

    SingleInstanceGuard(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard(SingleInstanceGuard&&) = delete;
    SingleInstanceGuard& operator=(SingleInstanceGuard&&) = delete;

    // Acquires the named mutex and starts the activation IPC listener. Returns
    // true if this process is the primary instance, false if another instance
    // already holds the mutex.
    bool tryAcquirePrimary();

    // Connects to the primary instance's local server, grants foreground focus
    // permission via AllowSetForegroundWindow, and delivers an optional deep
    // link (empty string activates/restores the existing window).
    bool forwardToPrimary(const QString& deepLink, int timeoutMs = 1500) const;

    bool isPrimary() const { return primary_; }

    // Pure framing helpers, exposed for unit tests.
    static QByteArray encodeActivationPayload(const QString& deepLink);
    static bool decodeActivationPayload(const QByteArray& line, QString& deepLinkOut);

  signals:
    void activationRequested(const QString& deepLink);

  private:
    void handleIncomingConnection();
    void releasePrimary();

    QString mutexName_;
    QString serverName_;
    void* mutexHandle_ = nullptr;
    std::unique_ptr<QLocalServer> server_;
    bool primary_ = false;
};

} // namespace dish::source
