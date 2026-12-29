// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Coordinates raw-joystick remap capture state (single active slot filter +
// CaptureMode threshold wiring) so AppViewModel holds zero capture state.

#pragma once

#include "core/input/CaptureMode.h"

#include <QObject>
#include <QString>

#include <functional>

namespace dish::composer {

class CaptureModeCoordinator : public QObject {
    Q_OBJECT

  public:
    using CaptureEnableFn = std::function<void(bool enabled)>;

    explicit CaptureModeCoordinator(CaptureEnableFn enableFn = {}, QObject* parent = nullptr);

    void setCaptureEnableFn(CaptureEnableFn fn) { enableFn_ = std::move(fn); }

    void startCapture(const QString& slotId);
    void stopCapture();

    bool isCapturing() const noexcept { return !capturingSlotId_.isEmpty(); }
    QString capturingSlotId() const { return capturingSlotId_; }

    // Filters raw bridge events to the armed slot.
    void onRawJoystickInput(const QString& deviceId, int kind, int index, int value);

  signals:
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);

  private:
    CaptureEnableFn enableFn_;
    QString capturingSlotId_;
};

} // namespace dish::composer
