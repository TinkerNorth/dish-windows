// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ControllersViewModel.h"

#include "Models/CoreAdapters.h"
#include "app/FeatureSettings.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/PathChoice.h"
#include "qml/AppSettingsMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/ControllerCardMaps.h"
#include "qml/HomeCards.h"
#include "qml/RenderTokens.h"
#include "repository/DeadzoneRepository.h"
#include "source/store/AudioEnabledStore.h"
#include "source/store/ControllerTypeStore.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/store/SlotSwitches.h"
#include "source/store/TouchpadModeStore.h"
#include "source/usb/UsbGamepadManager.h"

#include <utility>

namespace dish::qml {

namespace {

template <typename Store, typename KeyFn>
bool readSwitch(const Store* store, const QString& slotId, const QString& live, KeyFn&& key) {
    return (store == nullptr || slotId.isEmpty())
               ? Store::kDefaultEnabled
               : store->isEnabled(key(live.isEmpty() ? slotId : live));
}

template <typename Store, typename KeyFn>
void writeSwitch(Store* store, const QString& slotId, const QString& live, bool on, KeyFn&& key) {
    if (store == nullptr || slotId.isEmpty()) { return; }
    const QString target = live.isEmpty() ? slotId : live;
    store->setEnabled(key(target), on);
    if (target != slotId) { store->setEnabled(key(slotId), on); }
}

const auto kStdKey = [](const QString& s) { return s.toStdString(); };
const auto kQtKey = [](const QString& s) { return s; };

} // namespace

ControllersViewModel::ControllersViewModel(ControllersPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)), slotModel_(this),
      captureMode_(
          [this](bool enabled) {
              if (ports_.setInputCaptureEnabled) { ports_.setInputCaptureEnabled(enabled); }
          },
          this) {
    QObject::connect(&captureMode_, &composer::CaptureModeCoordinator::rawInputCaptured, this,
                     &ControllersViewModel::rawInputCaptured);
    if (ports_.featureSettings != nullptr) {
        QObject::connect(ports_.featureSettings, &FeatureSettings::changed, this, [this] {
            emit lightbarChanged();
            emit forwardedFeaturesChanged();
        });
    }
    if (ports_.lightbarStore != nullptr) {
        lightbarSwitchSub_ = ports_.lightbarStore->state().subscribe(
            [this](const source::LightbarEnabledMap&) {
                emit lightbarChanged();
                emit forwardedFeaturesChanged();
            },
            false);
    }
}

ControllersViewModel::~ControllersViewModel() { lightbarSwitchSub_ = {}; }

void ControllersViewModel::publishSlotCounts(const QList<models::ControllerSlot>& slotList) {
    const auto c = computeSlotCounts(slotList, ports_.moonlight);
    slotCount_ = c.slotCount;
    defaultPadSlotId_ = c.defaultPadSlotId;
    boundSlotCount_ = c.boundSlotCount;
    unboundControllerCount_ = c.unboundControllerCount;
    streamingSlotCount_ = c.streamingSlotCount;
}

void ControllersViewModel::onModelStateChanged(
    const QList<models::ControllerSlot>& slotList,
    const QList<models::ConnectionSummary>& connections) {
    syncKnownSlotIdentities(connections);
    publishSlotCounts(slotList);
    slotModel_.setState(slotList);
    emitDeadzonesIfChanged();
    reattachMoonlightBindings();
    emit stateChanged();
}

void ControllersViewModel::onSlotRatesChanged(const QList<models::ControllerSlot>& slotList) {
    slotModel_.setState(slotList);
    emit slotRatesChanged();
}

void ControllersViewModel::onSatelliteRowsChanged(
    const std::vector<composer::ConnectionRow>& rows) {
    slotModel_.setConnectionRows(rows);
}

void ControllersViewModel::onMoonlightChanged(bool alwaysEmitState) {
    const int prevBound = boundSlotCount_;
    const int prevUnbound = unboundControllerCount_;
    if (ports_.allSlots) { publishSlotCounts(ports_.allSlots()); }
    if (alwaysEmitState || boundSlotCount_ != prevBound || unboundControllerCount_ != prevUnbound) {
        emit stateChanged();
    }
}

