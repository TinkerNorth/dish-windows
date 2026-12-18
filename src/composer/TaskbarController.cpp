// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/TaskbarController.h"

#include "source/system/TaskbarGateway.h"

#include <QTimer>

namespace dish::composer {

TaskbarController::TaskbarController(source::TaskbarGateway* gateway, int jumpListDebounceMs,
                                     QObject* parent)
    : QObject(parent), gateway_(gateway), jumpListTimer_(new QTimer(this)),
      jumpListDebounceMs_(jumpListDebounceMs > 0 ? jumpListDebounceMs : 0) {
    jumpListTimer_->setSingleShot(true);
    QObject::connect(jumpListTimer_, &QTimer::timeout, this, &TaskbarController::commitJumpListNow);
}

TaskbarController::~TaskbarController() { stop(); }

void TaskbarController::start() {
    if (started_) { return; }
    started_ = true;
    if (gateway_ == nullptr) { return; }
    gateway_->setOverlay(lastOverlay_);
    overlayApplied_ = true;
    gateway_->setProgress(lastProgress_);
    progressApplied_ = true;
    if (!jumpListPublished_) {
        jumpListDirty_ = true;
        if (jumpListDebounceMs_ <= 0) {
            commitJumpListNow();
        } else {
            jumpListTimer_->start(jumpListDebounceMs_);
        }
    }
}

void TaskbarController::stop() {
    if (!started_) { return; }
    started_ = false;
    jumpListTimer_->stop();
    if (gateway_ == nullptr) { return; }
    gateway_->setOverlay(reducer::TaskbarOverlayState{});
    gateway_->setProgress(reducer::TaskbarProgressState{});
    gateway_->attachWindow(nullptr);
    overlayApplied_ = false;
    progressApplied_ = false;
}

void TaskbarController::attachWindow(void* nativeWindow) {
    if (gateway_ == nullptr) { return; }
    gateway_->attachWindow(nativeWindow);
    if (started_) {
        gateway_->setOverlay(lastOverlay_);
        overlayApplied_ = true;
        gateway_->setProgress(lastProgress_);
        progressApplied_ = true;
    }
}

void TaskbarController::update(const reducer::TaskbarPresentation& presentation) {
    const bool overlayChanged = !overlayApplied_ || presentation.overlay != lastOverlay_;
    const bool progressChanged = !progressApplied_ || presentation.progress != lastProgress_;
    const bool pcsChanged = (!jumpListPublished_ && !jumpListDirty_) ||
                            (jumpListDirty_ ? presentation.pairedPcs != pendingJumpListPcs_
                                            : presentation.pairedPcs != lastJumpListPcs_);

    lastOverlay_ = presentation.overlay;
    lastProgress_ = presentation.progress;
    if (pcsChanged) {
        pendingJumpListPcs_ = presentation.pairedPcs;
        jumpListDirty_ = true;
    }

    if (!started_ || gateway_ == nullptr) { return; }

    if (overlayChanged) {
        gateway_->setOverlay(lastOverlay_);
        overlayApplied_ = true;
    }
    if (progressChanged) {
        gateway_->setProgress(lastProgress_);
        progressApplied_ = true;
    }
    if (pcsChanged) {
        if (jumpListDebounceMs_ <= 0) {
            commitJumpListNow();
        } else {
            jumpListTimer_->start(jumpListDebounceMs_);
        }
    }
}

void TaskbarController::flushJumpList() {
    if (!started_ || !jumpListDirty_) { return; }
    jumpListTimer_->stop();
    commitJumpListNow();
}

void TaskbarController::commitJumpListNow() {
    if (!started_ || gateway_ == nullptr || !jumpListDirty_) { return; }
    if (jumpListPublished_ && pendingJumpListPcs_ == lastJumpListPcs_) {
        jumpListDirty_ = false;
        return;
    }
    lastJumpListPcs_ = pendingJumpListPcs_;
    jumpListPublished_ = true;
    jumpListDirty_ = false;
    gateway_->setJumpList(lastJumpListPcs_);
}

} // namespace dish::composer
