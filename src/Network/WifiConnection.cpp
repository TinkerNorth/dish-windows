// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "WifiConnection.h"

#include "Network/ClientReaper.h"

#include "core/reducer/Reconcile.h"

#include <QSignalBlocker>

#include <cmath>

namespace dish::net {

namespace {

// What every descriptor advertises. CAP_RUMBLE, CAP_MOTION, CAP_LIGHTBAR and
// the protocol-2 CAP_TRIGGER_EFFECTS / CAP_PLAYER_LEDS are folded in
// per-controller instead: motion from the slot's own hardware, and every
// actuator from the path that would carry it (core/reducer/FeedbackRouting.h).
constexpr std::uint16_t kBaseCaps = SatelliteClient::kCapAnalogTriggers;

} // namespace

WifiConnection::WifiConnection(QString id, models::DiscoveredServer server, QObject* parent)
    : QObject(parent), id_(std::move(id)), server_(std::move(server)) {}

WifiConnection::~WifiConnection() {
    // The teardown is what matters here; the announcement never does. Emitting
    // `changed` from a destructor invites every listener to call straight back
    // into an object that is already half-gone, and at app exit their own
    // collaborators may be gone too: ~WifiConnectionManager runs from
    // ~QObject's deleteChildren, i.e. AFTER every AppModel member — including
    // the ConnectionStore that ConnectionHub::rebuild() reads through when it
    // hears poolChanged. That was an access violation on every exit.
    //
    // The manager's own teardown loop blocks the signal case by case, but it
    // only sees the connections still in its map: a forget() has already
    // `take`n its connection out and left it on deleteLater, and any future
    // caller could do the same. Blocking here covers the whole class, at the
    // one place that knows the object is dying.
    const QSignalBlocker block(this);
    markDisconnected();
}

void WifiConnection::updateServer(const models::DiscoveredServer& s) {
    server_ = s;
    emit changed();
}

void WifiConnection::markConnecting() {
    if (state_ == SessionState::Live) { return; }
    ++sessionRevision_;
    serverBusy_ = false;
    identityChanged_ = false;
    applyBackendUnavailable_ = false;
    ackBackendAvailable_ = -1;
    ackActiveControllers_ = -1;
    lastCloseReason_.reset();
    state_ = SessionState::Linking;
    emit changed();
}

void WifiConnection::adoptRenewal(int epoch) {
    ++sessionRevision_;
    lastAppliedEpoch_ = epoch;
    // setConnectionParams cleared the client's old heartbeat. Retire the
    // corresponding poll cache before publishing the new apply results.
    ackBackendAvailable_ = -1;
    ackActiveControllers_ = -1;
    otherSlots_ = 0;
    pointerRefused_ = false;
    emit telemetryChanged();
}

void WifiConnection::setMouseControlGrant(bool granted, const QString& reason) {
    if (mouseControlGranted_ == granted && mouseControlReason_ == reason) { return; }
    mouseControlGranted_ = granted;
    mouseControlReason_ = reason;
    emit changed();
}

void WifiConnection::setScreenGrant(bool asked, bool granted, const QString& reason) {
    const bool moved =
        screenGrantAsked_ != asked || screenGranted_ != granted || screenDenyReason_ != reason;
    screenGrantAsked_ = asked;
    screenGranted_ = granted;
    screenDenyReason_ = reason;
    if (auto c = clientRef_.get()) {
        c->setScreenHeartbeatEpoch(screenGranted_, lastReadScreenEpoch_);
    }
    if (!moved) { return; }
    emit screenGrantChanged();
    emit changed();
}

void WifiConnection::noteScreenEpochRead(std::uint32_t epoch) {
    lastReadScreenEpoch_ = epoch;
    if (auto c = clientRef_.get()) {
        c->setScreenHeartbeatEpoch(screenGranted_, lastReadScreenEpoch_);
    }
}

void WifiConnection::setMaxControllers(int maxControllers) {
    const int clamped = reducer::clampSatelliteSlotCapacity(maxControllers);
    if (maxControllers_ == clamped) { return; }
    maxControllers_ = clamped;
    emit changed();
}

void WifiConnection::setServerBusy(bool busy) {
    if (serverBusy_ == busy) { return; }
    serverBusy_ = busy;
    emit changed();
}

void WifiConnection::setIdentityChanged(bool identityChanged) {
    if (identityChanged_ == identityChanged) { return; }
    identityChanged_ = identityChanged;
    emit changed();
}

void WifiConnection::setBackendAvailable(std::optional<bool> available) {
    if (capsBackendAvailable_ == available) { return; }
    capsBackendAvailable_ = available;
    emit changed();
}

void WifiConnection::setLastCapabilities(const models::CapabilitiesDto& caps) {
    lastCapabilities_ = caps;
    const bool prevScreenSupported = hostScreenSupported_;
    const bool prevSoundSupported = hostSoundSupported_;
    const bool detailChanged =
        (caps.hasHostScreen ? caps.hostScreenDetail : models::HostScreenCapabilitiesDto{}) !=
            hostScreenDetail_ ||
        (caps.hasHostSound ? caps.hostSoundDetail : models::HostSoundCapabilitiesDto{}) !=
            hostSoundDetail_;

    hostScreenSupported_ = caps.hasHostScreen && caps.hostScreen.supported;
    hostScreenAvailable_ = caps.hasHostScreen ? caps.hostScreen.available : std::nullopt;
    hostSoundSupported_ = caps.hasHostSound && caps.hostSound.supported;
    hostSoundAvailable_ = caps.hasHostSound ? caps.hostSound.available : std::nullopt;
    hostScreenDetail_ =
        caps.hasHostScreen ? caps.hostScreenDetail : models::HostScreenCapabilitiesDto{};
    hostSoundDetail_ =
        caps.hasHostSound ? caps.hostSoundDetail : models::HostSoundCapabilitiesDto{};

    bool emitted = false;
    if (caps.capabilitiesBackendAvailable.has_value()) {
        if (capsBackendAvailable_ != caps.capabilitiesBackendAvailable) { emitted = true; }
        setBackendAvailable(caps.capabilitiesBackendAvailable);
    } else if (!caps.backendId.isEmpty()) {
        if (capsBackendAvailable_ != std::optional<bool>(caps.backendAvailable)) { emitted = true; }
        setBackendAvailable(caps.backendAvailable);
    }
    if (!emitted && (detailChanged || prevScreenSupported != hostScreenSupported_ ||
                     prevSoundSupported != hostSoundSupported_)) {
        emit changed();
    }
}

void WifiConnection::setLastCloseReason(std::optional<std::uint8_t> reason) {
    if (lastCloseReason_ == reason) { return; }
    lastCloseReason_ = reason;
    emit changed();
}

models::ControllerDescriptor WifiConnection::descriptorOf(const SlotBinding& b) const {
    models::ControllerDescriptor d;
    d.ctrlIdx = b.controllerIndex;
    d.type = static_cast<std::uint8_t>(b.controllerType);
    std::uint16_t caps = kBaseCaps;
    caps = SatelliteClient::withRumbleCapability(caps, b.hasRumble);
    caps = SatelliteClient::withMotionCapability(caps, b.hasMotion);
    caps = SatelliteClient::withLightbarCapability(caps, b.hasLightbar);
    caps = SatelliteClient::withTriggerEffectsCapability(caps, b.hasTriggerEffects);
    caps = SatelliteClient::withPlayerLedsCapability(caps, b.hasPlayerLeds);
    caps = SatelliteClient::withMicCapability(caps, b.hasMic);
    caps = SatelliteClient::withSpeakerCapability(caps, b.hasSpeaker);
    caps = SatelliteClient::withHapticAudioCapability(caps, b.hasHapticAudio);
    caps = SatelliteClient::withExtendedButtonsCapability(caps, b.hasExtendedButtons);
    d.caps = caps;
    d.touchpadMode = b.touchpadMode;
    return d;
}

int WifiConnection::lowestFreeIndex() const {
    int i = 0;
    for (;;) {
        bool taken = false;
        for (const auto& [slotId, b] : slots_) {
            if (b.controllerIndex == i) {
                taken = true;
                break;
            }
        }
        if (!taken) { return i; }
        ++i;
    }
}

void WifiConnection::teardownClient() {
    if (aliveTimer_ != nullptr) {
        aliveTimer_->stop();
        aliveTimer_->deleteLater();
        aliveTimer_ = nullptr;
    }
    if (auto existing = clientRef_.swap(nullptr)) {
        if (reaper_ != nullptr) {
            reaper_->retire(std::move(existing));
        } else {
            existing->stopHeartbeat();
            existing->stopReceiveLoop();
            existing->closeSocket();
        }
    }
    connectionId_.reset();
    lastAppliedEpoch_ = -1;
    mouseControlGranted_ = false;
    mouseControlReason_.clear();
    screenGrantAsked_ = false;
    screenGranted_ = false;
    screenDenyReason_.clear();
    latestScreenEpoch_.reset();
    lastReadScreenEpoch_ = 0;
    otherSlots_ = 0;
    pointerRefused_ = false;
    capsBackendAvailable_.reset();
    applyBackendUnavailable_ = false;
    ackBackendAvailable_ = -1;
    ackActiveControllers_ = -1;
    // Session-scoped, so a reconnect must not show the old figure. Every teardown
    // path emits changed() right after, so no telemetryChanged is needed.
    latencyOneWayMs_ = 0.0;
    latencySamples_ = 0;
    rekeyRequested_ = false;
    resetHostControllerAudio();
    // A dropped session leaves no virtual pads applied, so streams must gate off
    // until the next PUT re-applies them.
    for (auto& [slotId, b] : slots_) {
        b.registered = false;
        b.reply.reset();
    }
}

void WifiConnection::markConnected(const std::shared_ptr<SatelliteClient>& client,
                                   const QString& connectionId, int epoch, bool mouseControlGranted,
                                   std::function<void()> onDead,
                                   std::function<void(std::uint8_t)> onClose,
                                   std::function<void()> onReconcile,
                                   std::function<void()> onRekey) {
    if (state_ != SessionState::Linking) { return; }
    clientRef_.set(client);
    connectionId_ = connectionId;
    lastAppliedEpoch_ = epoch;
    mouseControlGranted_ = mouseControlGranted;
    serverBusy_ = false;
    identityChanged_ = false;
    ackBackendAvailable_ = -1;
    ackActiveControllers_ = -1;
    lastCloseReason_.reset();
    state_ = SessionState::Live;
    onDead_ = std::move(onDead);
    onClose_ = std::move(onClose);
    onReconcile_ = std::move(onReconcile);
    onRekey_ = std::move(onRekey);
    rekeyRequested_ = false;

    if (rumbleHandler_) { client->setRumbleHandler(rumbleHandler_); }
    if (lightbarHandler_) { client->setLightbarHandler(lightbarHandler_); }
    if (triggerEffectsHandler_) { client->setTriggerEffectsHandler(triggerEffectsHandler_); }
    if (playerLedsHandler_) { client->setPlayerLedsHandler(playerLedsHandler_); }
    if (speakerAudioHandler_) { client->setSpeakerAudioHandler(speakerAudioHandler_); }
    if (hapticAudioHandler_) { client->setHapticAudioHandler(hapticAudioHandler_); }
    if (micLedHandler_) { client->setMicLedHandler(micLedHandler_); }
    client->setScreenHeartbeatEpoch(screenGranted_, lastReadScreenEpoch_);
    // Rumble and lightbar may fire on the receive thread because they only hand
    // off to the SDL bridge's own queue. Close-notify and the ack reconcile drive
    // the session FSM and REST, so they are polled by the main-thread alive timer
    // off the client's atomics rather than pushed from that thread.
    client->startReceiveLoop();
    client->startHeartbeat();

    if (aliveTimer_ != nullptr) {
        aliveTimer_->stop();
        aliveTimer_->deleteLater();
    }
    aliveTimer_ = new QTimer(this);
    aliveTimer_->setInterval(1000);
    QObject::connect(aliveTimer_, &QTimer::timeout, this, &WifiConnection::onAliveTick);
    aliveTimer_->start();
    emit changed();
}

// Rounded to the display precision so sub-jitter median moves do not re-emit.
void WifiConnection::publishLatency(const SatelliteClient& c) {
    const auto latency = c.latencySnapshot();
    const long long roundedTenths =
        latency.samples > 0 ? std::llround(latency.oneWayMs * 10.0) : 0LL;
    const long long currentTenths = std::llround(latencyOneWayMs_ * 10.0);
    if (roundedTenths == currentTenths && latency.samples == latencySamples_) { return; }
    latencyOneWayMs_ = static_cast<double>(roundedTenths) / 10.0;
    latencySamples_ = latency.samples;
    emit telemetryChanged();
}

// True when the session is over and the tick ends here. Both arms are terminal immediately: the
// session is already gone server-side, so there is nothing to wait out.
bool WifiConnection::reportedGone(const SatelliteClient& c) {
    const std::int32_t closeReason = c.sessionCloseReason();
    if (closeReason >= 0) {
        const auto cb = onClose_;
        if (cb) { cb(static_cast<std::uint8_t>(closeReason)); }
        return true;
    }
    if (c.isAlive()) { return false; }
    const auto cb = onDead_;
    if (cb) { cb(); }
    return true;
}

// Flips only between the two steady states; Linking and Stale keep their own owners. Recovers to
// Live the moment an ack lands.
void WifiConnection::applySteadyState(const SatelliteClient& c) {
    const bool faltering = c.missedAcks() >= SatelliteClient::kHeartbeatMissNotResponding;
    const SessionState steady = faltering ? SessionState::Faltering : SessionState::Live;
    if (state_ != SessionState::Live && state_ != SessionState::Faltering) { return; }
    if (state_ == steady) { return; }
    state_ = steady;
    emit changed();
}

// Re-key ahead of counter exhaustion. A session that exhausts anyway goes silent in
// SatelliteClient and heals via the death-retry re-PUT. The flag is cleared once the counter is
// back below the line, so a session that re-keys can re-key again.
void WifiConnection::maybeRequestRekey(const SatelliteClient& c) {
    if (!reducer::counterNeedsRepush(c.sendCounter())) {
        rekeyRequested_ = false;
        return;
    }
    if (rekeyRequested_ || !onRekey_) { return; }
    rekeyRequested_ = true;
    onRekey_();
}

void WifiConnection::onAliveTick() {
    const auto c = clientRef_.get();
    if (!c) { return; }

    publishLatency(*c);
    const auto ack = c->latestHeartbeatAck();
    const int nextOther =
        ack.has_value() ? reducer::otherSlotsCount(static_cast<int>(ack->totalActiveControllers),
                                                   ack->activeBitmap)
                        : 0;
    const bool nextRefused = c->pointerRefused();
    const std::int8_t nextAckBackend =
        ack.has_value() ? (ack->backendAvailable ? std::int8_t{1} : std::int8_t{0})
                        : std::int8_t{-1};
    const std::int8_t nextActiveCount =
        ack.has_value() ? static_cast<std::int8_t>(ack->totalActiveControllers) : std::int8_t{-1};
    const bool prevBackendOk = backendAvailable();
    const bool ackChanged =
        nextAckBackend != ackBackendAvailable_ || nextActiveCount != ackActiveControllers_;
    ackBackendAvailable_ = nextAckBackend;
    ackActiveControllers_ = nextActiveCount;
    const bool nextBackendOk = backendAvailable();
    if (nextOther != otherSlots_ || nextRefused != pointerRefused_ ||
        nextBackendOk != prevBackendOk || ackChanged) {
        otherSlots_ = nextOther;
        pointerRefused_ = nextRefused;
        emit telemetryChanged();
    }
    const auto screenEpoch = c->latestScreenEpoch();
    if (screenEpoch.has_value() && screenEpoch != latestScreenEpoch_) {
        latestScreenEpoch_ = screenEpoch;
        emit screenStateEpochChanged(*screenEpoch);
    }
    if (reportedGone(*c)) { return; }
    applySteadyState(*c);
    // A nudge only: the manager does the GET-then-rePUT solely when epoch or bitmap actually
    // diverged.
    const auto cb = onReconcile_;
    if (cb) { cb(); }
    maybeRequestRekey(*c);
}

void WifiConnection::markDisconnected() {
    auto existing = clientRef_.get();
    if (state_ == SessionState::Idle && !existing) { return; }
    teardownClient();
    state_ = SessionState::Idle;
    emit changed();
}

void WifiConnection::markStale() {
    auto existing = clientRef_.get();
    if (state_ == SessionState::Stale && !existing) { return; }
    teardownClient();
    state_ = SessionState::Stale;
    emit changed();
}

void WifiConnection::attachSlot(const QString& slotId, int controllerType, bool hasLightbar,
                                bool hasMotion, bool hasRumble, std::uint8_t touchpadMode,
                                bool hasTriggerEffects, bool hasPlayerLeds, bool hasMic,
                                bool hasSpeaker, bool hasHapticAudio, bool hasExtendedButtons) {
    auto it = slots_.find(slotId);
    if (it == slots_.end()) {
        SlotBinding b;
        b.revision = ++slotRevision_;
        b.controllerIndex = lowestFreeIndex();
        b.controllerType = controllerType;
        b.hasLightbar = hasLightbar;
        b.hasMotion = hasMotion;
        b.hasRumble = hasRumble;
        b.hasTriggerEffects = hasTriggerEffects;
        b.hasPlayerLeds = hasPlayerLeds;
        b.hasMic = hasMic;
        b.hasSpeaker = hasSpeaker;
        b.hasHapticAudio = hasHapticAudio;
        b.hasExtendedButtons = hasExtendedButtons;
        b.touchpadMode = touchpadMode;
        b.registered = false;
        slots_.emplace(slotId, b);
        boundSlotId_ = slotId;
        if (state_ == SessionState::Live) { emit slotChanged(slotId); }
    } else {
        const bool changed =
            it->second.controllerType != controllerType || it->second.hasLightbar != hasLightbar ||
            it->second.hasMotion != hasMotion || it->second.hasRumble != hasRumble ||
            it->second.touchpadMode != touchpadMode ||
            it->second.hasTriggerEffects != hasTriggerEffects ||
            it->second.hasPlayerLeds != hasPlayerLeds || it->second.hasMic != hasMic ||
            it->second.hasSpeaker != hasSpeaker || it->second.hasHapticAudio != hasHapticAudio ||
            it->second.hasExtendedButtons != hasExtendedButtons;
        it->second.controllerType = controllerType;
        it->second.hasLightbar = hasLightbar;
        it->second.hasMotion = hasMotion;
        it->second.hasRumble = hasRumble;
        it->second.hasTriggerEffects = hasTriggerEffects;
        it->second.hasPlayerLeds = hasPlayerLeds;
        it->second.hasMic = hasMic;
        it->second.hasSpeaker = hasSpeaker;
        it->second.hasHapticAudio = hasHapticAudio;
        it->second.hasExtendedButtons = hasExtendedButtons;
        it->second.touchpadMode = touchpadMode;
        const auto& reply = it->second.reply;
        const bool refused =
            reply.has_value() && (!reply->ok() || reply->appliedType != controllerType);
        if (changed || refused) {
            it->second.revision = ++slotRevision_;
            it->second.reply.reset();
            if (state_ == SessionState::Live) { emit slotChanged(slotId); }
        }
    }
    emit changed();
}

QStringList WifiConnection::boundSlotIds() const {
    QStringList out;
    out.reserve(static_cast<qsizetype>(slots_.size()));
    for (const auto& [slotId, b] : slots_) {
        static_cast<void>(b);
        out.append(slotId);
    }
    return out;
}

void WifiConnection::attachSlotsBatch(const QList<SlotAttachSpec>& specs) {
    if (specs.isEmpty()) { return; }
    bool anyMutated = false;
    for (const auto& spec : specs) {
        auto it = slots_.find(spec.slotId);
        if (it == slots_.end()) {
            SlotBinding b;
            b.revision = ++slotRevision_;
            b.controllerIndex = lowestFreeIndex();
            b.controllerType = spec.controllerType;
            b.hasLightbar = spec.hasLightbar;
            b.hasMotion = spec.hasMotion;
            b.hasRumble = spec.hasRumble;
            b.hasTriggerEffects = spec.hasTriggerEffects;
            b.hasPlayerLeds = spec.hasPlayerLeds;
            b.hasMic = spec.hasMic;
            b.hasSpeaker = spec.hasSpeaker;
            b.hasHapticAudio = spec.hasHapticAudio;
            b.hasExtendedButtons = spec.hasExtendedButtons;
            b.touchpadMode = spec.touchpadMode;
            b.registered = false;
            slots_.emplace(spec.slotId, b);
            boundSlotId_ = spec.slotId;
            anyMutated = true;
        } else {
            const bool slotDiffers =
                it->second.controllerType != spec.controllerType ||
                it->second.hasLightbar != spec.hasLightbar ||
                it->second.hasMotion != spec.hasMotion || it->second.hasRumble != spec.hasRumble ||
                it->second.touchpadMode != spec.touchpadMode ||
                it->second.hasTriggerEffects != spec.hasTriggerEffects ||
                it->second.hasPlayerLeds != spec.hasPlayerLeds ||
                it->second.hasMic != spec.hasMic || it->second.hasSpeaker != spec.hasSpeaker ||
                it->second.hasHapticAudio != spec.hasHapticAudio ||
                it->second.hasExtendedButtons != spec.hasExtendedButtons;
            it->second.controllerType = spec.controllerType;
            it->second.hasLightbar = spec.hasLightbar;
            it->second.hasMotion = spec.hasMotion;
            it->second.hasRumble = spec.hasRumble;
            it->second.hasTriggerEffects = spec.hasTriggerEffects;
            it->second.hasPlayerLeds = spec.hasPlayerLeds;
            it->second.hasMic = spec.hasMic;
            it->second.hasSpeaker = spec.hasSpeaker;
            it->second.hasHapticAudio = spec.hasHapticAudio;
            it->second.hasExtendedButtons = spec.hasExtendedButtons;
            it->second.touchpadMode = spec.touchpadMode;
            const auto& reply = it->second.reply;
            const bool refused =
                reply.has_value() && (!reply->ok() || reply->appliedType != spec.controllerType);
            if (slotDiffers || refused) {
                it->second.revision = ++slotRevision_;
                it->second.reply.reset();
                anyMutated = true;
            }
        }
    }
    if (anyMutated && state_ == SessionState::Live) { emit slotsBatchChanged(); }
    emit changed();
}

void WifiConnection::detachSlot(const QString& slotId) {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return; }
    const SlotBinding removed = it->second;
    slots_.erase(it);
    ++slotRevision_;
    if (boundSlotId_.has_value() && *boundSlotId_ == slotId) {
        if (slots_.empty()) {
            boundSlotId_.reset();
        } else {
            boundSlotId_ = slots_.begin()->first;
        }
    }
    // The session itself lives on; a zero-controller session is valid.
    if (state_ == SessionState::Live && removed.registered) {
        emit slotRemoved(removed.controllerIndex);
    }
    emit changed();
}