void ControllersViewModel::onRawJoystickInput(const QString& deviceId, int kind, int index,
                                              int value) {
    captureMode_.onRawJoystickInput(deviceId, kind, index, value);
}

void ControllersViewModel::emitDeadzonesIfChanged() {
    const QVariantList next = deadzoneDevices();
    if (next == lastDeadzoneDevices_) { return; }
    lastDeadzoneDevices_ = next;
    emit deadzonesChanged();
}

bool ControllersViewModel::lightbarFollowGame() const {
    return ports_.featureSettings != nullptr &&
           ports_.featureSettings->lightbarMode() == LightbarMode::FollowGame;
}

void ControllersViewModel::setLightbarFollowGame(bool followGame) {
    if (ports_.featureSettings == nullptr) { return; }
    ports_.featureSettings->setLightbarMode(followGame ? LightbarMode::FollowGame
                                                       : LightbarMode::Off);
    emit lightbarChanged();
    emit forwardedFeaturesChanged();
}

bool ControllersViewModel::motionForwardingEnabled() const {
    return ports_.featureSettings != nullptr && ports_.featureSettings->motionForwardingEnabled();
}

void ControllersViewModel::setMotionForwardingEnabled(bool enabled) {
    if (ports_.featureSettings != nullptr) {
        ports_.featureSettings->setMotionForwardingEnabled(enabled);
    }
}

bool ControllersViewModel::rumbleForwardingEnabled() const {
    return ports_.featureSettings != nullptr && ports_.featureSettings->rumbleForwardingEnabled();
}

void ControllersViewModel::setRumbleForwardingEnabled(bool enabled) {
    if (ports_.featureSettings != nullptr) {
        ports_.featureSettings->setRumbleForwardingEnabled(enabled);
    }
}

bool ControllersViewModel::touchpadForwardingEnabled() const {
    return ports_.featureSettings != nullptr && ports_.featureSettings->touchpadForwardingEnabled();
}

void ControllersViewModel::setTouchpadForwardingEnabled(bool enabled) {
    if (ports_.featureSettings != nullptr) {
        ports_.featureSettings->setTouchpadForwardingEnabled(enabled);
    }
}

void ControllersViewModel::bindSlot(const QString& slotId, const QString& connectionId) {
    if (ports_.bindSatellite) { ports_.bindSatellite(slotId, connectionId); }
}

void ControllersViewModel::setControllerType(const QString& slotId, int type) {
    if (ports_.setSlotControllerType) { ports_.setSlotControllerType(slotId, type); }
}

void ControllersViewModel::unbindSlot(const QString& slotId) {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    if (ports_.moonlight != nullptr) {
        if (!ports_.moonlight->boundHostFor(target).isEmpty()) {
            ports_.moonlight->unbindSlot(target);
        }
        ports_.moonlight->forgetBinding(target);
    }
    if (ports_.unbindSatellite) { ports_.unbindSatellite(target); }
    if (target != slotId) {
        if (ports_.moonlight != nullptr) { ports_.moonlight->forgetBinding(slotId); }
        if (ports_.unbindSatellite) { ports_.unbindSatellite(slotId); }
    }
}

QString ControllersViewModel::bindMoonlightSlot(const QString& slotId, const QString& hostId,
                                                int controllerType) {
    if (ports_.moonlight == nullptr) { return QStringLiteral("hostGone"); }
    const models::ControllerSlot* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    const MoonlightPadFacts pad = moonlightPadFactsOf(slot);
    return tokens::moonlightBindOutcomeToken(
        ports_.moonlight->bindSlot(slotId, hostId, controllerType, pad.rumble, pad.motion,
                                   pad.touchpad, pad.battery, pad.lightbar));
}

QString ControllersViewModel::applyMoonlightBinding(const QString& slotId, const QString& hostId,
                                                    int type) {
    if (ports_.unbindSatellite) { ports_.unbindSatellite(slotId); }
    if (ports_.moonlight == nullptr) { return QStringLiteral("hostGone"); }
    models::MoonlightBinding binding;
    binding.slotId = slotId;
    binding.hostId = hostId;
    binding.controllerType = type;
    if (ports_.slotById) {
        if (const auto* slot = ports_.slotById(slotId)) { binding.padIdentity = slot->padIdentity; }
    }
    ports_.moonlight->rememberBinding(binding);
    return bindMoonlightSlot(slotId, hostId, type);
}

