// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.controllers`) for controller slots, bindings, direct
// path switching, deadzones, raw-joystick remap & input capture, per-slot
// feature switches, mic mute, and controller/binding card projections.

#pragma once

#include "Input/JoystickMapping.h"
#include "Input/SDLGamepadBridge.h"
#include "Models/Models.h"
#include "Network/MoonlightManager.h"
#include "architecture/Observable.h"
#include "composer/CaptureModeCoordinator.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionsComposer.h"
#include "composer/SlotIdentityTracker.h"
#include "core/input/Deadzones.h"
#include "core/input/SteamTrackpads.h"
#include "core/model/Protocol.h"
#include "core/reducer/MicIndicatorState.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/TouchpadRouting.h"
#include "qml/CapabilityMaps.h"
#include "qml/SlotListModel.h"
#include "source/store/LightbarEnabledStore.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dish {
class FeatureSettings;
} // namespace dish

namespace dish::net {
class WifiConnection;
} // namespace dish::net

namespace dish::repository {
class DeadzoneRepository;
} // namespace dish::repository

namespace dish::source {
class ControllerTypeStore;
class MicEnabledStore;
class MotionEnabledStore;
class RumbleEnabledStore;
class SpeakerEnabledStore;
class TouchpadModeStore;
} // namespace dish::source

namespace dish::source::usb {
class UsbGamepadManager;
} // namespace dish::source::usb

