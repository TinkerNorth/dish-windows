// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Single-instance mutex and QLocalServer/QLocalSocket IPC activation tests.
// Every test uses a unique per-test mutex/server name so parallel test runs
// never collide with a real Dish instance.

#include "InstalledCatalog.h"
#include "source/system/SingleInstanceGuard.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QObject>
#include <QString>
#include <QUuid>

#include <atomic>
#include <thread>
#include <vector>

using dish::source::SingleInstanceGuard;

TEST_CASE("single instance guard: activation payload framing strips newlines and round-trips",
          "[singleinstance]") {
    const QByteArray encoded =
        SingleInstanceGuard::encodeActivationPayload(QStringLiteral("dish://pc/abc\r\n"));
    CHECK(encoded == QByteArray("ACTIVATE:dish://pc/abc\n"));

    QString decoded;
    REQUIRE(SingleInstanceGuard::decodeActivationPayload(encoded, decoded));
    CHECK(decoded == QStringLiteral("dish://pc/abc"));

    QString empty;
    REQUIRE(SingleInstanceGuard::decodeActivationPayload(QByteArray("ACTIVATE:\n"), empty));
    CHECK(empty.isEmpty());

    QString junk;
    CHECK_FALSE(SingleInstanceGuard::decodeActivationPayload(QByteArray("OTHER:abc\n"), junk));
}

TEST_CASE("single instance guard: primary acquires mutex, secondary forwards deep link over IPC",
          "[singleinstance][windows]") {
    dish::test::ensureApp();

    const QString tag = QUuid::createUuid().toString(QUuid::Id128);
    const QString mutexName = QStringLiteral("Local\\DishTest.SingleInstance.") + tag;
    const QString serverName = QStringLiteral("DishTest.SingleInstance.") + tag;

    SingleInstanceGuard primary(mutexName, serverName);
    REQUIRE(primary.tryAcquirePrimary());
    CHECK(primary.isPrimary());

    std::vector<QString> received;
    QObject::connect(&primary, &SingleInstanceGuard::activationRequested,
                     [&received](const QString& uri) { received.push_back(uri); });

    SingleInstanceGuard secondary(mutexName, serverName);
    CHECK_FALSE(secondary.tryAcquirePrimary());
    CHECK_FALSE(secondary.isPrimary());

    std::atomic<bool> forwarded{false};
    std::atomic<bool> done{false};
    std::thread sender([&] {
        forwarded.store(secondary.forwardToPrimary(QStringLiteral("dish://settings")));
        done.store(true);
    });

    QElapsedTimer timer;
    timer.start();
    while ((!done.load() || received.empty()) && timer.elapsed() < 3000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    sender.join();

    REQUIRE(forwarded.load());
    REQUIRE(received.size() == 1U);
    CHECK(received[0] == QStringLiteral("dish://settings"));
}
