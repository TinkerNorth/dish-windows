// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.setup`) for binding setup, destination candidate
// resolution, emulate catalog lifecycle, capabilities, host slot accounting,
// Moonlight setup queries, and Bluetooth radio state. Lives in dish_app_qml.

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightManager.h"
#include "architecture/Observable.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/HostAudioVerdict.h"
#include "qml/CapabilityMaps.h"
#include "source/http/SatelliteCatalogRepository.h"
#include "source/system/BluetoothRadioSource.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dish::source {
class ControllerTypeStore;
} // namespace dish::source

namespace dish::qml {

struct BindingSetupPorts {
    source::BluetoothRadioSource* bluetoothRadio = nullptr;
    source::ControllerTypeStore* typeStore = nullptr;
    std::function<QString(const QString&)> resolveLiveSlotId;
    std::function<const models::ControllerSlot*(const QString&)> slotById;
    std::function<QList<models::ControllerSlot>()> allSlots;
    std::function<CapabilityHardwareFlags(const QString&)> slotHardwareFlags;
    std::function<bool()> globalMotionOn;
    std::function<bool()> globalRumbleOn;
    std::function<bool()> globalTouchpadOn;
    std::function<bool()> globalLightbarOn;
    std::function<bool(const QString&)> lightbarEnabledFor;
    std::function<bool(const QString&)> isMoonlightHost;
    std::function<QList<net::MoonlightHostRow>()> moonlightHostRows;
    std::function<QString(const QString&)> moonlightBoundHostFor;
    std::function<int(const QString&)> moonlightBoundSlotCount;
    std::function<std::optional<models::MoonlightBinding>(const QString&)> moonlightBinding;
    std::function<moonlight::SessionUiInputs(const QString&, const QString&)>
        moonlightSessionInputs;
    std::function<QString(const QString&)> moonlightRunningAppName;
    std::function<QString(const QString&)> moonlightRefusalMessage;
    std::function<std::vector<composer::ConnectionRow>()> satelliteRows;
    std::function<int(const QString&)> satelliteOwnSlots;
    std::function<int(const QString&)> satelliteMaxControllers;
    std::function<int(const QString&)> satelliteOtherSlots;
    std::function<bool(const QString&)> satelliteHostMicAvailable;
    std::function<source::CatalogState()> catalogState;
    std::function<bool(const QString&)> hasCatalogFor;
    std::function<QHash<QString, models::CatalogHostFeatureDto>(const QString&)>
        catalogHostFeatures;
    std::function<reducer::HostAudioVerdict(const QString&)> hostControllerAudioFor;
    std::function<std::optional<models::CatalogTypeDto>(const QString&, int)> catalogTypeFor;
    std::function<void(const QString&)> refreshCatalogForConnection;
    std::function<QList<composer::PickableType>(const QString&)> pickableTypesForConnection;
    std::function<int(const QString&, const QString&)> currentTypeForConnection;
    std::function<void(const QString&)> openExternalUrl;
};

class BindingSetupViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool emulateLoading READ emulateLoading NOTIFY emulateStateChanged)
    Q_PROPERTY(QString emulateError READ emulateError NOTIFY emulateStateChanged)
    Q_PROPERTY(bool emulateStale READ emulateStale NOTIFY emulateStateChanged)
    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent NOTIFY bluetoothChanged)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled NOTIFY bluetoothChanged)

  public:
    explicit BindingSetupViewModel(BindingSetupPorts ports, QObject* parent = nullptr);
    ~BindingSetupViewModel() override;

    void notifyCatalogStateChanged() { emit emulateStateChanged(); }

    bool emulateLoading() const;
    QString emulateError() const;
    bool emulateStale() const;
    bool bluetoothPresent() const { return bluetoothPresent_; }
    bool bluetoothEnabled() const { return bluetoothEnabled_; }

    Q_INVOKABLE QVariantList destinationCandidatesForSlot(const QString& slotId) const;
    Q_INVOKABLE QVariantMap smartPreselectionForSlot(const QString& slotId) const;
    Q_INVOKABLE QVariantList capabilityForCandidate(const QString& slotId, int type,
                                                    const QString& hostKind, const QString& hostId,
                                                    const QString& desiredPath, bool motionOn,
                                                    bool rumbleOn, int touchpadMode, bool micOn,
                                                    bool speakerOn) const;
    Q_INVOKABLE QVariantList canonicalCapabilityForCandidate(
        const QString& slotId, int type, const QString& hostKind, const QString& hostId,
        const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
        bool speakerOn) const;
    Q_INVOKABLE bool isVerifiedModel(const QString& slotId) const;
    Q_INVOKABLE void refreshEmulateForHost(const QString& connectionId);
    Q_INVOKABLE QVariantList emulateTypesForHost(const QString& connectionId) const;
    Q_INVOKABLE int emulateCurrentTypeForHost(const QString& connectionId,
                                              const QString& slotId) const;
    Q_INVOKABLE int hostBoundSlotCount(const QString& connectionId) const;
    Q_INVOKABLE int hostSlotCapacityFor(const QString& connectionId) const;
    Q_INVOKABLE int hostOtherSlotCount(const QString& connectionId) const;
    Q_INVOKABLE QString displacedSlotName(const QString& connectionId) const;
    Q_INVOKABLE bool hasPerPcEmulateMemory(const QString& connectionId,
                                           const QString& slotId) const;
    Q_INVOKABLE QVariantList moonlightTypeOptions() const;
    Q_INVOKABLE int moonlightResolvedAutoType(const QString& slotId) const;
    Q_INVOKABLE int moonlightBindingType(const QString& slotId) const;
    Q_INVOKABLE int moonlightDeviceType(const QString& id) const;
    Q_INVOKABLE int moonlightBoundSlotCount(const QString& id) const;
    Q_INVOKABLE QString moonlightRunningAppName(const QString& id) const;
    Q_INVOKABLE QString moonlightRefusalMessage(const QString& id) const;
    Q_INVOKABLE QString moonlightSessionState(const QString& id, const QString& slotId) const;
    Q_INVOKABLE bool moonlightSessionBlocksApply(const QString& id, const QString& slotId) const;
    Q_INVOKABLE bool moonlightSessionIsProblem(const QString& id, const QString& slotId) const;
    Q_INVOKABLE void refreshBluetoothState();
    Q_INVOKABLE void openBluetoothSettings();

  signals:
    void emulateStateChanged();
    void bluetoothChanged();

  private:
    QString resolveLive(const QString& slotId) const;
    bool isMoonlight(const QString& connectionId) const;
    CapabilityQueryContext makeCapabilityContext(const QString& target, int type,
                                                 const QString& hostKind, const QString& hostId,
                                                 const QString& desiredPath, bool motionOn,
                                                 bool rumbleOn, int touchpadMode, bool micOn,
                                                 bool speakerOn) const;

    BindingSetupPorts ports_;
    bool bluetoothPresent_ = false;
    bool bluetoothEnabled_ = false;
    arch::Observable<source::BluetoothRadioState>::Subscription bluetoothSub_;
};

} // namespace dish::qml
