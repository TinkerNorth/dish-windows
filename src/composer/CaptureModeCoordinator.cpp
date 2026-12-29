// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/CaptureModeCoordinator.h"

#include <utility>

namespace dish::composer {

CaptureModeCoordinator::CaptureModeCoordinator(CaptureEnableFn enableFn, QObject* parent)
    : QObject(parent), enableFn_(std::move(enableFn)) {}

void CaptureModeCoordinator::startCapture(const QString& slotId) {
    capturingSlotId_ = slotId;
    if (enableFn_) { enableFn_(true); }
}

void CaptureModeCoordinator::stopCapture() {
    capturingSlotId_.clear();
    if (enableFn_) { enableFn_(false); }
}

void CaptureModeCoordinator::onRawJoystickInput(const QString& deviceId, int kind, int index,
                                                int value) {
    if (capturingSlotId_.isEmpty() || deviceId != capturingSlotId_) { return; }
    emit rawInputCaptured(capturingSlotId_, kind, index, value);
}

} // namespace dish::composer
