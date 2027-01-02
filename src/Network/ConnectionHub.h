// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "ConnectionStore.h"
#include "Models/Models.h"
#include "WifiConnectionManager.h"
#include "core/thread/TrackedMutex.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <mutex>
#include <utility>

namespace dish::net {

// Aggregates the wifi pool into the flat ConnectionSummary list the UI consumes,
// and owns the slot to connection binding table.
class ConnectionHub : public QObject {
    Q_OBJECT
  public:
    // Per-slot hardware/policy capability resolvers stamped onto the REST
    // descriptor at bind() time. Injected at construction so the hub is never
    // half-wired by post-hoc setters; any omitted resolver defaults safely so
    // it understates capability (false / Xbox / TouchpadModeOff).
    using LightbarCapabilityFn = std::function<bool(const QString& slotId)>;
    using MotionCapabilityFn = std::function<bool(const QString& slotId)>;
    using RumbleCapabilityFn = std::function<bool(const QString& slotId)>;
    using TriggerEffectsCapabilityFn = std::function<bool(const QString& slotId)>;
    using PlayerLedsCapabilityFn = std::function<bool(const QString& slotId)>;
    using MicCapabilityFn = std::function<bool(const QString& slotId)>;
    using SpeakerCapabilityFn = std::function<bool(const QString& slotId)>;
    using HapticAudioCapabilityFn = std::function<bool(const QString& slotId)>;
    using ExtendedButtonsCapabilityFn = std::function<bool(const QString& slotId)>;
    using ControllerTypeFn = std::function<int(const QString& slotId)>;
    using TouchpadModeFn = std::function<std::uint8_t(const QString& slotId)>;

    struct SlotCapabilityCallbacks {
        LightbarCapabilityFn lightbar;
        MotionCapabilityFn motion;
        RumbleCapabilityFn rumble;
        TriggerEffectsCapabilityFn triggerEffects;
        PlayerLedsCapabilityFn playerLeds;
        MicCapabilityFn mic;
        SpeakerCapabilityFn speaker;
        HapticAudioCapabilityFn hapticAudio;
        ExtendedButtonsCapabilityFn extendedButtons;
        ControllerTypeFn controllerType;
        TouchpadModeFn touchpadMode;

        bool allSet() const noexcept {
            return static_cast<bool>(lightbar) && static_cast<bool>(motion) &&
                   static_cast<bool>(rumble) && static_cast<bool>(triggerEffects) &&
                   static_cast<bool>(playerLeds) && static_cast<bool>(mic) &&
                   static_cast<bool>(speaker) && static_cast<bool>(hapticAudio) &&
                   static_cast<bool>(extendedButtons) && static_cast<bool>(controllerType) &&
                   static_cast<bool>(touchpadMode);
        }
    };

    ConnectionHub(WifiConnectionManager* wifi, ConnectionStore* store, QObject* parent = nullptr);
    ConnectionHub(WifiConnectionManager* wifi, ConnectionStore* store,
                  SlotCapabilityCallbacks callbacks, QObject* parent = nullptr);

    QList<models::ConnectionSummary> connections() const { return summaries_; }
    // A copy taken under the lock the UI thread writes under: the SatelliteClient
    // receive threads call this while the UI thread binds and unbinds.
    QHash<QString, QString> bindings() const;
    bool hasAllCapabilityCallbacks() const noexcept { return callbacks_.allSet(); }

    void bind(const QString& slotId, const QString& connectionId);
    void bindBatch(const QStringList& slotIds, const QString& connectionId);
    void unbind(const QString& slotId);
    QStringList boundSlotsFor(const QString& id) const;
    std::optional<models::ConnectionSummary> boundConnection(const QString& slotId) const;
    std::optional<models::ConnectionSummary> summary(const QString& id) const;

  signals:
    void changed();

  private:
    void rebuild();
    void publishBindings(QHash<QString, QString> next);

    // rebuild's three steps, each answerable on its own.
    QSet<QString> knownIds(const QHash<QString, models::RememberedWifi>& remembered) const;
    WifiConnection::SlotAttachSpec makeAttachSpec(const QString& slotId) const;
    std::optional<models::ConnectionSummary>
    summaryFor(const QString& id, const QHash<QString, models::RememberedWifi>& remembered,
               const QSet<QString>& discoveredIds) const;

    WifiConnectionManager* wifi_;
    ConnectionStore* store_;
    QList<models::ConnectionSummary> summaries_;
    // slotId -> connectionId. Written only on the UI thread, and only through
    // publishBindings; any other thread reads it only through bindings().
    QHash<QString, QString> bindings_;
    mutable thread::TrackedMutex bindingsMtx_{"hub.bindings"};
    SlotCapabilityCallbacks callbacks_;
};

} // namespace dish::net
