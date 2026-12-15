// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Opt-in "Start Dish when Windows starts" registration under HKCU\...\Run with
// --background and truthful Task Manager StartupApproved\Run status detection.
// Default OFF; the installer never writes a Run value and removes any user-set
// entry on uninstall.

#pragma once

#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace dish::source {

enum class StartupStatus : std::uint8_t {
    Disabled,
    Enabled,
    BlockedByWindows,
};

// Pure parser for HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\
// StartupApproved\Run binary values. Windows stores a 12-byte blob whose first
// byte's low bit is 0 when approved (0x02 / 0x06) and 1 when disabled by the
// user in Task Manager or Windows Settings > Apps > Startup (0x03 / 0x07).
// Empty/absent bytes mean Windows has not disabled the entry.
constexpr bool isStartupApprovedBytes(const std::uint8_t* bytes, std::size_t length) noexcept {
    if (bytes == nullptr || length == 0U) { return true; }
    return (bytes[0] & 0x01U) == 0U;
}

// Formats the quoted HKCU\...\Run command line for `exePath` with --background.
QString formatStartupCommand(const QString& exePath);

class StartupGateway {
  public:
    virtual ~StartupGateway() = default;

    virtual StartupStatus status() const = 0;
    virtual bool setEnabled(bool enabled) = 0;
};

class WindowsRunKeyStartupGateway final : public StartupGateway {
  public:
    using ExePathProvider = std::function<QString()>;

    explicit WindowsRunKeyStartupGateway(ExePathProvider exePathProvider = {},
                                         QString valueName = QStringLiteral("Dish"));

    StartupStatus status() const override;
    bool setEnabled(bool enabled) override;

  private:
    ExePathProvider exePathProvider_;
    QString valueName_;
};

} // namespace dish::source
