// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/SingleInstanceGuard.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QElapsedTimer>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLoggingCategory>
#include <QThread>

#include <string>
#include <utility>

// Pulls windows.h, so it stays last: no Win32 macro may reach the Qt headers.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishSingleInstance, "dish.singleinstance")

constexpr qint64 kMaxIpcLineBytes = 4096;
constexpr QByteArrayView kPidPrefix{"PID:"};
constexpr QByteArrayView kActivatePrefix{"ACTIVATE:"};

QString sanitizeLine(const QString& input) {
    QString clean = input;
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    return clean.trimmed();
}

} // namespace

SingleInstanceGuard::SingleInstanceGuard(QString mutexName, QString serverName, QObject* parent)
    : QObject(parent), mutexName_(std::move(mutexName)), serverName_(std::move(serverName)) {}

SingleInstanceGuard::~SingleInstanceGuard() { releasePrimary(); }

QByteArray SingleInstanceGuard::encodeActivationPayload(const QString& deepLink) {
    QByteArray out(kActivatePrefix.data(), kActivatePrefix.size());
    out.append(sanitizeLine(deepLink).toUtf8());
    out.append('\n');
    return out;
}

bool SingleInstanceGuard::decodeActivationPayload(const QByteArray& line, QString& deepLinkOut) {
    QByteArray trimmed = line;
    while (!trimmed.isEmpty() && (trimmed.endsWith('\n') || trimmed.endsWith('\r'))) {
        trimmed.chop(1);
    }
    if (!trimmed.startsWith(kActivatePrefix)) { return false; }
    deepLinkOut = QString::fromUtf8(trimmed.mid(kActivatePrefix.size())).trimmed();
    return true;
}

bool SingleInstanceGuard::tryAcquirePrimary() {
    if (primary_) { return true; }

    const std::wstring wMutex = mutexName_.toStdWString();
    HANDLE handle = ::CreateMutexW(nullptr, FALSE, wMutex.c_str());
    if (handle == nullptr) {
        qCWarning(lcDishSingleInstance) << "CreateMutexW failed:" << ::GetLastError();
        return false;
    }
    if (::GetLastError() == ERROR_ALREADY_EXISTS) {
        ::CloseHandle(handle);
        return false;
    }

    auto server = std::make_unique<QLocalServer>();
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server->listen(serverName_)) {
        QLocalServer::removeServer(serverName_);
        if (!server->listen(serverName_)) {
            qCWarning(lcDishSingleInstance)
                << "QLocalServer::listen failed:" << server->errorString();
            ::CloseHandle(handle);
            return false;
        }
    }

    mutexHandle_ = handle;
    server_ = std::move(server);
    primary_ = true;
    QObject::connect(server_.get(), &QLocalServer::newConnection, this,
                     &SingleInstanceGuard::handleIncomingConnection);
    return true;
}

bool SingleInstanceGuard::forwardToPrimary(const QString& deepLink, int timeoutMs) const {
    const int budgetMs = timeoutMs > 0 ? timeoutMs : 1500;
    QElapsedTimer timer;
    timer.start();

    QLocalSocket socket;
    while (socket.state() != QLocalSocket::ConnectedState) {
        const qint64 remaining = static_cast<qint64>(budgetMs) - timer.elapsed();
        if (remaining <= 0) { return false; }
        socket.connectToServer(serverName_, QIODevice::ReadWrite);
        const int sliceMs = static_cast<int>(remaining < 250 ? remaining : 250);
        if (socket.waitForConnected(sliceMs)) { break; }
        if (timer.elapsed() >= budgetMs) { return false; }
        QThread::msleep(40);
    }

    // Receive the primary PID first so Windows lets the primary raise itself
    // above the caller's window stack.
    const qint64 greetBudget = static_cast<qint64>(budgetMs) - timer.elapsed();
    const int greetWaitMs = static_cast<int>(greetBudget < 500 ? greetBudget : 500);
    if (greetWaitMs > 0 && (socket.canReadLine() || socket.waitForReadyRead(greetWaitMs))) {
        QByteArray greet = socket.readLine(kMaxIpcLineBytes);
        while (!greet.isEmpty() && (greet.endsWith('\n') || greet.endsWith('\r'))) {
            greet.chop(1);
        }
        if (greet.startsWith(kPidPrefix)) {
            bool ok = false;
            const qulonglong pid = greet.mid(kPidPrefix.size()).toULongLong(&ok);
            if (ok && pid > 0ULL) { ::AllowSetForegroundWindow(static_cast<DWORD>(pid)); }
        }
    }

    const QByteArray payload = encodeActivationPayload(deepLink);
    if (socket.write(payload) != payload.size()) { return false; }
    socket.flush();
    while (socket.bytesToWrite() > 0) {
        const qint64 writeBudget = static_cast<qint64>(budgetMs) - timer.elapsed();
        if (writeBudget <= 0) { break; }
        const int sliceMs = static_cast<int>(writeBudget < 250 ? writeBudget : 250);
        if (!socket.waitForBytesWritten(sliceMs)) { break; }
    }
    const bool written = socket.bytesToWrite() == 0;
    socket.disconnectFromServer();
    return written;
}

void SingleInstanceGuard::handleIncomingConnection() {
    if (server_ == nullptr) { return; }
    while (server_->hasPendingConnections()) {
        QLocalSocket* client = server_->nextPendingConnection();
        if (client == nullptr) { continue; }

        const QByteArray greeting =
            QByteArray(kPidPrefix.data(), kPidPrefix.size()) +
            QByteArray::number(static_cast<qulonglong>(::GetCurrentProcessId())) + "\n";
        client->write(greeting);
        client->flush();

        QObject::connect(client, &QLocalSocket::readyRead, this, [this, client] {
            while (client->canReadLine()) {
                const QByteArray line = client->readLine(kMaxIpcLineBytes);
                QString deepLink;
                if (decodeActivationPayload(line, deepLink)) { emit activationRequested(deepLink); }
            }
            if (client->bytesAvailable() > kMaxIpcLineBytes) { client->disconnectFromServer(); }
        });
        QObject::connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
    }
}

void SingleInstanceGuard::releasePrimary() {
    primary_ = false;
    if (server_ != nullptr) {
        server_->close();
        server_.reset();
    }
    if (mutexHandle_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(mutexHandle_));
        mutexHandle_ = nullptr;
    }
}

} // namespace dish::source
