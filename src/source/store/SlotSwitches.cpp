// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/store/SlotSwitches.h"

#include <QString>

#include <optional>

namespace dish::source {

namespace {

void carrySwitch(SlotToggleStore& store, const std::string& fromSlotId,
                 const std::string& toSlotId) {
    const auto found =
        store.state().read([&fromSlotId](const SlotToggleMap& switches) -> std::optional<bool> {
            const auto it = switches.find(fromSlotId);
            return it == switches.end() ? std::nullopt : std::optional<bool>(it->second);
        });
    if (!found.has_value()) {
        store.forget(toSlotId);
        return;
    }
    store.setEnabled(toSlotId, *found);
}

void carrySwitch(QtSlotToggleStore& store, const QString& fromSlotId, const QString& toSlotId) {
    const auto found =
        store.state().read([&fromSlotId](const QtSlotToggleMap& switches) -> std::optional<bool> {
            const auto it = switches.find(fromSlotId);
            return it == switches.end() ? std::nullopt : std::optional<bool>(it->second);
        });
    if (!found.has_value()) {
        store.forget(toSlotId);
        return;
    }
    store.setEnabled(toSlotId, *found);
}

} // namespace

void carrySlotSwitches(const SlotSwitchStores& stores, const std::string& fromSlotId,
                       const std::string& toSlotId) {
    carrySwitch(stores.motion, fromSlotId, toSlotId);
    carrySwitch(stores.rumble, QString::fromStdString(fromSlotId),
                QString::fromStdString(toSlotId));
    carrySwitch(stores.lightbar, QString::fromStdString(fromSlotId),
                QString::fromStdString(toSlotId));
    carrySwitch(stores.mic, fromSlotId, toSlotId);
    carrySwitch(stores.speaker, fromSlotId, toSlotId);
}

} // namespace dish::source