void ControllersViewModel::reattachMoonlightBindings() {
    if (ports_.moonlight == nullptr || !ports_.allSlots) { return; }
    applyMoonlightReattachments(
        ports_.moonlight, ports_.allSlots(),
        [this](const QString& slotId, const QString& hostId, int type) {
            return bindMoonlightSlot(slotId, hostId, type);
        },
        [this](const QString& slotId, const QString& message) {
            ports_.postActionToast(message, QStringLiteral("success"), tr("Undo"),
                                   [this, slotId] { unbindSlot(slotId); });
        });
}

std::vector<reducer::SlotIdentityEntry> ControllersViewModel::buildSlotIdentities() const {
    if (!ports_.allSlots) { return {}; }
    const auto devices = ports_.bridge != nullptr ? ports_.bridge->devices()
                                                  : QList<input::SDLGamepadBridge::Device>{};
    return buildSlotIdentityList(ports_.allSlots(), devices, ports_.moonlight);
}

std::optional<reducer::SlotIdentityEntry>
ControllersViewModel::resolveKnownSlotTarget(const QString& slotId) const {
    if (const auto known = slotTracker_.findKnown(slotId.toStdString()); known.has_value()) {
        return known;
    }
    return ports_.bridge != nullptr ? resolveBridgeSlotIdentity(ports_.bridge->devices(), slotId)
                                    : std::nullopt;
}

QString ControllersViewModel::resolveLiveSlotIdInternal(const QString& slotId, bool requireBindable,
                                                        bool preferDirectTwin) const {
    if (slotId.isEmpty()) { return {}; }
    return slotTracker_.resolveLiveSlotId(slotId, buildSlotIdentities(),
                                          resolveKnownSlotTarget(slotId), requireBindable,
                                          preferDirectTwin);
}

QString ControllersViewModel::resolveLiveSlotId(const QString& slotId) const {
    return resolveLiveSlotIdInternal(slotId, /*requireBindable=*/false, /*preferDirectTwin=*/false);
}

QString ControllersViewModel::resolveSlotIdForBind(const QString& slotId) const {
    return resolveLiveSlotIdInternal(slotId, /*requireBindable=*/true, /*preferDirectTwin=*/true);
}

void ControllersViewModel::syncKnownSlotIdentities(
    const QList<models::ConnectionSummary>& connections) {
    const auto migrations = slotTracker_.sync(buildSlotIdentities());
    if (migrations.empty()) { return; }
    const bool hasSwitches = ports_.motionStore != nullptr && ports_.rumbleStore != nullptr &&
                             ports_.lightbarStore != nullptr && ports_.micStore != nullptr &&
                             ports_.speakerStore != nullptr;
    for (const auto& m : migrations) {
        if (m.wasUnbound && hasSwitches) {
            source::carrySlotSwitches({*ports_.motionStore, *ports_.rumbleStore,
                                       *ports_.lightbarStore, *ports_.micStore,
                                       *ports_.speakerStore},
                                      m.fromId, m.toId);
        }
        if (ports_.typeStore == nullptr) { continue; }
        for (const auto& conn : connections) {
            const std::string cid = conn.id.toStdString();
            if (const auto saved = ports_.typeStore->typeFor(cid, m.fromId)) {
                ports_.typeStore->setType(cid, m.toId, *saved);
            }
        }
    }
}

