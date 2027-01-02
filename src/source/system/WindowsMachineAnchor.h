// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Windows implementation of repository::MachineAnchorPort (X-1 / WIN-10).
// Combines two non-roaming local signals:
//   1. HKLM\SOFTWARE\Microsoft\Cryptography\MachineGuid (read-only, 64-bit view,
//      never stored raw or transmitted — only hashed with a domain prefix).
//   2. A non-roaming local anchor file at %LOCALAPPDATA%\TinkerNorth\Dish\install-anchor
//      resolved via LOCALAPPDATA so HermeticProcess redirects it cleanly in tests.

#pragma once

#include "repository/MachineAnchorPort.h"

#include <filesystem>
#include <optional>
#include <string>

namespace dish::source {

class WindowsMachineAnchor final : public repository::MachineAnchorPort {
  public:
    // Default constructor uses HKLM MachineGuid and %LOCALAPPDATA%\TinkerNorth\Dish\install-anchor.
    WindowsMachineAnchor() = default;

    // Explicit path/guid seam for contract tests over temporary folders and locked files.
    explicit WindowsMachineAnchor(
        std::filesystem::path anchorFilePath,
        std::optional<reducer::AnchorRead> machineGuidOverride = std::nullopt);

    reducer::AnchorRead readMachineGuid() const override;
    reducer::AnchorRead readLocalAnchor() const override;
    bool writeLocalAnchor(const std::string& token) override;

    static std::filesystem::path defaultAnchorFilePath();

  private:
    std::filesystem::path resolvedAnchorPath() const;

    std::optional<std::filesystem::path> customAnchorPath_;
    std::optional<reducer::AnchorRead> machineGuidOverride_;
};

} // namespace dish::source