namespace dish::qml {

struct ControllersPorts {
    FeatureSettings* featureSettings = nullptr;
    source::MotionEnabledStore* motionStore = nullptr;
    source::RumbleEnabledStore* rumbleStore = nullptr;
    source::LightbarEnabledStore* lightbarStore = nullptr;
    source::MicEnabledStore* micStore = nullptr;
    source::SpeakerEnabledStore* speakerStore = nullptr;
    source::ControllerTypeStore* typeStore = nullptr;
    source::TouchpadModeStore* touchpadModeStore = nullptr;
    repository::DeadzoneRepository* deadzoneRepo = nullptr;
    source::usb::UsbGamepadManager* usbManager = nullptr;
    const input::SDLGamepadBridge* bridge = nullptr;
    net::MoonlightManager* moonlight = nullptr;
    std::function<QList<models::ControllerSlot>()> allSlots;
    std::function<const models::ControllerSlot*(const QString&)> slotById;
    std::function<QList<models::ConnectionSummary>()> allConnections;
    std::function<std::vector<composer::ConnectionRow>()> satelliteRows;
    std::function<const net::WifiConnection*(const QString&)> wifiConnection;
    std::function<QHash<QString, QString>()> satelliteBindings;
    std::function<void(const QString&, const QString&)> bindSatellite;
    std::function<void(const QString&)> unbindSatellite;
    std::function<void(const QString&, int)> setSlotControllerType;
    std::function<int(const QString&)> currentTypeForSlot;
    std::function<QList<composer::PickableType>(const QString&)> pickableTypesForConnection;
    std::function<QHash<QString, models::CatalogHostFeatureDto>(const QString&)>
        catalogHostFeatures;
    std::function<CapabilityHardwareFlags(const QString&)> slotHardwareFlags;
    std::function<std::uint8_t(const QString&)> declaredTouchpadMode;
    std::function<input::usbparse::SteamTrackpads(const QString&)> steamTrackpads;
    std::function<input::usbparse::TrackpadPick(const QString&)> trackpadPick;
    std::function<void(const QString&, const std::string&)> setSlotTrackpadPick;
    std::function<void(const QString&)> toggleSlotMicMute;
    std::function<void()> toggleAllMics;
    std::function<reducer::MicIndicatorState()> micIndicatorState;
    std::function<void(const QString&, input::deadzone::Deadzones)> applyDeadzones;
    std::function<input::JoystickRemap(int, int)> remapFor;
    std::function<void(int, int, const input::JoystickRemap&)> setJoystickRemap;
    std::function<void(int, int)> clearJoystickRemap;
    std::function<void(bool)> setInputCaptureEnabled;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
    std::function<int(const QString&)> moonlightBindingType;
    std::function<QVariantList(const QString&, int, const QString&, const QString&, const QString&,
                               bool, bool, int, bool, bool)>
        canonicalCapabilityForCandidate;
    std::function<void()> onCaptureStateChanged;
    // Message, severity, the action's label and the action, as AppViewModel shows them.
    std::function<void(const QString&, const QString&, const QString&, std::function<void()>)>
        postActionToast = [](const auto&, const auto&, const auto&, const auto&) {};
};

class ControllersViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::SlotListModel* slotModel READ slotModel CONSTANT)
    Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
    Q_PROPERTY(QString defaultPadSlotId READ defaultPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(int boundSlotCount READ boundSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int unboundControllerCount READ unboundControllerCount NOTIFY stateChanged)
    Q_PROPERTY(int streamingSlotCount READ streamingSlotCount NOTIFY stateChanged)
    Q_PROPERTY(QString micIndicator READ micIndicator NOTIFY stateChanged)
    Q_PROPERTY(bool lightbarFollowGame READ lightbarFollowGame WRITE setLightbarFollowGame NOTIFY
                   lightbarChanged)
    Q_PROPERTY(bool motionForwardingEnabled READ motionForwardingEnabled WRITE
                   setMotionForwardingEnabled NOTIFY forwardedFeaturesChanged)
    Q_PROPERTY(bool rumbleForwardingEnabled READ rumbleForwardingEnabled WRITE
                   setRumbleForwardingEnabled NOTIFY forwardedFeaturesChanged)
    Q_PROPERTY(bool touchpadForwardingEnabled READ touchpadForwardingEnabled WRITE
                   setTouchpadForwardingEnabled NOTIFY forwardedFeaturesChanged)

  public:
    explicit ControllersViewModel(ControllersPorts ports, QObject* parent = nullptr);
    ~ControllersViewModel() override;

    SlotListModel* slotModel() { return &slotModel_; }
    int slotCount() const { return slotCount_; }
    QString defaultPadSlotId() const { return defaultPadSlotId_; }
    int boundSlotCount() const { return boundSlotCount_; }
    int unboundControllerCount() const { return unboundControllerCount_; }
    int streamingSlotCount() const { return streamingSlotCount_; }
    QString micIndicator() const;

    bool lightbarFollowGame() const;
    void setLightbarFollowGame(bool followGame);
    bool motionForwardingEnabled() const;
    void setMotionForwardingEnabled(bool enabled);
    bool rumbleForwardingEnabled() const;
    void setRumbleForwardingEnabled(bool enabled);
    bool touchpadForwardingEnabled() const;
    void setTouchpadForwardingEnabled(bool enabled);

    // Non-QML internal coordination APIs called by AppViewModel & ApplyBindingPort.
    void onModelStateChanged(const QList<models::ControllerSlot>& slotList,
                             const QList<models::ConnectionSummary>& connections);
    void onSlotRatesChanged(const QList<models::ControllerSlot>& slotList);
    void onSatelliteRowsChanged(const std::vector<composer::ConnectionRow>& rows);
    void onMoonlightChanged(bool alwaysEmitState);
    void onRawJoystickInput(const QString& deviceId, int kind, int index, int value);
    bool isCapturing() const { return captureMode_.isCapturing(); }
    void bindSlot(const QString& slotId, const QString& connectionId);
    void setControllerType(const QString& slotId, int type);
    QString bindMoonlightSlot(const QString& slotId, const QString& hostId, int controllerType);
    QString applyMoonlightBinding(const QString& slotId, const QString& hostId, int type);
    void reattachMoonlightBindings();
    QString steamTrackpadsFor(const QString& slotId) const;
    QString trackpadPickFor(const QString& slotId) const;
    QStringList trackpadPickChoicesFor(const QString& slotId) const;
    QString touchpadRoutingFor(const QString& slotId) const;

    Q_INVOKABLE void unbindSlot(const QString& slotId);
    Q_INVOKABLE void setSlotPath(const QString& slotId, const QString& choice);
    Q_INVOKABLE QVariantList deadzoneDevices() const;
    Q_INVOKABLE void setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat);
    Q_INVOKABLE void setMotionEnabled(const QString& deviceId, bool enabled);
    Q_INVOKABLE QVariantMap slotRemap(const QString& slotId) const;
    Q_INVOKABLE void assignSlotInput(const QString& slotId, const QString& target, int kind,
                                     int index);
    Q_INVOKABLE void setSlotInvert(const QString& slotId, const QString& which, bool on);
    Q_INVOKABLE void resetSlotRemap(const QString& slotId);
    Q_INVOKABLE void startInputCapture(const QString& slotId);
    Q_INVOKABLE void stopInputCapture();
    Q_INVOKABLE QVariantList bindingCards() const;
    Q_INVOKABLE QVariantList controllerCards() const;
    Q_INVOKABLE QVariantMap slotDetail(const QString& slotId) const;
    Q_INVOKABLE QString slotPathPhase(const QString& slotId) const;
    Q_INVOKABLE QVariantMap bindingRates(const QString& slotId) const;
    Q_INVOKABLE QVariantMap bindingFeatures(const QString& slotId) const;
    Q_INVOKABLE QVariantList controllerContextMenuItems(bool connected, bool bound, bool bindable,
                                                        bool registering, bool pathSupported,
                                                        bool directDesired,
                                                        bool claimInProgress) const;
    Q_INVOKABLE QVariantList bindingContextMenuItems(const QString& fixToken) const;
    Q_INVOKABLE QString resolveSlotIdForBind(const QString& slotId) const;
    Q_INVOKABLE QString resolveLiveSlotId(const QString& slotId) const;
    Q_INVOKABLE QString touchpadModeFor(const QString& connectionId) const;
    Q_INVOKABLE void setTouchpadMode(const QString& connectionId, const QString& mode);
    Q_INVOKABLE int trackpadPickDraftModeFor(const QString& slotId) const;
    Q_INVOKABLE void setTrackpadPick(const QString& slotId, const QString& pick);
    Q_INVOKABLE bool motionEnabledFor(const QString& slotId) const;
    Q_INVOKABLE bool rumbleEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setRumbleEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool lightbarEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setLightbarEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool micEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setMicEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool speakerEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setSpeakerEnabled(const QString& slotId, bool on);
    Q_INVOKABLE void toggleSlotMicMute(const QString& slotId);
    Q_INVOKABLE void toggleAllMics();

  signals:
    void stateChanged();
    void slotRatesChanged();
    void deadzonesChanged();
    void lightbarChanged();
    void forwardedFeaturesChanged();
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);

  private:
    void publishSlotCounts(const QList<models::ControllerSlot>& slotList);
    void emitDeadzonesIfChanged();
    void syncKnownSlotIdentities(const QList<models::ConnectionSummary>& connections);
    std::vector<reducer::SlotIdentityEntry> buildSlotIdentities() const;
    std::optional<reducer::SlotIdentityEntry> resolveKnownSlotTarget(const QString& slotId) const;
    QString resolveLiveSlotIdInternal(const QString& slotId, bool requireBindable,
                                      bool preferDirectTwin) const;
    int countDirectProblemsForSlot(const models::ControllerSlot& slot, const QString& hostKind,
                                   const QString& hostId, int type) const;

    ControllersPorts ports_;
    SlotListModel slotModel_;
    composer::SlotIdentityTracker slotTracker_;
    composer::CaptureModeCoordinator captureMode_;
    arch::Observable<source::LightbarEnabledMap>::Subscription lightbarSwitchSub_;
    QVariantList lastDeadzoneDevices_;
    int slotCount_ = 0;
    QString defaultPadSlotId_;
    int boundSlotCount_ = 0;
    int unboundControllerCount_ = 0;
    int streamingSlotCount_ = 0;
};

} // namespace dish::qml
