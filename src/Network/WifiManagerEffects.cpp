// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "WifiManagerEffects.h"

#include "SatelliteClient.h"
#include "source/connection/DiscoveryGateway.h"
#include "source/connection/LANDiscovery.h"
#include "source/connection/MdnsDiscovery.h"

#include <QFutureWatcher>
#include <QHostAddress>
#include <QHostInfo>
#include <QObject>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

#include <atomic>
#include <memory>
#include <utility>

namespace dish::net {

namespace {

using ServerList = QList<models::DiscoveredServer>;

void afterOnQtTimer(int delayMs, QObject* context, WifiManagerEffects::Callback fn) {
    QTimer::singleShot(delayMs, context, std::move(fn));
}

// Both scans at once, merged; blocks for the scan window, so it runs on the thread pool.
ServerList scanBothTransports(const std::shared_ptr<std::atomic<bool>>& cancelToken) {
    const std::atomic<bool>* cancelled = cancelToken.get();
    auto mdnsFuture = QtConcurrent::run([cancelled] {
        return MdnsDiscovery::discover(MdnsDiscovery::kDefaultTimeoutMs, cancelled);
    });
    const ServerList beacon = LANDiscovery::discover(LANDiscovery::kDefaultPort,
                                                     LANDiscovery::kDefaultTimeoutMs, cancelled);
    const ServerList mdns = mdnsFuture.result();
    const ServerList merged = DiscoveryGateway::mergeDiscovered(beacon, mdns);
    qInfo("discovery scan: broadcast=%lld mdns=%lld merged=%lld",
          static_cast<long long>(beacon.size()), static_cast<long long>(mdns.size()),
          static_cast<long long>(merged.size()));
    return merged;
}

// The watcher is a child of `context`, so a context destroyed mid-scan takes the delivery with it.
void scanOnThreadPoolCancellable(QObject* context,
                                 const std::shared_ptr<std::atomic<bool>>& cancelToken,
                                 WifiManagerEffects::ScanDone done) {
    auto* watcher = new QFutureWatcher<ServerList>(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, context,
                     [watcher, cancelToken, done = std::move(done)] {
                         const ServerList res = watcher->result();
                         watcher->deleteLater();
                         if (cancelToken && cancelToken->load(std::memory_order_acquire)) {
                             return;
                         }
                         done(res);
                     });
    watcher->setFuture(
        QtConcurrent::run([cancelToken] { return scanBothTransports(cancelToken); }));
}

void scanOnThreadPool(QObject* context, WifiManagerEffects::ScanDone done) {
    scanOnThreadPoolCancellable(context, {}, std::move(done));
}

void resolveHostOnQtPool(const QString& host, QObject* context,
                         WifiManagerEffects::ResolveDone done) {
    QHostInfo::lookupHost(host, context, [cb = std::move(done)](const QHostInfo& info) {
        QStringList ips;
        if (info.error() == QHostInfo::NoError) {
            const auto addrs = info.addresses();
            ips.reserve(addrs.size());
            for (const QHostAddress& a : addrs) { ips.append(a.toString()); }
        }
        cb(ips);
    });
}

std::shared_ptr<SatelliteClient> openUdpLink(const std::string& ip, int port) {
    auto client = std::make_shared<SatelliteClient>();
    if (!client->openSocket(ip, port)) { return nullptr; }
    return client;
}

} // namespace

WifiManagerEffects realWifiManagerEffects() {
    WifiManagerEffects effects;
    effects.after = &afterOnQtTimer;
    effects.scan = &scanOnThreadPool;
    effects.scanCancellable = &scanOnThreadPoolCancellable;
    effects.resolveHost = &resolveHostOnQtPool;
    effects.openLink = &openUdpLink;
    return effects;
}

} // namespace dish::net
