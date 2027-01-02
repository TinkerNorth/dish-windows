// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/BindingSetupViewModel.h"

#include "qml/UserNoticeCopy.h"

#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/reducer/SlotOccupancy.h"
#include "qml/RenderTokens.h"
#include "source/store/ControllerTypeStore.h"

#include <utility>

namespace dish::qml {

BindingSetupViewModel::BindingSetupViewModel(BindingSetupPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)) {
    if (ports_.bluetoothRadio != nullptr) {
        bluetoothSub_ = ports_.bluetoothRadio->state().subscribe(
            [this](const source::BluetoothRadioState& radio) {
                if (radio.present != bluetoothPresent_ || radio.enabled != bluetoothEnabled_) {
                    bluetoothPresent_ = radio.present;
                    bluetoothEnabled_ = radio.enabled;
                    emit bluetoothChanged();
                }
            },
            /*emitCurrent=*/true);
        ports_.bluetoothRadio->refresh();
    }
}

BindingSetupViewModel::~BindingSetupViewModel() { bluetoothSub_ = {}; }

QString BindingSetupViewModel::resolveLive(const QString& slotId) const {
    if (!ports_.resolveLiveSlotId) { return slotId; }
    const QString live = ports_.resolveLiveSlotId(slotId);
    return live.isEmpty() ? slotId : live;
}

bool BindingSetupViewModel::isMoonlight(const QString& connectionId) const {
    return ports_.isMoonlightHost && ports_.isMoonlightHost(connectionId);
}

bool BindingSetupViewModel::emulateLoading() const {
    if (!ports_.catalogState) { return false; }
    const auto s = ports_.catalogState();
    return s.isLoading() && !s.hasData();
}

QString BindingSetupViewModel::emulateError() const {
    if (!ports_.catalogState) { return {}; }
    const auto s = ports_.catalogState();
    if (!s.isError() || !s.error.has_value()) { return {}; }
    switch (*s.error) {
    case source::CatalogError::Unreachable:
        return tr("Couldn’t reach the satellite to load controller types.");
    case source::CatalogError::ServerError:
        return tr("The satellite couldn’t provide controller types right now.");
    case source::CatalogError::Malformed:
        return tr("The satellite sent an unreadable controller-type list.");
    }
    return {};
}

bool BindingSetupViewModel::emulateStale() const {
    return ports_.catalogState && ports_.catalogState().stale;
}

CapabilityQueryContext BindingSetupViewModel::makeCapabilityContext(
    const QString& target, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    CapabilityQueryContext ctx;
    ctx.slot = ports_.slotById ? ports_.slotById(target) : nullptr;
    if (ctx.slot != nullptr && ports_.slotHardwareFlags) {
        ctx.hw = ports_.slotHardwareFlags(target);
    }
    ctx.globalMotionOn = !ports_.globalMotionOn || ports_.globalMotionOn();
    ctx.globalRumbleOn = !ports_.globalRumbleOn || ports_.globalRumbleOn();
    ctx.globalTouchpadOn = !ports_.globalTouchpadOn || ports_.globalTouchpadOn();
    ctx.globalLightbarOn = !ports_.globalLightbarOn || ports_.globalLightbarOn();
    ctx.hostKind = hostKind;
    ctx.hostId = hostId;
    ctx.type = type;
    ctx.desiredPath = desiredPath;
    if (hostKind != QLatin1String("moonlight") && hostKind != QLatin1String("bluetooth")) {
        ctx.hostResolved = ports_.hasCatalogFor && ports_.hasCatalogFor(hostId);
        if (ctx.hostResolved && ports_.catalogHostFeatures) {
            ctx.hostFeatures = ports_.catalogHostFeatures(hostId);
        }
        if (ports_.hostControllerAudioFor) {
            ctx.hostAudio = ports_.hostControllerAudioFor(hostId);
        }
        if (ports_.catalogTypeFor) { ctx.typeDto = ports_.catalogTypeFor(hostId, type); }
    }
    ctx.userMotionOn = motionOn;
    ctx.userRumbleOn = rumbleOn;
    ctx.userLightbarOn = !ports_.lightbarEnabledFor || ports_.lightbarEnabledFor(target);
    ctx.userMicOn = micOn;
    ctx.userSpeakerOn = speakerOn;
    ctx.userTouchpadMode = touchpadMode;
    return ctx;
}

QVariantList BindingSetupViewModel::capabilityForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    return buildCapabilityRows(makeCapabilityContext(slotId, type, hostKind, hostId, desiredPath,
                                                     motionOn, rumbleOn, touchpadMode, micOn,
                                                     speakerOn),
                               /*canonical=*/false);
}

QVariantList BindingSetupViewModel::canonicalCapabilityForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    const QString target = resolveLive(slotId);
    return buildCapabilityRows(makeCapabilityContext(target, type, hostKind, hostId, desiredPath,
                                                     motionOn, rumbleOn, touchpadMode, micOn,
                                                     speakerOn),
                               /*canonical=*/true);
}

