// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Narrow OS seam for binding an install identity to this Windows machine
// (X-1 / WIN-10). Production wires WindowsMachineAnchor from
// AppModel::Surroundings::ofThisPc(); tests inject an in-memory fake so no test
// touches HKLM or %LOCALAPPDATA% outside hermetic isolation.

#pragma once

#include "core/reducer/InstallIdentityVerdict.h"

#include <string>

namespace dish::repository {

class MachineAnchorPort {
  public:
    virtual ~MachineAnchorPort() = default;

    // Reads the local OS machine identifier (e.g. HKLM Cryptography\MachineGuid).
    virtual reducer::AnchorRead readMachineGuid() const = 0;

    // Reads the non-roaming local anchor token (%LOCALAPPDATA%\TinkerNorth\Dish\install-anchor).
    // Distinguishes explicit Missing from transient I/O or corrupt Unreadable.
    virtual reducer::AnchorRead readLocalAnchor() const = 0;

    // Atomically persists a new non-roaming local anchor token.
    virtual bool writeLocalAnchor(const std::string& token) = 0;
};

} // namespace dish::repository