std::optional<models::ControllerDescriptor>
WifiConnection::descriptorFor(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return std::nullopt; }
    return descriptorOf(it->second);
}

QList<models::ControllerDescriptor> WifiConnection::desiredDescriptors() const {
    QList<models::ControllerDescriptor> out;
    for (const auto& [slotId, b] : slots_) { out.append(descriptorOf(b)); }
    return out;
}

QString WifiConnection::slotIdForIndex(int ctrlIdx) const {
    for (const auto& [slotId, b] : slots_) {
        if (b.controllerIndex == ctrlIdx) { return slotId; }
    }
    return {};
}

bool WifiConnection::slotUnchangedSince(int ctrlIdx, std::uint64_t revision) const {
    for (const auto& [slotId, binding] : slots_) {
        if (binding.controllerIndex == ctrlIdx) { return binding.revision <= revision; }
    }
    return false;
}

bool WifiConnection::wantsMouseControl() const {
    for (const auto& [slotId, b] : slots_) {
        if (b.touchpadMode == proto::kTouchpadModeMouse) { return true; }
    }
    return false;
}

void WifiConnection::applyResults(const QList<models::ControllerApplyDto>& results) {
    if (results.isEmpty()) { return; }
    std::map<int, const models::ControllerApplyDto*> byIdx;
    bool sawBackendUnavailable = false;
    bool sawOk = false;
    for (const auto& r : results) {
        byIdx[r.ctrlIdx] = &r;
        if (r.resultCode == proto::kApplyBackendUnavailable) {
            sawBackendUnavailable = true;
        } else if (r.ok()) {
            sawOk = true;
        }
    }
    if (sawBackendUnavailable) {
        applyBackendUnavailable_ = true;
    } else if (sawOk) {
        applyBackendUnavailable_ = false;
        if (capsBackendAvailable_.has_value() && !*capsBackendAvailable_) {
            capsBackendAvailable_ = true;
        }
    }
    QList<models::ControllerApplyDto> failures;
    for (auto& [slotId, b] : slots_) {
        const auto it = byIdx.find(b.controllerIndex);
        if (it == byIdx.end()) { continue; }
        const auto& r = *it->second;
        // A failed replug keeps the previous pad alive, so streams keep flowing
        // rather than killing a working pad over a type the driver could not
        // switch to.
        b.registered = r.slotIsLive();
        b.reply = r;
        if (!r.ok()) { failures.append(r); }
    }
    emit changed();
    for (const auto& f : failures) {
        emit errorOccurred(QStringLiteral("Controller #%1: %2").arg(f.ctrlIdx).arg(f.result));
    }
}

