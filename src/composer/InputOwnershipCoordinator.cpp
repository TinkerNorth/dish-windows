// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/InputOwnershipCoordinator.h"

#include "Input/GamepadInputProcessor.h"
#include "Input/GamepadNavBridge.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/MoonlightControl.h"

#include <QTimer>
#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>

namespace dish::composer {

namespace {

constexpr int kVirtualMouseStepMs = 16;
constexpr int kStickDeflectionThreshold = 4'500;

std::uint64_t steadyNowUs() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool stickDeflected(std::int16_t lx, std::int16_t ly, std::int16_t rx, std::int16_t ry) noexcept {
    return std::abs(static_cast<int>(lx)) >= kStickDeflectionThreshold ||
           std::abs(static_cast<int>(ly)) >= kStickDeflectionThreshold ||
           std::abs(static_cast<int>(rx)) >= kStickDeflectionThreshold ||
           std::abs(static_cast<int>(ry)) >= kStickDeflectionThreshold;
}

} // namespace

InputOwnershipCoordinator::InputOwnershipCoordinator(input::GamepadInputProcessor* processor,
                                                     input::GamepadNavBridge* navBridge,
                                                     QObject* parent)
    : QObject(parent), processor_(processor), navBridge_(navBridge),
      virtualMouseStepTimer_(new QTimer(this)) {
    virtualMouseStepTimer_->setInterval(kVirtualMouseStepMs);
    QObject::connect(virtualMouseStepTimer_, &QTimer::timeout, this,
                     &InputOwnershipCoordinator::stepVirtualMouseTick);

#ifdef Q_OS_WIN
    if (processor_ != nullptr && processor_->wakeEventHandle() != nullptr) {
        wakeNotifier_ = new QWinEventNotifier(processor_->wakeEventHandle(), this);
        QObject::connect(wakeNotifier_, &QWinEventNotifier::activated, this,
                         &InputOwnershipCoordinator::onWakeEventSignalled);
    }
#endif
}

InputOwnershipCoordinator::~InputOwnershipCoordinator() {
    if (virtualMouseStepTimer_ != nullptr) { virtualMouseStepTimer_->stop(); }
#ifdef Q_OS_WIN
    if (wakeNotifier_ != nullptr) { wakeNotifier_->setEnabled(false); }
#endif
    if (processor_ != nullptr) {
        processor_->setUiWakeActive(false);
        processor_->setChordsEnabled(false);
        processor_->setRemoteGamepadPaused(false);
    }
}

void InputOwnershipCoordinator::updateContext(const dish::reducer::GamepadOwnershipInputs& inputs,
                                              const QStringList& slotIds,
                                              bool virtualMouseSwapSticks) {
    inputs_ = inputs;
    slotIds_ = slotIds;
    virtualMouseSwapSticks_ = virtualMouseSwapSticks;

    const auto next = dish::reducer::resolveGamepadOwnership(inputs_);
    const bool prevVm = decision_.enableVirtualMouse;
    const bool prevNav = decision_.enableGamepadUiNav;
    decision_ = next;

    if (processor_ != nullptr) {
        processor_->setRemoteGamepadPaused(decision_.pauseRemoteGamepad);
        processor_->setChordsEnabled(decision_.enablePlayChords);
        const bool needWake =
            !slotIds_.isEmpty() && (decision_.enableGamepadUiNav || decision_.enableVirtualMouse ||
                                    decision_.enablePlayChords);
        processor_->setUiWakeActive(needWake);
#ifdef Q_OS_WIN
        if (wakeNotifier_ != nullptr) { wakeNotifier_->setEnabled(needWake); }
#endif
    }

    if (navBridge_ != nullptr) {
        navBridge_->setStreamingUnobstructedGameMode(!decision_.enableGamepadUiNav);
        if (prevNav && !decision_.enableGamepadUiNav) { navBridge_->resetUiState(); }
    }

    if (prevVm && !decision_.enableVirtualMouse) { resetVirtualMouse(); }
}

void InputOwnershipCoordinator::resetVirtualMouse() {
    virtualMouse_.reset();
    lastVmStepUs_ = 0ULL;
    if (virtualMouseStepTimer_ != nullptr && virtualMouseStepTimer_->isActive()) {
        virtualMouseStepTimer_->stop();
    }
}

void InputOwnershipCoordinator::onWakeEventSignalled() {
    if (processor_ == nullptr) { return; }
    processor_->acknowledgeWake();
    drainChordsAndProcessPads(/*fromCursorTimer=*/false);
}

void InputOwnershipCoordinator::stepVirtualMouseTick() {
    if (!decision_.enableVirtualMouse || slotIds_.isEmpty() || processor_ == nullptr) {
        resetVirtualMouse();
        return;
    }
    drainChordsAndProcessPads(/*fromCursorTimer=*/true);
}

void InputOwnershipCoordinator::drainChordsAndProcessPads(bool fromCursorTimer) {
    if (processor_ == nullptr) { return; }

    // 1. Drain any zero-leak hot-path chord detections first.
    const std::uint32_t chords = processor_->consumePendingChords();
    if (chords != 0U && navBridge_ != nullptr) {
        if ((chords & input::GamepadInputProcessor::kChordToggleOverlay) != 0U) {
            navBridge_->emitCommandOverlayChord();
        }
        if ((chords & input::GamepadInputProcessor::kChordToggleInputMode) != 0U) {
            navBridge_->emitModeToggleChord();
        }
        if ((chords & input::GamepadInputProcessor::kChordSendGuide) != 0U) {
            navBridge_->emitGuideChord();
        }
    }

    if (slotIds_.isEmpty()) { return; }
    const std::uint64_t nowUs = steadyNowUs();

    // 2. Multi-pad UI navigation (Handheld Mode ONLY, strictly gated by reducer).
    if (!fromCursorTimer && decision_.enableGamepadUiNav && navBridge_ != nullptr) {
        const std::size_t count = std::min<std::size_t>(static_cast<std::size_t>(slotIds_.size()),
                                                        input::GamepadNavBridge::kMaxUiPads);
        for (std::size_t i = 0U; i < count; ++i) {
            const auto insp =
                processor_->inspect(slotIds_.at(static_cast<qsizetype>(i)).toStdString());
            if (!insp.wire.has_value()) { continue; }
            const auto& w = *insp.wire;
            navBridge_->processUiButtonsForPad(i, w.wButtons, w.lx, w.ly, nowUs);
        }
    }

    // 3. Desktop Mode Virtual Mouse (unobstructed Play window in Desktop Mode).
    if (decision_.enableVirtualMouse) {
        const auto insp = processor_->inspect(slotIds_.first().toStdString());
        if (insp.wire.has_value()) {
            const auto& w = *insp.wire;
            const double dtSec =
                (lastVmStepUs_ > 0ULL && nowUs > lastVmStepUs_)
                    ? std::clamp(static_cast<double>(nowUs - lastVmStepUs_) * 1e-6, 0.001, 0.05)
                    : 0.016;
            const auto btns = static_cast<unsigned int>(w.wButtons);
            dish::screen::VirtualMouseInput vmIn{};
            vmIn.lsX = w.lx;
            vmIn.lsY = w.ly;
            vmIn.rsX = w.rx;
            vmIn.rsY = w.ry;
            vmIn.lt = w.lt;
            vmIn.rt = w.rt;
            vmIn.btnA = (btns & moonlight::kBtnA) != 0U;
            vmIn.btnB = (btns & moonlight::kBtnB) != 0U;
            vmIn.btnX = (btns & moonlight::kBtnX) != 0U;
            vmIn.btnY = (btns & moonlight::kBtnY) != 0U;
            vmIn.swapSticks = virtualMouseSwapSticks_;
            const auto out =
                virtualMouse_.step(vmIn, dtSec, static_cast<std::uint32_t>(nowUs & 0xFFFFFFFFULL));
            lastVmStepUs_ = nowUs;

            if (out.emitPointerAbs) {
                const auto flags = static_cast<unsigned int>(out.pointerAbs.flags);
                emit pointerAbsGenerated(
                    static_cast<double>(out.pointerAbs.normX) / 65535.0,
                    static_cast<double>(out.pointerAbs.normY) / 65535.0,
                    static_cast<int>(out.pointerAbs.buttons),
                    static_cast<int>(out.pointerAbs.wheelV),
                    static_cast<int>(out.pointerAbs.wheelH),
                    (flags & static_cast<unsigned int>(proto7::kPtrAbsFlagHasMove)) != 0U,
                    (flags & static_cast<unsigned int>(proto7::kPtrAbsFlagHasButtons)) != 0U,
                    (flags & static_cast<unsigned int>(proto7::kPtrAbsFlagHasScroll)) != 0U);
            }
            if (out.toggleOsk) { emit virtualKeyboardToggleRequested(); }

            // Only keep the 60 Hz continuous cursor integration timer armed while
            // a stick is actively deflected; zero idle wakeups at rest!
            const bool activeStick = stickDeflected(w.lx, w.ly, w.rx, w.ry);
            if (activeStick) {
                if (!virtualMouseStepTimer_->isActive()) { virtualMouseStepTimer_->start(); }
            } else if (virtualMouseStepTimer_->isActive()) {
                virtualMouseStepTimer_->stop();
                lastVmStepUs_ = 0ULL;
            }
        }
    }
}

} // namespace dish::composer
