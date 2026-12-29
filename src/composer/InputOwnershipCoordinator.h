// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns mutual-exclusion gamepad ownership arbitration (GamepadOwnershipReducer),
// event-driven QWinEventNotifier wakeups from GamepadInputProcessor (eliminating
// the legacy 16 ms polling timer), multi-pad GamepadNavBridge dispatch, and
// Desktop-Mode ControllerVirtualMouse stepping.

#pragma once

#include "core/reducer/GamepadOwnershipReducer.h"
#include "core/screen/SessionInputMode.h"

#include <QObject>
#include <QStringList>

#include <cstdint>

class QTimer;
#ifdef Q_OS_WIN
class QWinEventNotifier;
#endif

namespace dish::input {
class GamepadInputProcessor;
class GamepadNavBridge;
} // namespace dish::input

namespace dish::composer {

class InputOwnershipCoordinator : public QObject {
    Q_OBJECT

  public:
    InputOwnershipCoordinator(input::GamepadInputProcessor* processor,
                              input::GamepadNavBridge* navBridge, QObject* parent = nullptr);
    ~InputOwnershipCoordinator() override;

    InputOwnershipCoordinator(const InputOwnershipCoordinator&) = delete;
    InputOwnershipCoordinator& operator=(const InputOwnershipCoordinator&) = delete;

    void updateContext(const dish::reducer::GamepadOwnershipInputs& inputs,
                       const QStringList& slotIds, bool virtualMouseSwapSticks);
    void resetVirtualMouse();

    dish::reducer::GamepadOwnershipDecision currentDecision() const noexcept { return decision_; }

  signals:
    void pointerAbsGenerated(double normX, double normY, int buttons, int wheelV, int wheelH,
                             bool hasMove, bool hasButtons, bool hasScroll);
    void virtualKeyboardToggleRequested();

  private:
    void onWakeEventSignalled();
    void stepVirtualMouseTick();
    void drainChordsAndProcessPads(bool fromCursorTimer);

    input::GamepadInputProcessor* processor_ = nullptr;
    input::GamepadNavBridge* navBridge_ = nullptr;
#ifdef Q_OS_WIN
    QWinEventNotifier* wakeNotifier_ = nullptr;
#endif
    QTimer* virtualMouseStepTimer_ = nullptr;
    dish::screen::ControllerVirtualMouse virtualMouse_;

    dish::reducer::GamepadOwnershipInputs inputs_{};
    dish::reducer::GamepadOwnershipDecision decision_{};
    QStringList slotIds_;
    bool virtualMouseSwapSticks_ = false;
    std::uint64_t lastVmStepUs_ = 0ULL;
};

} // namespace dish::composer
