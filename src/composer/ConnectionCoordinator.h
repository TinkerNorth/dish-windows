// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The imperative command surface over the connection subsystem: it feeds the
// ConnectionsComposer's upstream Observables from the Qt signal world and
// exposes the user commands. The binding table and hot-path sender factory stay
// on ConnectionHub, because the input thread reads them.

#pragma once

#include "Network/ConnectionHub.h"
#include "Network/WifiConnectionManager.h"
#include "architecture/Observable.h"
#include "composer/ConnectionsComposer.h"
#include "core/model/UserNotice.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dish::net {
class MoonlightManager;
} // namespace dish::net

namespace dish::composer {

enum class CustomConnectionErrorKind : std::uint8_t {
    None,
    InvalidAddress,
    UnreachableAll,
    TransportMessage,
};

class ConnectionCoordinator : public QObject {
    Q_OBJECT
  public:
    ConnectionCoordinator(net::WifiConnectionManager* wifi, net::ConnectionHub* hub,
                          QObject* parent = nullptr);
    ~ConnectionCoordinator() override;

    void setMoonlightManager(net::MoonlightManager* moonlight) noexcept { moonlight_ = moonlight; }

    bool customConnectionBusy() const noexcept { return customConnectionBusy_; }
    bool addCustomConnection(const QString& transport, const QString& address,
                             const QString& name = QString(),
                             int udpPort = dish::models::kDefaultUdpPort, int timeoutMs = 0);
    bool addCustomConnectionAuto(const QString& address, const QString& name = QString(),
                                 const QString& protocolOverride = QStringLiteral("auto"),
                                 int udpPort = dish::models::kDefaultUdpPort);
    void cancelCustomConnection();

    // Re-exposed by reference, never mirrored — the list is owned by the
    // composer, and a second copy here would be a two-writer race.
    const arch::Observable<std::vector<ConnectionRow>>& connections() const {
        return composer_->state();
    }

    std::optional<ConnectionRow> summary(const std::string& id) const;

    void bind(const QString& slotId, const QString& connectionId);
    void unbind(const QString& slotId);

    // Unbinds this connection's slots first, then drops the row + key + pin.
    void forgetConnection(const QString& connectionId);

    // Connect every remembered satellite that is not already live. Failures are
    // silent: the row's own chip is the cue.
    void autoReconnectAll();

    // Reconnect a remembered satellite without a rescan and without re-pairing
    // (the key persists). Prefers a currently-discovered endpoint, whose IP is
    // guaranteed current; otherwise kicks a discovery pass to relearn a moved
    // box AND tries the last-known address right now.
    void reconnectConnection(const QString& connectionId);

    // Silent wake-polling variant (D-116): clears any user-disconnect hold and
    // polls with ConnectIntent::AutoReconnect so failed 1 Hz attempts while the
    // PC is still booting never spam UserInitiated error toasts.
    void reconnectConnectionForWake(const QString& connectionId);

    // Graceful teardown that KEEPS the remembered row and pairing key — contrast
    // forgetConnection, which drops them.
    void disconnectConnection(const QString& connectionId);

    // The suspend edge's two commands (composer/SleepCoordinator): close every
    // session before the machine goes down, reopen from the remembered list
    // once it is back.
    void prepareForSleep();
    void resumeFromSleep();

  signals:
    // A Qt bridge for consumers that can't hold an Observable subscription. The
    // authoritative value is always connections().value().
    void connectionsChanged();
    void customConnectionChanged();
    void customConnectionFinished(bool ok, const QString& transport, const QString& targetId,
                                  const QString& targetLabel, bool needsPairing,
                                  dish::composer::CustomConnectionErrorKind errorKind,
                                  const dish::models::UserNotice& transportError);

  private:
    void refreshTrust();
    void refreshSessions();
    void refreshRemembered();
    void refreshDiscovered();
    void refreshBindings();

    net::WifiConnectionManager* wifi_;
    net::ConnectionHub* hub_;
    net::MoonlightManager* moonlight_ = nullptr;
    bool customConnectionBusy_ = false;
    std::uint64_t customConnGeneration_ = 0U;

    // Owned here; the composer only reads them.
    arch::Observable<std::vector<SessionSnapshot>> sessions_;
    arch::Observable<std::vector<RememberedSnapshot>> remembered_;
    arch::Observable<std::vector<std::string>> discoveredIds_;
    arch::Observable<std::vector<Binding>> bindings_;
    arch::Observable<TrustById> trust_;

    std::unique_ptr<ConnectionsComposer> composer_;
    arch::Observable<std::vector<ConnectionRow>>::Subscription composerSub_;
};

} // namespace dish::composer