bool BindingSetupViewModel::isVerifiedModel(const QString& slotId) const {
    const auto* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    return slot != nullptr && slot->verifiedModel;
}

void BindingSetupViewModel::refreshEmulateForHost(const QString& connectionId) {
    if (ports_.refreshCatalogForConnection) { ports_.refreshCatalogForConnection(connectionId); }
}

QVariantList BindingSetupViewModel::emulateTypesForHost(const QString& connectionId) const {
    return ports_.pickableTypesForConnection
               ? buildEmulateTypeRows(ports_.pickableTypesForConnection(connectionId))
               : QVariantList{};
}

int BindingSetupViewModel::emulateCurrentTypeForHost(const QString& connectionId,
                                                     const QString& slotId) const {
    if (!ports_.currentTypeForConnection) { return 0; }
    return ports_.currentTypeForConnection(connectionId, resolveLive(slotId));
}

int BindingSetupViewModel::hostBoundSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return 0; }
    if (isMoonlight(connectionId)) {
        return ports_.moonlightBoundSlotCount ? ports_.moonlightBoundSlotCount(connectionId) : 0;
    }
    return ports_.satelliteOwnSlots ? ports_.satelliteOwnSlots(connectionId) : 0;
}

int BindingSetupViewModel::hostSlotCapacityFor(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return reducer::kDefaultSatelliteMaxControllers; }
    if (isMoonlight(connectionId)) { return reducer::kMoonlightMaxControllers; }
    return ports_.satelliteMaxControllers ? ports_.satelliteMaxControllers(connectionId)
                                          : reducer::kDefaultSatelliteMaxControllers;
}

int BindingSetupViewModel::hostOtherSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty() || isMoonlight(connectionId)) { return 0; }
    return ports_.satelliteOtherSlots ? ports_.satelliteOtherSlots(connectionId) : 0;
}

QString BindingSetupViewModel::displacedSlotName(const QString& connectionId) const {
    if (hostBoundSlotCount(connectionId) < hostSlotCapacityFor(connectionId) || !ports_.allSlots) {
        return {};
    }
    for (const auto& s : ports_.allSlots()) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) {
            return slotDisplayName(s);
        }
    }
    return {};
}

bool BindingSetupViewModel::hasPerPcEmulateMemory(const QString& connectionId,
                                                  const QString& slotId) const {
    if (ports_.typeStore == nullptr || connectionId.isEmpty() || slotId.isEmpty()) { return false; }
    const QString target = resolveLive(slotId);
    if (ports_.typeStore->typeFor(connectionId.toStdString(), target.toStdString()).has_value()) {
        return true;
    }
    return target != slotId &&
           ports_.typeStore->typeFor(connectionId.toStdString(), slotId.toStdString()).has_value();
}

QVariantList BindingSetupViewModel::destinationCandidatesForSlot(const QString& slotId) const {
    QVariantList out;
    const QString target = resolveLive(slotId);
    const auto* slot = ports_.slotById ? ports_.slotById(target) : nullptr;
    const QString boundMoonId =
        ports_.moonlightBoundHostFor ? ports_.moonlightBoundHostFor(target) : QString();
    const QString boundSatId = boundMoonId.isEmpty() && slot != nullptr
                                   ? slot->boundConnectionId.value_or(QString())
                                   : QString();

    if (ports_.satelliteRows) {
        for (const auto& r : ports_.satelliteRows()) {
            const QString id = QString::fromStdString(r.id);
            SatelliteDestinationInput in;
            in.row = r;
            in.ownSlots = hostBoundSlotCount(id);
            in.isOwnBinding = !boundSatId.isEmpty() && boundSatId == id;
            if (!r.boundSlotId.empty()) {
                const QString bId = QString::fromStdString(r.boundSlotId);
                const QString resolvedBound = resolveLive(bId);
                in.boundElsewhere = bId != target && bId != slotId && resolvedBound != target;
            }
            in.emulateType = emulateCurrentTypeForHost(id, target);
            in.hasLastUsed = hasPerPcEmulateMemory(id, target);
            in.hostMic = ports_.satelliteHostMicAvailable && ports_.satelliteHostMicAvailable(id);
            in.displacedSlotName = displacedSlotName(id);
            out.append(buildSatelliteDestinationCandidate(in));
        }
    }

    if (ports_.moonlightHostRows) {
        for (const auto& row : ports_.moonlightHostRows()) {
            MoonlightDestinationInput in;
            in.row = row;
            in.session = moonlightSessionState(row.id, target);
            in.blocksApply = moonlightSessionBlocksApply(row.id, target);
            in.isProblem = moonlightSessionIsProblem(row.id, target);
            in.ownSlots =
                ports_.moonlightBoundSlotCount ? ports_.moonlightBoundSlotCount(row.id) : 0;
            in.isOwnBinding = !boundMoonId.isEmpty() && boundMoonId == row.id;
            in.bindingType = moonlightBindingType(target);
            in.resolvedAutoType = moonlightResolvedAutoType(target);
            in.trust = ports_.moonlightSessionInputs
                           ? tokens::moonlightTrustToken(moonlight::trustFor(
                                 ports_.moonlightSessionInputs(row.id, QString())))
                           : QStringLiteral("notPaired");
            in.runningAppName =
                ports_.moonlightRunningAppName ? ports_.moonlightRunningAppName(row.id) : QString();
            in.refusalMessage =
                ports_.moonlightRefusalMessage ? ports_.moonlightRefusalMessage(row.id) : QString();
            out.append(buildMoonlightDestinationCandidate(in));
        }
    }
    return out;
}

