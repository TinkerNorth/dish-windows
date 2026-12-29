// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ApplyBindingCoordinator.h"

#include "core/reducer/SlotPathFields.h"

#include <QPointer>

#include <utility>

namespace dish::composer {

ApplyBindingCoordinator::ApplyBindingCoordinator(ApplyBindingPort port,
                                                 ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), port_(std::move(port)), scheduler_(scheduler) {}

ApplyBindingCoordinator::~ApplyBindingCoordinator() { stop(); }

void ApplyBindingCoordinator::stop() { cancelTimers(); }

void ApplyBindingCoordinator::cancelTimers() {
    if (scheduler_ == nullptr) { return; }
    if (pathTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(pathTimer_);
        pathTimer_ = ports::kInvalidTimerHandle;
    }
    if (bindTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(bindTimer_);
        bindTimer_ = ports::kInvalidTimerHandle;
    }
    if (tickTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(tickTimer_);
        tickTimer_ = ports::kInvalidTimerHandle;
    }
}

std::optional<std::string> ApplyBindingCoordinator::touchpadChoiceForDraftMode(int draftMode) {
    switch (draftMode) {
    case 0:
        return std::string("off");
    case 1:
        return std::string("pad");
    case 2:
        return std::string("mouse");
    default:
        return std::nullopt;
    }
}

QString ApplyBindingCoordinator::failureToken(reducer::ApplyFailure f) {
    switch (f) {
    case reducer::ApplyFailure::SlotGone:
        return QStringLiteral("slotGone");
    case reducer::ApplyFailure::HostUnreachable:
    case reducer::ApplyFailure::PathClaimTimeout:
        return QStringLiteral("hostUnreachable");
    case reducer::ApplyFailure::HostFull:
        return QStringLiteral("hostFull");
    case reducer::ApplyFailure::BackendUnavailable:
        return QStringLiteral("backendUnavailable");
    case reducer::ApplyFailure::ReplugFailed:
        return QStringLiteral("replugFailed");
    case reducer::ApplyFailure::BindRejected:
        return QStringLiteral("bindRejected");
    case reducer::ApplyFailure::Cancelled:
        return QStringLiteral("cancelled");
    }
    return QStringLiteral("bindRejected");
}

void ApplyBindingCoordinator::apply(const ApplyBindingRequest& request) {
    if (inFlight()) { return; }

    const QString resolved =
        port_.resolveSlotForBind ? port_.resolveSlotForBind(request.slotId) : QString();
    if (resolved.isEmpty()) {
        state_ = reducer::ApplyState{};
        emit applyChanged();
        emit applyFinished(false, QStringLiteral("slotGone"), false);
        return;
    }

    const auto slot = port_.slotById ? port_.slotById(resolved) : std::nullopt;
    const bool wantsDirect = request.desiredPath == QLatin1String("direct");
    bool needsPathSwitch = false;
    if (slot.has_value() && slot->pathSupported && !slot->bluetooth &&
        (request.desiredPath == QLatin1String("direct") ||
         request.desiredPath == QLatin1String("standard"))) {
        const bool currentlyDirect = slot->desiredPath == reducer::PathChoice::Direct;
        needsPathSwitch = currentlyDirect != wantsDirect;
    }

    const bool isMoon = port_.isMoonlightHost && port_.isMoonlightHost(request.connectionId);
    if (isMoon && !needsPathSwitch) {
        if (port_.setRumbleEnabled) { port_.setRumbleEnabled(resolved, request.rumbleOn); }
        const QString refusal =
            port_.applyMoonlightBinding
                ? port_.applyMoonlightBinding(resolved, request.connectionId, request.type)
                : QString();
        cancelTimers();
        rollback_ = ApplyRollback{};
        state_ = reducer::ApplyState{};
        if (port_.setTaskbarApplyInFlight) { port_.setTaskbarApplyInFlight(false); }
        emit applyChanged();
        emit applyFinished(refusal.isEmpty(), refusal, false);
        return;
    }

    activeReq_ = request;
    activeReq_.slotId = resolved;

    rollback_ = ApplyRollback{};
    rollback_.priorSlotId = resolved;
    if (port_.priorMoonlightBinding) {
        rollback_.priorMoonlight = port_.priorMoonlightBinding(resolved);
    }
    const QHash<QString, QString> priorBindings =
        port_.satelliteBindings ? port_.satelliteBindings() : QHash<QString, QString>{};
    rollback_.priorBoundConnectionId = priorBindings.value(resolved);
    if (!request.connectionId.isEmpty()) {
        for (auto it = priorBindings.cbegin(); it != priorBindings.cend(); ++it) {
            if (it.value() == request.connectionId && it.key() != resolved) {
                rollback_.displacedSlotId = it.key();
                break;
            }
        }
    }
    if (port_.savedControllerType) {
        rollback_.priorTypeOnInitialSlot =
            port_.savedControllerType(request.connectionId.toStdString(), resolved.toStdString());
    }
    rollback_.priorMotionOn = port_.motionEnabled ? port_.motionEnabled(resolved) : true;
    rollback_.priorRumbleOn = port_.rumbleEnabled ? port_.rumbleEnabled(resolved) : true;
    if (port_.savedTouchpadMode) {
        rollback_.priorTouchpadMode = port_.savedTouchpadMode(request.connectionId.toStdString());
    }
    rollback_.priorMicOn = port_.micEnabled ? port_.micEnabled(resolved) : false;
    rollback_.priorSpeakerOn = port_.speakerEnabled ? port_.speakerEnabled(resolved) : true;

    dispatch(reducer::apply_event::Start{needsPathSwitch, wantsDirect});
    if (scheduler_ != nullptr) {
        QPointer<ApplyBindingCoordinator> self(this);
        tickTimer_ = scheduler_->scheduleRepeating(kApplyTickMs, [self] {
            if (self != nullptr) { self->onTick(); }
        });
    }
    if (needsPathSwitch) {
        if (scheduler_ != nullptr) {
            QPointer<ApplyBindingCoordinator> self(this);
            pathTimer_ = scheduler_->scheduleOnce(kPathBudgetMs, [self] {
                if (self != nullptr) { self->dispatch(reducer::apply_event::PathTimedOut{}); }
            });
        }
        if (port_.setSlotPath) { port_.setSlotPath(resolved, request.desiredPath); }
        return;
    }
    beginBind();
}

void ApplyBindingCoordinator::beginBind() {
    if (port_.isMoonlightHost && port_.isMoonlightHost(activeReq_.connectionId)) {
        if (port_.setRumbleEnabled) {
            port_.setRumbleEnabled(activeReq_.slotId, activeReq_.rumbleOn);
        }
        const QString refusal =
            port_.applyMoonlightBinding
                ? port_.applyMoonlightBinding(activeReq_.slotId, activeReq_.connectionId,
                                              activeReq_.type)
                : QString();
        cancelTimers();
        rollback_ = ApplyRollback{};
        state_ = reducer::ApplyState{};
        if (port_.setTaskbarApplyInFlight) { port_.setTaskbarApplyInFlight(false); }
        emit applyChanged();
        emit applyFinished(refusal.isEmpty(), refusal, false);
        return;
    }
    if (activeReq_.slotId != rollback_.priorSlotId && port_.savedControllerType) {
        rollback_.priorTypeOnLiveSlot = port_.savedControllerType(
            activeReq_.connectionId.toStdString(), activeReq_.slotId.toStdString());
    }
    rollback_.bindStarted = true;
    if (activeReq_.type >= 0 && port_.setControllerType) {
        port_.setControllerType(activeReq_.connectionId.toStdString(),
                                activeReq_.slotId.toStdString(), activeReq_.type);
    }
    if (port_.setMotionEnabled) { port_.setMotionEnabled(activeReq_.slotId, activeReq_.motionOn); }
    if (const auto choice = touchpadChoiceForDraftMode(activeReq_.touchpadMode);
        choice.has_value() && port_.setTouchpadMode) {
        port_.setTouchpadMode(activeReq_.connectionId.toStdString(), *choice);
    }
    if (port_.setRumbleEnabled) { port_.setRumbleEnabled(activeReq_.slotId, activeReq_.rumbleOn); }
    if (port_.setMicEnabled) { port_.setMicEnabled(activeReq_.slotId, activeReq_.micOn); }
    if (port_.setSpeakerEnabled) {
        port_.setSpeakerEnabled(activeReq_.slotId, activeReq_.speakerOn);
    }
    if (port_.forgetAndUnbindMoonlight) {
        port_.forgetAndUnbindMoonlight(activeReq_.slotId);
        if (activeReq_.slotId != rollback_.priorSlotId) {
            port_.forgetAndUnbindMoonlight(rollback_.priorSlotId);
        }
    }
    if (port_.bindSatellite) { port_.bindSatellite(activeReq_.slotId, activeReq_.connectionId); }
    if (scheduler_ != nullptr) {
        QPointer<ApplyBindingCoordinator> self(this);
        bindTimer_ = scheduler_->scheduleOnce(kBindBudgetMs, [self] {
            if (self != nullptr) { self->dispatch(reducer::apply_event::BindTimedOut{}); }
        });
    }
}

void ApplyBindingCoordinator::rollbackHalfApplied(const ApplyRollback& rollback,
                                                  const QString& attemptedConnId,
                                                  const QString& activeSlotId, bool revertDirect,
                                                  const QString& slotToRevert) {
    const auto restoreType = [this, &attemptedConnId](const QString& slotKey,
                                                      const std::optional<int>& prior) {
        if (slotKey.isEmpty() || attemptedConnId.isEmpty()) { return; }
        if (prior.has_value()) {
            if (port_.setControllerType) {
                port_.setControllerType(attemptedConnId.toStdString(), slotKey.toStdString(),
                                        *prior);
            }
        } else if (port_.clearControllerType) {
            port_.clearControllerType(attemptedConnId.toStdString(), slotKey.toStdString());
        }
    };
    const auto restoreSwitches = [this, &rollback](const QString& slotKey) {
        if (slotKey.isEmpty()) { return; }
        if (port_.setMotionEnabled) { port_.setMotionEnabled(slotKey, rollback.priorMotionOn); }
        if (port_.setRumbleEnabled) { port_.setRumbleEnabled(slotKey, rollback.priorRumbleOn); }
        if (port_.setMicEnabled) { port_.setMicEnabled(slotKey, rollback.priorMicOn); }
        if (port_.setSpeakerEnabled) { port_.setSpeakerEnabled(slotKey, rollback.priorSpeakerOn); }
    };

    const bool isMoon = port_.isMoonlightHost && port_.isMoonlightHost(attemptedConnId);
    const bool rollBackSatelliteBind = rollback.bindStarted && !activeSlotId.isEmpty() && !isMoon;

    if (rollBackSatelliteBind) {
        if (port_.unbindSatellite) {
            port_.unbindSatellite(activeSlotId);
            if (!rollback.priorSlotId.isEmpty() && rollback.priorSlotId != activeSlotId) {
                port_.unbindSatellite(rollback.priorSlotId);
            }
        }
        restoreType(rollback.priorSlotId, rollback.priorTypeOnInitialSlot);
        if (activeSlotId != rollback.priorSlotId) {
            restoreType(activeSlotId, rollback.priorTypeOnLiveSlot);
        }
        if (!attemptedConnId.isEmpty()) {
            if (rollback.priorTouchpadMode.has_value()) {
                if (port_.setTouchpadMode) {
                    port_.setTouchpadMode(attemptedConnId.toStdString(),
                                          *rollback.priorTouchpadMode);
                }
            } else if (port_.clearTouchpadMode) {
                port_.clearTouchpadMode(attemptedConnId.toStdString());
            }
        }
        restoreSwitches(activeSlotId);
        if (!rollback.priorSlotId.isEmpty() && rollback.priorSlotId != activeSlotId) {
            restoreSwitches(rollback.priorSlotId);
        }
    }

    if (revertDirect && !slotToRevert.isEmpty() && port_.setSlotPath) {
        port_.setSlotPath(slotToRevert, QStringLiteral("standard"));
    }

    if (rollBackSatelliteBind) {
        const QString live =
            port_.resolveLiveSlot ? port_.resolveLiveSlot(rollback.priorSlotId) : QString();
        const QString restoreTarget = !live.isEmpty() ? live : activeSlotId;
        restoreSwitches(restoreTarget);
        const bool targetExists = port_.slotById && port_.slotById(restoreTarget).has_value();
        if (!rollback.priorBoundConnectionId.isEmpty() && targetExists && port_.bindSatellite) {
            port_.bindSatellite(restoreTarget, rollback.priorBoundConnectionId);
        } else if (rollback.priorMoonlight.has_value() && port_.rememberMoonlightAndReattach) {
            port_.rememberMoonlightAndReattach(*rollback.priorMoonlight);
        }
        if (!rollback.displacedSlotId.isEmpty() && rollback.displacedSlotId != restoreTarget &&
            !attemptedConnId.isEmpty() && port_.bindSatellite) {
            const QString liveDisplaced =
                port_.resolveLiveSlot ? port_.resolveLiveSlot(rollback.displacedSlotId) : QString();
            const QString displacedTarget =
                !liveDisplaced.isEmpty() ? liveDisplaced : rollback.displacedSlotId;
            if (port_.slotById && port_.slotById(displacedTarget).has_value()) {
                port_.bindSatellite(displacedTarget, attemptedConnId);
            }
        }
    }
}

void ApplyBindingCoordinator::cancel() {
    if (!inFlight()) { return; }
    const bool revertDirect =
        reducer::shouldRevertDirectOnCancel(state_) && !activeReq_.slotId.isEmpty();
    const QString slotToRevert = activeReq_.slotId;
    const ApplyRollback rollback = rollback_;
    const QString attemptedConnId = activeReq_.connectionId;
    const QString activeSlotId = activeReq_.slotId;
    const reducer::ApplyState next = reducer::reduceApply(state_, reducer::apply_event::Cancel{});
    if (next.phase == state_.phase) { return; }

    cancelTimers();
    state_ = next;
    rollback_ = ApplyRollback{};

    rollbackHalfApplied(rollback, attemptedConnId, activeSlotId, revertDirect, slotToRevert);
    if (port_.setTaskbarApplyInFlight) { port_.setTaskbarApplyInFlight(false); }
    emit applyChanged();
    emit applyFinished(false, QStringLiteral("cancelled"), state_.directFellBack);
}

void ApplyBindingCoordinator::dispatch(const reducer::ApplyEvent& event) {
    const reducer::ApplyState before = state_;
    state_ = reducer::reduceApply(before, event);
    if (state_.phase == before.phase && state_.connection == before.connection &&
        state_.destination == before.destination &&
        state_.elapsedMsOnStep == before.elapsedMsOnStep &&
        state_.directFellBack == before.directFellBack) {
        return;
    }

    const bool enteredBinding = before.phase == reducer::ApplyPhase::SwitchingPath &&
                                state_.phase == reducer::ApplyPhase::Binding;
    if (before.phase == reducer::ApplyPhase::SwitchingPath &&
        state_.phase != reducer::ApplyPhase::SwitchingPath && scheduler_ != nullptr &&
        pathTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(pathTimer_);
        pathTimer_ = ports::kInvalidTimerHandle;
    }
    if (!reducer::applyInFlight(state_)) {
        cancelTimers();
        rollback_ = ApplyRollback{};
    }

    if (port_.setTaskbarApplyInFlight) {
        port_.setTaskbarApplyInFlight(reducer::applyInFlight(state_));
    }
    emit applyChanged();
    if (enteredBinding) { beginBind(); }

    switch (state_.phase) {
    case reducer::ApplyPhase::Succeeded:
        emit applyFinished(true, QString(), state_.directFellBack);
        break;
    case reducer::ApplyPhase::Failed:
    case reducer::ApplyPhase::Cancelled:
        emit applyFinished(false,
                           state_.failure.has_value() ? failureToken(*state_.failure)
                                                      : QStringLiteral("bindRejected"),
                           state_.directFellBack);
        break;
    default:
        break;
    }
}

void ApplyBindingCoordinator::onTick() {
    dispatch(reducer::apply_event::Tick{kApplyTickMs});
    if (!inFlight()) { return; }

    const auto slot = port_.slotById ? port_.slotById(activeReq_.slotId) : std::nullopt;
    const QString resolvedForBind =
        port_.resolveSlotForBind ? port_.resolveSlotForBind(activeReq_.slotId) : QString();
    if (!slot.has_value() && resolvedForBind.isEmpty()) {
        dispatch(reducer::apply_event::SlotVanished{});
        return;
    }

    if (state_.phase == reducer::ApplyPhase::SwitchingPath) {
        if (resolvedForBind != activeReq_.slotId && !resolvedForBind.isEmpty()) {
            activeReq_.slotId = resolvedForBind;
        }
        const auto live = port_.slotById ? port_.slotById(activeReq_.slotId) : std::nullopt;
        if (!live.has_value()) { return; }
        const bool switching = reducer::slotPathSwitching(
            live->pathPhase, live->desiredPath, live->usbDirect, live->liveRates.directPollHz,
            live->directFailure.has_value(), live->waitingForController);
        if (!switching) {
            dispatch(
                reducer::apply_event::PathSettled{live->pathPhase == reducer::UsbPhase::Direct});
        }
        return;
    }

    if (!slot.has_value() || state_.elapsedMsOnStep <= 0) { return; }
    const bool stillBound =
        slot->boundConnectionId.has_value() && *slot->boundConnectionId == activeReq_.connectionId;
    if (!stillBound) {
        dispatch(reducer::apply_event::BindRejected{/*unreachable=*/false});
        return;
    }
    const auto reply = reducer::controllerReply(slot->bindingStatus());
    if (reply.has_value()) { dispatch(*reply); }
}

} // namespace dish::composer
