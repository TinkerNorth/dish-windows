// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// RememberedScreenGrantRepository — persists per-PC protocol 6 screen grant
// memory and last known apps under SettingsKeys::kScreenGrantsKey. Corrupt JSON
// falls back cleanly to an empty map.

#pragma once

#include "Models/Models.h"
#include "architecture/Repository.h"
#include "repository/InstallIdentity.h"

#include <QMap>
#include <QSettings>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace dish::repository {

class RememberedScreenGrantRepository
    : public arch::KeyedRepository<QString, models::RememberedScreenGrant> {
  public:
    explicit RememberedScreenGrantRepository(std::shared_ptr<QSettings> settings = nullptr,
                                             std::shared_ptr<InstallIdentity> identity = nullptr);

    QString keyOf(const models::RememberedScreenGrant& value) const override { return value.id; }

    std::optional<models::RememberedScreenGrant> get(const QString& id) const override;
    std::vector<models::RememberedScreenGrant> all() const override;
    void put(const QString& id, const models::RememberedScreenGrant& value) override;
    void remove(const QString& id) override;
    void clear() override;
    bool isCorrupt() const;

    // Migrates a remembered grant across a PC id change (e.g. legacy ip:port -> mid:...).
    void move(const QString& fromId, const QString& toId);

    using arch::KeyedRepository<QString, models::RememberedScreenGrant>::put;
    using arch::KeyedRepository<QString, models::RememberedScreenGrant>::removeValue;

  private:
    std::optional<QMap<QString, models::RememberedScreenGrant>> readEntries() const;
    void writeEntries(const QMap<QString, models::RememberedScreenGrant>& entries);

    std::shared_ptr<QSettings> settings_;
    std::shared_ptr<InstallIdentity> identity_;
    mutable std::mutex mutex_;
};

} // namespace dish::repository