QVariantMap BindingSetupViewModel::smartPreselectionForSlot(const QString& slotId) const {
    const QString target = resolveLive(slotId);
    const auto* slot = ports_.slotById ? ports_.slotById(target) : nullptr;
    SmartPreselectionResultInput in;
    in.boundMoonId =
        ports_.moonlightBoundHostFor ? ports_.moonlightBoundHostFor(target) : QString();
    in.boundSatId = in.boundMoonId.isEmpty() && slot != nullptr
                        ? slot->boundConnectionId.value_or(QString())
                        : QString();
    in.currentlyBound = !in.boundMoonId.isEmpty() || !in.boundSatId.isEmpty();
    in.rawCandidates = destinationCandidatesForSlot(target);
    return buildSmartPreselection(
        in,
        [this, &target](const QString& hostId) {
            return emulateCurrentTypeForHost(hostId, target);
        },
        [this, &target](const QString& hostId) { return hasPerPcEmulateMemory(hostId, target); });
}

QVariantList BindingSetupViewModel::moonlightTypeOptions() const {
    return buildMoonlightTypeOptions();
}

int BindingSetupViewModel::moonlightResolvedAutoType(const QString& slotId) const {
    const QString target = resolveLive(slotId);
    const auto* slot = ports_.slotById ? ports_.slotById(target) : nullptr;
    const bool hasMotion = slot != nullptr && slot->capabilities.hasMotion;
    return moonlight::resolveAutoArrivalType(hasMotion) == moonlight::kPadTypePlayStation
               ? models::kMoonlightDevicePlayStation
               : models::kMoonlightDeviceXbox;
}

int BindingSetupViewModel::moonlightBindingType(const QString& slotId) const {
    const QString target = resolveLive(slotId);
    if (!ports_.moonlightBinding) { return models::kMoonlightDeviceAuto; }
    const auto stored = ports_.moonlightBinding(target);
    return stored.has_value() ? stored->controllerType : models::kMoonlightDeviceAuto;
}

int BindingSetupViewModel::moonlightDeviceType(const QString& id) const {
    if (ports_.moonlightHostRows) {
        for (const auto& row : ports_.moonlightHostRows()) {
            if (row.id == id) { return row.deviceType; }
        }
    }
    return models::kMoonlightDeviceAuto;
}

int BindingSetupViewModel::moonlightBoundSlotCount(const QString& id) const {
    return ports_.moonlightBoundSlotCount ? ports_.moonlightBoundSlotCount(id) : 0;
}

QString BindingSetupViewModel::moonlightRunningAppName(const QString& id) const {
    return ports_.moonlightRunningAppName ? ports_.moonlightRunningAppName(id) : QString();
}

QString BindingSetupViewModel::moonlightRefusalMessage(const QString& id) const {
    return ports_.moonlightRefusalMessage ? ports_.moonlightRefusalMessage(id) : QString();
}

QString BindingSetupViewModel::moonlightSessionState(const QString& id,
                                                     const QString& slotId) const {
    if (!ports_.moonlightSessionInputs) { return QStringLiteral("notPaired"); }
    return tokens::moonlightSessionToken(
        moonlight::sessionUiState(ports_.moonlightSessionInputs(id, slotId)));
}

bool BindingSetupViewModel::moonlightSessionBlocksApply(const QString& id,
                                                        const QString& slotId) const {
    if (!ports_.moonlightSessionInputs) { return false; }
    return moonlight::sessionUiBlocksApply(
        moonlight::sessionUiState(ports_.moonlightSessionInputs(id, slotId)));
}

bool BindingSetupViewModel::moonlightSessionIsProblem(const QString& id,
                                                      const QString& slotId) const {
    if (!ports_.moonlightSessionInputs) { return false; }
    return moonlight::sessionUiIsProblem(
        moonlight::sessionUiState(ports_.moonlightSessionInputs(id, slotId)));
}

void BindingSetupViewModel::refreshBluetoothState() {
    if (ports_.bluetoothRadio != nullptr) { ports_.bluetoothRadio->refresh(); }
}

void BindingSetupViewModel::openBluetoothSettings() {
    if (ports_.openExternalUrl) { ports_.openExternalUrl(QStringLiteral("ms-settings:bluetooth")); }
}

} // namespace dish::qml
