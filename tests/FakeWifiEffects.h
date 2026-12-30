// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// WifiConnectionManager's effects on virtual time. A delayed call waits until
// the test advances the clock past it; a scan is counted and answered only when
// the test says so; every UDP link refuses to open, and is counted. Nothing
// here touches a socket or a thread, so a behaviour that regresses into
// "retry" or "rescan" shows up as a count, at once, instead of real traffic.

#pragma once

#include "Network/SatelliteClient.h"
#include "Network/WifiManagerEffects.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dish::test {

class FakeWifiEffects {
  public:
    FakeWifiEffects() = default;
    FakeWifiEffects(const FakeWifiEffects&) = delete;
    FakeWifiEffects& operator=(const FakeWifiEffects&) = delete;
    FakeWifiEffects(FakeWifiEffects&&) = delete;
    FakeWifiEffects& operator=(FakeWifiEffects&&) = delete;
    ~FakeWifiEffects() = default;

    // The manager's copy calls back into this object, which must outlive it.
    net::WifiManagerEffects effects() {
        net::WifiManagerEffects e;
        e.after = [this](int delayMs, QObject* context, net::WifiManagerEffects::Callback fn) {
            schedule(delayMs, context, std::move(fn));
        };
        e.scan = [this](QObject* context, net::WifiManagerEffects::ScanDone done) {
            scans_.push_back(PendingScan{QPointer<QObject>(context), std::move(done)});
        };
        e.resolveHost = [this](const QString& host, QObject* context,
                               net::WifiManagerEffects::ResolveDone done) {
            ++totalResolvesStarted_;
            resolves_.push_back(PendingResolve{host, QPointer<QObject>(context), std::move(done)});
        };
        e.openLink = [this](const std::string& ip, int port) {
            ++linkAttempts_;
            lastLinkIp_ = ip;
            lastLinkPort_ = port;
            return openLinks_ ? inMemoryLink() : nullptr;
        };
        return e;
    }

    // Runs every delayed call that falls due in the next `ms`, in due order.
    void advance(std::int64_t ms) {
        const std::int64_t until = nowMs_ + ms;
        while (true) {
            const auto next = nextDue(until);
            if (next == pending_.end()) { break; }
            PendingCall call = std::move(*next);
            pending_.erase(next);
            nowMs_ = call.dueMs;
            if (!call.context.isNull()) { call.fn(); }
        }
        nowMs_ = until;
    }

    // Delayed calls still waiting whose context is alive.
    long long pendingCalls() const {
        long long live = 0;
        for (const auto& call : pending_) {
            if (!call.context.isNull()) { ++live; }
        }
        return live;
    }

    long long scansStarted() const { return static_cast<long long>(scans_.size()); }

    // Answers every scan started so far with `found`.
    void finishScans(const QList<models::DiscoveredServer>& found) {
        auto waiting = std::move(scans_);
        scans_.clear();
        for (auto& scan : waiting) {
            if (!scan.context.isNull()) { scan.done(found); }
        }
    }

    long long resolvesStarted() const { return static_cast<long long>(resolves_.size()); }
    long long totalResolvesStarted() const { return totalResolvesStarted_; }
    QString lastResolvedHost() const {
        return resolves_.empty() ? QString() : resolves_.back().host;
    }
    void finishResolves(const QStringList& addresses) {
        auto waiting = std::move(resolves_);
        resolves_.clear();
        for (auto& res : waiting) {
            if (!res.context.isNull()) { res.done(addresses); }
        }
    }

    // Lets openLink return an in-memory SatelliteClient so manager tests can
    // reach SessionState::Live, and stay there, without touching a real UDP
    // socket.
    void allowLinks(bool allow = true) { openLinks_ = allow; }

    long long linkAttempts() const { return linkAttempts_; }
    const std::string& lastLinkIp() const { return lastLinkIp_; }
    int lastLinkPort() const { return lastLinkPort_; }

  private:
    struct PendingCall {
        std::int64_t dueMs = 0;
        QPointer<QObject> context;
        net::WifiManagerEffects::Callback fn;
    };
    struct PendingScan {
        QPointer<QObject> context;
        net::WifiManagerEffects::ScanDone done;
    };
    struct PendingResolve {
        QString host;
        QPointer<QObject> context;
        net::WifiManagerEffects::ResolveDone done;
    };

    // Nobody answers this link, and two unanswered heartbeats end Live: after two seconds of real
    // time, whatever clock the test runs on. The manager starts the heartbeat in the turn it gets
    // the link, so the next turn stops it.
    static std::shared_ptr<net::SatelliteClient> inMemoryLink() {
        auto link = std::make_shared<net::SatelliteClient>();
        QTimer::singleShot(0, [opened = std::weak_ptr(link)] {
            if (const auto live = opened.lock()) { live->stopHeartbeat(); }
        });
        return link;
    }

    void schedule(int delayMs, QObject* context, net::WifiManagerEffects::Callback fn) {
        pending_.push_back(
            PendingCall{nowMs_ + delayMs, QPointer<QObject>(context), std::move(fn)});
    }

    std::vector<PendingCall>::iterator nextDue(std::int64_t until) {
        auto best = pending_.end();
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            const bool isDue = it->dueMs <= until;
            const bool isEarlier = best == pending_.end() || it->dueMs < best->dueMs;
            if (isDue && isEarlier) { best = it; }
        }
        return best;
    }

    std::int64_t nowMs_ = 0;
    std::vector<PendingCall> pending_;
    std::vector<PendingScan> scans_;
    std::vector<PendingResolve> resolves_;
    long long totalResolvesStarted_ = 0;
    long long linkAttempts_ = 0;
    bool openLinks_ = false;
    std::string lastLinkIp_;
    int lastLinkPort_ = 0;
};

} // namespace dish::test
