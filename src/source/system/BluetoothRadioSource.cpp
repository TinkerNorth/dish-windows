// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/BluetoothRadioSource.h"

#include <QtConcurrent/QtConcurrent>

#include <utility>

namespace dish::source {

BluetoothRadioSource::BluetoothRadioSource(QObject* parent)
    : BluetoothRadioSource([] { return probeBluetoothRadio(); }, parent) {}

BluetoothRadioSource::BluetoothRadioSource(ProbeFn probeFn, QObject* parent)
    : QObject(parent), probeFn_(std::move(probeFn)) {
    QObject::connect(&watcher_, &QFutureWatcherBase::finished, this,
                     &BluetoothRadioSource::onProbeFinished);
}

BluetoothRadioSource::~BluetoothRadioSource() {
    QObject::disconnect(&watcher_, nullptr, this, nullptr);
    if (watcher_.isRunning()) { watcher_.waitForFinished(); }
}

void BluetoothRadioSource::refresh() {
    if (!probeFn_) { return; }
    if (inFlight_) {
        pending_ = true;
        return;
    }
    inFlight_ = true;
    pending_ = false;
    auto probe = probeFn_;
    watcher_.setFuture(QtConcurrent::run([probe = std::move(probe)] { return probe(); }));
}

void BluetoothRadioSource::onProbeFinished() {
    inFlight_ = false;
    state_.set(watcher_.result());
    if (pending_) {
        pending_ = false;
        refresh();
    }
}

} // namespace dish::source