std::vector<WifiConnection::SlotReport> WifiConnection::slotReports() const {
    std::vector<SlotReport> reports;
    reports.reserve(slots_.size());
    for (const auto& [slotId, b] : slots_) {
        const auto appliedType = b.reply ? std::optional<int>(b.reply->appliedType) : std::nullopt;
        const QString result = b.reply ? b.reply->result : QString();
        reports.push_back(SlotReport{slotId, b.controllerIndex, b.controllerType, appliedType,
                                     result, b.touchpadMode});
    }
    return reports;
}

std::optional<std::uint8_t> WifiConnection::controllerResult(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return std::nullopt; }
    const auto& slot = it->second;
    const auto& reply = slot.reply;
    if (!reply.has_value()) { return std::nullopt; }
    if (reply->ok() && reply->appliedType != slot.controllerType) {
        return proto::kApplyInvalidType;
    }
    return reply->resultCode;
}

std::uint16_t WifiConnection::registeredBitmap() const {
    std::vector<reducer::DesiredSlot> reg;
    for (const auto& [slotId, b] : slots_) {
        if (b.registered) {
            reg.push_back({static_cast<std::uint8_t>(b.controllerIndex),
                           static_cast<std::uint8_t>(b.controllerType)});
        }
    }
    return reducer::expectedBitmap(reg);
}

