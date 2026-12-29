// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ApplyBindingViewModel.h"

#include "composer/ApplyBindingCoordinator.h"
#include "qml/CapabilityMaps.h"

namespace dish::qml {

ApplyBindingViewModel::ApplyBindingViewModel(composer::ApplyBindingCoordinator* coordinator,
                                             QObject* parent)
    : QObject(parent), coordinator_(coordinator) {
    if (coordinator_ != nullptr) {
        QObject::connect(coordinator_, &composer::ApplyBindingCoordinator::applyChanged, this,
                         &ApplyBindingViewModel::applyChanged);
        QObject::connect(coordinator_, &composer::ApplyBindingCoordinator::applyFinished, this,
                         &ApplyBindingViewModel::applyFinished);
    }
}

bool ApplyBindingViewModel::applyInFlight() const {
    return coordinator_ != nullptr && coordinator_->inFlight();
}

bool ApplyBindingViewModel::applyCancellable() const {
    return coordinator_ != nullptr && coordinator_->cancellable();
}

QString ApplyBindingViewModel::applyConnectionState() const {
    return applyStepToken(coordinator_ != nullptr ? coordinator_->state().connection
                                                  : reducer::ApplyStepState::Pending);
}

QString ApplyBindingViewModel::applyDestinationState() const {
    return applyStepToken(coordinator_ != nullptr ? coordinator_->state().destination
                                                  : reducer::ApplyStepState::Pending);
}

int ApplyBindingViewModel::applyElapsedMs() const {
    return coordinator_ != nullptr ? coordinator_->elapsedMsOnStep() : 0;
}

void ApplyBindingViewModel::applyBinding(const QString& slotId, const QString& connectionId,
                                         int type, const QString& desiredPath, bool motionOn,
                                         bool rumbleOn, int touchpadMode, bool micOn,
                                         bool speakerOn) {
    if (coordinator_ == nullptr) { return; }
    composer::ApplyBindingRequest req;
    req.slotId = slotId;
    req.connectionId = connectionId;
    req.type = type;
    req.desiredPath = desiredPath;
    req.motionOn = motionOn;
    req.rumbleOn = rumbleOn;
    req.touchpadMode = touchpadMode;
    req.micOn = micOn;
    req.speakerOn = speakerOn;
    coordinator_->apply(req);
}

void ApplyBindingViewModel::cancelApply() {
    if (coordinator_ != nullptr) { coordinator_->cancel(); }
}

} // namespace dish::qml