void ControllersViewModel::setSlotPath(const QString& slotId, const QString& choice) {
    if (ports_.usbManager == nullptr) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const auto devices = ports_.bridge != nullptr ? ports_.bridge->devices()
                                                  : QList<input::SDLGamepadBridge::Device>{};
    auto vp = resolveSlotVidPid(devices, live.isEmpty() ? slotId : live);
    if (!vp.has_value()) {
        if (const auto k = resolveKnownSlotTarget(slotId);
            k.has_value() && (k->vendorId != 0 || k->productId != 0)) {
            vp = std::make_pair(k->vendorId, k->productId);
        }
    }
    if (!vp.has_value()) { return; }
    if (choice == QLatin1String("auto")) {
        ports_.usbManager->clearChoice(vp->first, vp->second);
    } else if (choice == QLatin1String("direct") || choice == QLatin1String("standard")) {
        ports_.usbManager->setPathChoice(vp->first, vp->second,
                                         choice == QLatin1String("direct")
                                             ? reducer::PathChoice::Direct
                                             : reducer::PathChoice::Standard);
    }
}

QVariantList ControllersViewModel::deadzoneDevices() const {
    return deadzoneDeviceRows(ports_.bridge, ports_.deadzoneRepo, ports_.motionStore);
}

void ControllersViewModel::setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat) {
    const input::deadzone::Deadzones dz{static_cast<std::int16_t>(stickFlat),
                                        static_cast<std::uint8_t>(triggerFlat)};
    if (ports_.deadzoneRepo != nullptr) { ports_.deadzoneRepo->setDeadzones(deviceId, dz); }
    if (ports_.applyDeadzones) { ports_.applyDeadzones(deviceId, dz); }
    emitDeadzonesIfChanged();
}

void ControllersViewModel::setMotionEnabled(const QString& deviceId, bool enabled) {
    writeSwitch(ports_.motionStore, deviceId, resolveLiveSlotId(deviceId), enabled, kStdKey);
    emitDeadzonesIfChanged();
}

QVariantMap ControllersViewModel::slotRemap(const QString& slotId) const {
    if (!ports_.remapFor || ports_.bridge == nullptr) { return {}; }
    const auto vidPid = resolveSlotVidPid(ports_.bridge->devices(), slotId);
    return vidPid.has_value() ? buildSlotRemapMap(ports_.remapFor(vidPid->first, vidPid->second))
                              : QVariantMap{};
}

void ControllersViewModel::assignSlotInput(const QString& slotId, const QString& target, int kind,
                                           int index) {
    if (!ports_.remapFor || !ports_.setJoystickRemap || ports_.bridge == nullptr) { return; }
    const auto vidPid = resolveSlotVidPid(ports_.bridge->devices(), slotId);
    const auto tgt = remapTargetFromString(target);
    if (!vidPid.has_value() || !tgt.has_value()) { return; }
    ports_.setJoystickRemap(
        vidPid->first, vidPid->second,
        input::withAssignment(ports_.remapFor(vidPid->first, vidPid->second), *tgt, kind, index));
}

void ControllersViewModel::setSlotInvert(const QString& slotId, const QString& which, bool on) {
    if (!ports_.remapFor || !ports_.setJoystickRemap || ports_.bridge == nullptr) { return; }
    const auto vidPid = resolveSlotVidPid(ports_.bridge->devices(), slotId);
    if (!vidPid.has_value()) { return; }
    const std::optional<input::InvertTarget> inv =
        which == QLatin1String("leftY")    ? std::optional(input::InvertTarget::LeftY)
        : which == QLatin1String("rightY") ? std::optional(input::InvertTarget::RightY)
                                           : std::nullopt;
    if (!inv.has_value()) { return; }
    ports_.setJoystickRemap(
        vidPid->first, vidPid->second,
        input::withInvert(ports_.remapFor(vidPid->first, vidPid->second), *inv, on));
}

void ControllersViewModel::resetSlotRemap(const QString& slotId) {
    if (!ports_.clearJoystickRemap || ports_.bridge == nullptr) { return; }
    if (const auto vidPid = resolveSlotVidPid(ports_.bridge->devices(), slotId)) {
        ports_.clearJoystickRemap(vidPid->first, vidPid->second);
    }
}

void ControllersViewModel::startInputCapture(const QString& slotId) {
    captureMode_.startCapture(slotId);
    if (ports_.onCaptureStateChanged) { ports_.onCaptureStateChanged(); }
}

void ControllersViewModel::stopInputCapture() {
    captureMode_.stopCapture();
    if (ports_.onCaptureStateChanged) { ports_.onCaptureStateChanged(); }
}