bool WifiConnection::matchesAppliedView(const models::SessionViewDto& view) const {
    std::vector<reducer::DesiredSlot> desired;
    desired.reserve(slots_.size());
    for (const auto& [slotId, b] : slots_) {
        desired.push_back({static_cast<std::uint8_t>(b.controllerIndex),
                           static_cast<std::uint8_t>(b.controllerType), b.touchpadMode});
    }
    std::vector<reducer::AppliedSlot> applied;
    for (const auto& c : view.controllers) {
        reducer::AppliedSlot a{static_cast<std::uint8_t>(c.ctrlIdx),
                               static_cast<std::uint8_t>(c.appliedType), c.active, std::nullopt};
        // An empty mode string means the server does not report it; skip the mode
        // arm rather than forcing a pointless re-PUT.
        if (!c.touchpadMode.isEmpty()) {
            a.touchpadMode = proto::touchpadModeFromName(c.touchpadMode.toStdString());
        }
        applied.push_back(a);
    }
    // The grant is applied state too. Since the server computes it only at
    // session PUT, a slot toggled to mouse mid-session leaves wants != granted,
    // and the converge re-PUT is what heals it.
    const bool mouseMatch = view.mouseControl.granted == wantsMouseControl();
    return reducer::appliedMatchesDesired(desired, applied, mouseMatch);
}

