// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Asynchronous OS Bluetooth radio probe StateSource (Layer-L3 dish_io).
// Keeps SetupAPI + BluetoothFindFirstRadio + QFutureWatcher completely out of
// src/qml/ while coalescing concurrent refresh requests off the GUI thread.

#pragma once

#include "architecture/Observable.h"
#include "source/system/BluetoothRadioProbe.h"

#include <QFutureWatcher>
#include <QObject>

#include <functional>

namespace dish::source {

class BluetoothRadioSource : public QObject {
    Q_OBJECT

  public:
    using ProbeFn = std::function<BluetoothRadioState()>;

    explicit BluetoothRadioSource(QObject* parent = nullptr);
    explicit BluetoothRadioSource(ProbeFn probeFn, QObject* parent = nullptr);
    ~BluetoothRadioSource() override;

    BluetoothRadioSource(const BluetoothRadioSource&) = delete;
    BluetoothRadioSource& operator=(const BluetoothRadioSource&) = delete;

    const arch::Observable<BluetoothRadioState>& state() const noexcept { return state_; }
    void refresh();

  private:
    void onProbeFinished();

    ProbeFn probeFn_;
    arch::Observable<BluetoothRadioState> state_{BluetoothRadioState{}};
    QFutureWatcher<BluetoothRadioState> watcher_;
    bool inFlight_ = false;
    bool pending_ = false;
};

} // namespace dish::source
