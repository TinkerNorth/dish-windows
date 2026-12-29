// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The SatelliteClient receive threads read the bindings to find the slot a
// feedback message belongs to, while the UI thread binds and unbinds. Unguarded,
// the reader copies a table the writer is freeing, and the debug heap aborts this
// test.

#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnectionManager.h"

#include "InstalledCatalog.h"
#include "QSettingsFixture.h"

#include <catch2/catch_test_macros.hpp>

#include <QHash>
#include <QSettings>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

using dish::net::ConnectionHub;
using dish::test::ensureApp;
using dish::test::makeSharedSettings;

namespace {

constexpr int kRebinds = 500;
const QString kSlot = QStringLiteral("sdl:3");
const QString kSatellite = QStringLiteral("mid:m1");

// The hub as AppModel builds it, over an in-memory store, so no socket opens.
struct HubUnderTest {
    HubUnderTest() {
        ensureApp();
        const auto shared = makeSharedSettings();
        store = std::make_unique<dish::net::ConnectionStore>(
            std::unique_ptr<QSettings>(new QSettings(shared->fileName(), QSettings::IniFormat)));
        wifi = std::make_unique<dish::net::WifiConnectionManager>(store.get());
        hub = std::make_unique<ConnectionHub>(wifi.get(), store.get());
    }

    std::unique_ptr<dish::net::ConnectionStore> store;
    std::unique_ptr<dish::net::WifiConnectionManager> wifi;
    std::unique_ptr<ConnectionHub> hub;
};

bool isAPublishedTable(const QHash<QString, QString>& bindings) {
    const bool unbound = bindings.isEmpty();
    const bool bound = bindings.size() == 1 && bindings.value(kSlot) == kSatellite;
    return unbound || bound;
}

// A receive thread's side: read until the UI thread is done, counting any table
// that is neither of the two the UI thread ever published.
void readUntilDone(const ConnectionHub& hub, const std::atomic<bool>& done,
                   std::atomic<int>& unpublished) {
    while (!done.load()) {
        if (!isAPublishedTable(hub.bindings())) { ++unpublished; }
    }
}

} // namespace

TEST_CASE("a receive thread reading the bindings while the UI thread rebinds sees whole tables",
          "[hub][threads]") {
    HubUnderTest h;
    std::atomic<bool> done{false};
    std::atomic<int> unpublished{0};
    std::thread receiver(readUntilDone, std::cref(*h.hub), std::cref(done), std::ref(unpublished));

    for (int i = 0; i < kRebinds; ++i) {
        h.hub->bind(kSlot, kSatellite);
        h.hub->unbind(kSlot);
    }
    done.store(true);
    receiver.join();

    CHECK(unpublished.load() == 0);
}

TEST_CASE("ConnectionHub binds multiple controllers to the same PC without evicting prior slots",
          "[hub][multipad]") {
    HubUnderTest h;
    const QString slot0 = QStringLiteral("sdl:0");
    const QString slot1 = QStringLiteral("sdl:1");
    const QString slot2 = QStringLiteral("sdl:2");

    h.hub->bind(slot0, kSatellite);
    h.hub->bind(slot1, kSatellite);
    const auto table = h.hub->bindings();
    CHECK(table.size() == 2);
    CHECK(table.value(slot0) == kSatellite);
    CHECK(table.value(slot1) == kSatellite);

    // Batched multi-slot bind assigns all slots atomically.
    h.hub->bindBatch({slot0, slot1, slot2}, kSatellite);
    const auto batched = h.hub->bindings();
    CHECK(batched.size() == 3);
    CHECK(batched.value(slot0) == kSatellite);
    CHECK(batched.value(slot1) == kSatellite);
    CHECK(batched.value(slot2) == kSatellite);
}