std::optional<WifiConnection::SendTarget> WifiConnection::sendTarget() const {
    if (!boundSlotId_.has_value()) { return std::nullopt; }
    return sendTarget(*boundSlotId_);
}

std::optional<WifiConnection::SendTarget> WifiConnection::sendTarget(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end() || !it->second.registered) { return std::nullopt; }
    auto client = clientRef_.get();
    if (!client) { return std::nullopt; }
    return SendTarget{std::move(client), it->second.controllerIndex};
}

void WifiConnection::setRumbleHandler(RumbleHandler handler) {
    rumbleHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setRumbleHandler(rumbleHandler_); }
}

void WifiConnection::setLightbarHandler(LightbarHandler handler) {
    lightbarHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setLightbarHandler(lightbarHandler_); }
}

void WifiConnection::setTriggerEffectsHandler(TriggerEffectsHandler handler) {
    triggerEffectsHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setTriggerEffectsHandler(triggerEffectsHandler_); }
}

void WifiConnection::setPlayerLedsHandler(PlayerLedsHandler handler) {
    playerLedsHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setPlayerLedsHandler(playerLedsHandler_); }
}

void WifiConnection::setSpeakerAudioHandler(SpeakerAudioHandler handler) {
    speakerAudioHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setSpeakerAudioHandler(speakerAudioHandler_); }
}