int ControllersViewModel::countDirectProblemsForSlot(const models::ControllerSlot& slot,
                                                     const QString& hostKind, const QString& hostId,
                                                     int type) const {
    if (slot.bluetooth || !slot.pathSupported || slot.usbDirect || hostId.isEmpty() ||
        !ports_.canonicalCapabilityForCandidate) {
        return 0;
    }
    const QString modeStr = touchpadModeFor(hostId);
    const int tpMode = steamTrackpadsFor(slot.id) != QLatin1String("none")
                           ? trackpadPickDraftModeFor(slot.id)
                           : (modeStr == QLatin1String("off")     ? 0
                              : modeStr == QLatin1String("mouse") ? 2
                                                                  : 1);
    const auto query = [&](const QString& path) {
        return ports_.canonicalCapabilityForCandidate(
            slot.id, type, hostKind, hostId, path, motionEnabledFor(slot.id),
            rumbleEnabledFor(slot.id), tpMode, micEnabledFor(slot.id), speakerEnabledFor(slot.id));
    };
    return countDirectLinkProblems(query(QStringLiteral("standard")),
                                   query(QStringLiteral("direct")));
}

QVariantMap ControllersViewModel::bindingRates(const QString& slotId) const {
    const auto* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    return slot != nullptr ? buildBindingRates(*slot) : QVariantMap{};
}

QVariantList ControllersViewModel::bindingCards() const {
    if (!ports_.allSlots) { return {}; }
    return buildAllBindingCards(
        {ports_.allSlots(),
         ports_.satelliteRows ? ports_.satelliteRows() : std::vector<composer::ConnectionRow>{},
         ports_.moonlight, ports_.wifiConnection, ports_.moonlightSessionState,
         ports_.moonlightBindingType, ports_.currentTypeForSlot, ports_.pickableTypesForConnection,
         [this](const QString& cid) { return touchpadModeFor(cid); },
         [this](const models::ControllerSlot& s, const QString& k, const QString& hid, int t) {
             return countDirectProblemsForSlot(s, k, hid, t);
         }});
}

QVariantList ControllersViewModel::controllerCards() const {
    if (!ports_.allSlots) { return {}; }
    return buildAllControllerCards(
        {ports_.allSlots(),
         ports_.satelliteRows ? ports_.satelliteRows() : std::vector<composer::ConnectionRow>{},
         ports_.moonlight, ports_.slotHardwareFlags, ports_.moonlightSessionState,
         ports_.currentTypeForSlot,
         [this](const models::ControllerSlot& s, const QString& k, const QString& hid, int t) {
             return countDirectProblemsForSlot(s, k, hid, t);
         }});
}

QVariantMap ControllersViewModel::slotDetail(const QString& slotId) const {
    const QString liveId = resolveLiveSlotId(slotId);
    const auto* slot =
        ports_.slotById ? ports_.slotById(liveId.isEmpty() ? slotId : liveId) : nullptr;
    if (slot == nullptr) { return {}; }
    const auto hw =
        ports_.slotHardwareFlags ? ports_.slotHardwareFlags(slot->id) : CapabilityHardwareFlags{};
    const QString moonHost =
        ports_.moonlight != nullptr ? ports_.moonlight->boundHostFor(slot->id) : QString();
    const QString boundId =
        !moonHost.isEmpty() ? moonHost : slot->boundConnectionId.value_or(QString());
    return buildSlotDetailFor(
        *slot, ports_.moonlight, hw, ports_.moonlightSessionState, steamTrackpadsFor(slot->id),
        trackpadPickFor(slot->id), trackpadPickChoicesFor(slot->id),
        boundId.isEmpty() ? QStringLiteral("pad") : touchpadModeFor(boundId),
        motionEnabledFor(slot->id), rumbleEnabledFor(slot->id), lightbarEnabledFor(slot->id),
        micEnabledFor(slot->id), speakerEnabledFor(slot->id));
}

QString ControllersViewModel::slotPathPhase(const QString& slotId) const {
    const QString liveId = resolveLiveSlotId(slotId);
    const auto* slot =
        ports_.slotById ? ports_.slotById(liveId.isEmpty() ? slotId : liveId) : nullptr;
    return slot != nullptr ? tokens::pathPhaseToken(slot->pathPhase) : QStringLiteral("routed");
}

QVariantMap ControllersViewModel::bindingFeatures(const QString& slotId) const {
    const auto* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    if (slot == nullptr || !ports_.canonicalCapabilityForCandidate) { return {}; }
    const QString moon =
        ports_.moonlight != nullptr ? ports_.moonlight->boundHostFor(slotId) : QString();
    const bool isMoon = !moon.isEmpty();
    const QString hostId = isMoon ? moon : slot->boundConnectionId.value_or(QString());
    if (hostId.isEmpty()) { return {}; }
    const QString kind = isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    const int type = isMoon ? (ports_.moonlightBindingType ? ports_.moonlightBindingType(slotId)
                                                           : models::kMoonlightDeviceAuto)
                            : (ports_.currentTypeForSlot ? ports_.currentTypeForSlot(slotId) : 0);
    const QString path = slot->usbDirect ? QStringLiteral("direct") : QStringLiteral("standard");
    const int touchpad = touchpadRoutingFor(slotId) == QLatin1String("pad") ? 1 : 0;
    const auto rows = ports_.canonicalCapabilityForCandidate(
        slotId, type, kind, hostId, path, motionEnabledFor(slotId), rumbleEnabledFor(slotId),
        touchpad, micEnabledFor(slotId), speakerEnabledFor(slotId));
    return activeDirections(rows, slot->micArmed && !slot->micMuted);
}

QVariantList ControllersViewModel::controllerContextMenuItems(bool connected, bool bound,
                                                              bool bindable, bool registering,
                                                              bool pathSupported,
                                                              bool directDesired,
                                                              bool claimInProgress) const {
    return buildControllerContextMenuItems(connected, bound, bindable, registering, pathSupported,
                                           directDesired, claimInProgress);
}

QVariantList ControllersViewModel::bindingContextMenuItems(const QString& fixToken) const {
    return buildBindingContextMenuItems(fixToken);
}

QString ControllersViewModel::touchpadModeFor(const QString& connectionId) const {
    const auto pick = ports_.touchpadModeStore != nullptr
                          ? ports_.touchpadModeStore->modeFor(connectionId.toStdString())
                          : std::nullopt;
    const bool hostAdvertisesMouse =
        ports_.catalogHostFeatures &&
        reducer::hostAdvertisesMouseControl(ports_.catalogHostFeatures(connectionId));
    return touchpadChoiceForPick(pick, reducer::mouseModeAvailable(hostAdvertisesMouse));
}

void ControllersViewModel::setTouchpadMode(const QString& connectionId, const QString& mode) {
    if (ports_.touchpadModeStore == nullptr || connectionId.isEmpty()) { return; }
    if (const auto pick = touchpadPickForChoice(mode); pick.has_value()) {
        ports_.touchpadModeStore->setMode(connectionId.toStdString(), *pick);
    }
}

QString ControllersViewModel::touchpadRoutingFor(const QString& slotId) const {
    const bool boundSat = ports_.satelliteBindings && ports_.satelliteBindings().contains(slotId);
    const auto moonBinding =
        ports_.moonlight != nullptr ? ports_.moonlight->binding(slotId) : std::nullopt;
    if (boundSat || !moonBinding.has_value()) {
        const std::uint8_t mode =
            ports_.declaredTouchpadMode ? ports_.declaredTouchpadMode(slotId) : 0U;
        return touchpadChoiceForMode(mode);
    }
    const auto hostPick = ports_.touchpadModeStore != nullptr
                              ? ports_.touchpadModeStore->modeFor(moonBinding->hostId.toStdString())
                              : std::nullopt;
    const auto* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    return moonlightTouchpadRoutingOf(slot, moonBinding->controllerType, hostPick);
}

QString ControllersViewModel::steamTrackpadsFor(const QString& slotId) const {
    if (!ports_.steamTrackpads) { return QStringLiteral("none"); }
    const QString live = resolveLiveSlotId(slotId);
    return steamTrackpadsToken(ports_.steamTrackpads(live.isEmpty() ? slotId : live));
}