void WifiConnection::setHapticAudioHandler(HapticAudioHandler handler) {
    hapticAudioHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setHapticAudioHandler(hapticAudioHandler_); }
}

void WifiConnection::setMicLedHandler(MicLedHandler handler) {
    micLedHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setMicLedHandler(micLedHandler_); }
}

void WifiConnection::setHostControllerAudio(bool mic, bool speaker, bool hapticAudio) {
    if (hostMic_ == mic && hostSpeaker_ == speaker && hostHapticAudio_ == hapticAudio) { return; }
    hostMic_ = mic;
    hostSpeaker_ = speaker;
    hostHapticAudio_ = hapticAudio;
    // The descriptor's audio caps are folded from it, so the bound slots re-fold; the capability
    // table's host layer reads it too, so the rows re-render.
    emit hostControllerAudioChanged();
    emit changed();
}

// Session state, so the next session starts from the conservative "no audio" answer and waits for
// its own probe. A grant that stood is a move like any other: the bound slots re-fold now, so the
// next session's opening PUT carries no cap the host may have withdrawn meanwhile.
void WifiConnection::resetHostControllerAudio() {
    const bool wasGranting = hostMic_ || hostSpeaker_ || hostHapticAudio_;
    hostMic_ = false;
    hostSpeaker_ = false;
    hostHapticAudio_ = false;
    if (wasGranting) { emit hostControllerAudioChanged(); }
}

} // namespace dish::net