QString ControllersViewModel::trackpadPickFor(const QString& slotId) const {
    if (!ports_.trackpadPick) { return QStringLiteral("pad"); }
    const QString live = resolveLiveSlotId(slotId);
    return trackpadPickToken(ports_.trackpadPick(live.isEmpty() ? slotId : live));
}

QStringList ControllersViewModel::trackpadPickChoicesFor(const QString& slotId) const {
    if (!ports_.steamTrackpads) { return {}; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const QString cid =
        ports_.satelliteBindings ? ports_.satelliteBindings().value(target) : QString();
    const bool hostAdvertisesMouse =
        ports_.catalogHostFeatures &&
        reducer::hostAdvertisesMouseControl(ports_.catalogHostFeatures(cid));
    return trackpadPickTokens(reducer::offeredTrackpadPicks(
        ports_.steamTrackpads(target), reducer::mouseModeAvailable(hostAdvertisesMouse)));
}

int ControllersViewModel::trackpadPickDraftModeFor(const QString& slotId) const {
    if (!ports_.trackpadPick) { return 1; }
    const QString live = resolveLiveSlotId(slotId);
    return trackpadPickDraftMode(ports_.trackpadPick(live.isEmpty() ? slotId : live));
}

void ControllersViewModel::setTrackpadPick(const QString& slotId, const QString& pick) {
    if (slotId.isEmpty() || !ports_.setSlotTrackpadPick) { return; }
    const QString live = resolveLiveSlotId(slotId);
    ports_.setSlotTrackpadPick(live.isEmpty() ? slotId : live, pick.toStdString());
}

bool ControllersViewModel::motionEnabledFor(const QString& slotId) const {
    return readSwitch(ports_.motionStore, slotId, resolveLiveSlotId(slotId), kStdKey);
}
bool ControllersViewModel::rumbleEnabledFor(const QString& slotId) const {
    return readSwitch(ports_.rumbleStore, slotId, resolveLiveSlotId(slotId), kQtKey);
}
void ControllersViewModel::setRumbleEnabled(const QString& slotId, bool on) {
    writeSwitch(ports_.rumbleStore, slotId, resolveLiveSlotId(slotId), on, kQtKey);
}
bool ControllersViewModel::lightbarEnabledFor(const QString& slotId) const {
    return readSwitch(ports_.lightbarStore, slotId, resolveLiveSlotId(slotId), kQtKey);
}
void ControllersViewModel::setLightbarEnabled(const QString& slotId, bool on) {
    writeSwitch(ports_.lightbarStore, slotId, resolveLiveSlotId(slotId), on, kQtKey);
}
bool ControllersViewModel::micEnabledFor(const QString& slotId) const {
    return readSwitch(ports_.micStore, slotId, resolveLiveSlotId(slotId), kStdKey);
}
void ControllersViewModel::setMicEnabled(const QString& slotId, bool on) {
    writeSwitch(ports_.micStore, slotId, resolveLiveSlotId(slotId), on, kStdKey);
}
bool ControllersViewModel::speakerEnabledFor(const QString& slotId) const {
    return readSwitch(ports_.speakerStore, slotId, resolveLiveSlotId(slotId), kStdKey);
}
void ControllersViewModel::setSpeakerEnabled(const QString& slotId, bool on) {
    writeSwitch(ports_.speakerStore, slotId, resolveLiveSlotId(slotId), on, kStdKey);
}

void ControllersViewModel::toggleSlotMicMute(const QString& slotId) {
    if (!slotId.isEmpty() && ports_.toggleSlotMicMute) { ports_.toggleSlotMicMute(slotId); }
}

void ControllersViewModel::toggleAllMics() {
    if (ports_.toggleAllMics) { ports_.toggleAllMics(); }
}

QString ControllersViewModel::micIndicator() const {
    return ports_.micIndicatorState ? tokens::micIndicatorToken(ports_.micIndicatorState())
                                    : QStringLiteral("hidden");
}

} // namespace dish::qml
