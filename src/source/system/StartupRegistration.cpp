// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/StartupRegistration.h"

#include "update/UpdateHandoff.h"

#include <QDir>

#include <array>
#include <string>
#include <utility>
#include <vector>

// Pulls windows.h, so it stays last: no Win32 macro may reach the Qt headers.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace dish::source {

namespace {

constexpr const wchar_t* kRunSubkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kStartupApprovedRunSubkey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

bool readStartupApproved(const std::wstring& valueName) {
    std::array<std::uint8_t, 64> buffer{};
    auto byteCount = static_cast<DWORD>(buffer.size());
    const LONG status = ::RegGetValueW(HKEY_CURRENT_USER, kStartupApprovedRunSubkey,
                                       valueName.c_str(), RRF_RT_REG_BINARY, nullptr, buffer.data(),
                                       &byteCount);
    if (status != ERROR_SUCCESS) { return true; }
    return isStartupApprovedBytes(buffer.data(), static_cast<std::size_t>(byteCount));
}

void clearDisabledStartupApprovalIfPresent(const std::wstring& valueName) {
    if (readStartupApproved(valueName)) { return; }
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, kStartupApprovedRunSubkey, 0, KEY_SET_VALUE, &key) !=
        ERROR_SUCCESS) {
        return;
    }
    constexpr std::array<std::uint8_t, 12> kApprovedBlob{0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                         0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    ::RegSetValueExW(key, valueName.c_str(), 0, REG_BINARY, kApprovedBlob.data(),
                     static_cast<DWORD>(kApprovedBlob.size()));
    ::RegCloseKey(key);
}

} // namespace

QString formatStartupCommand(const QString& exePath) {
    const QString trimmed = exePath.trimmed();
    if (trimmed.isEmpty()) { return {}; }
    return QStringLiteral("\"%1\" --background").arg(QDir::toNativeSeparators(trimmed));
}

WindowsRunKeyStartupGateway::WindowsRunKeyStartupGateway(ExePathProvider exePathProvider,
                                                         QString valueName)
    : exePathProvider_(std::move(exePathProvider)), valueName_(std::move(valueName)) {
    if (!exePathProvider_) {
        exePathProvider_ = [] { return update::UpdateHandoff::runningExecutablePath(); };
    }
}

StartupStatus WindowsRunKeyStartupGateway::status() const {
    const std::wstring wName = valueName_.toStdWString();
    DWORD byteCount = 0;
    const LONG probe = ::RegGetValueW(HKEY_CURRENT_USER, kRunSubkey, wName.c_str(), RRF_RT_REG_SZ,
                                      nullptr, nullptr, &byteCount);
    if (probe != ERROR_SUCCESS || byteCount <= sizeof(wchar_t)) { return StartupStatus::Disabled; }

    std::vector<wchar_t> buffer((byteCount / sizeof(wchar_t)) + 1U, L'\0');
    const LONG read = ::RegGetValueW(HKEY_CURRENT_USER, kRunSubkey, wName.c_str(), RRF_RT_REG_SZ,
                                     nullptr, buffer.data(), &byteCount);
    if (read != ERROR_SUCCESS || buffer[0] == L'\0') { return StartupStatus::Disabled; }

    if (!readStartupApproved(wName)) { return StartupStatus::BlockedByWindows; }
    return StartupStatus::Enabled;
}

bool WindowsRunKeyStartupGateway::setEnabled(bool enabled) {
    const std::wstring wName = valueName_.toStdWString();
    HKEY key = nullptr;
    const LONG openStatus =
        enabled ? ::RegCreateKeyExW(HKEY_CURRENT_USER, kRunSubkey, 0, nullptr, 0, KEY_SET_VALUE,
                                    nullptr, &key, nullptr)
                : ::RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubkey, 0, KEY_SET_VALUE, &key);
    if (openStatus != ERROR_SUCCESS) { return !enabled && openStatus == ERROR_FILE_NOT_FOUND; }

    bool ok = false;
    if (enabled) {
        const QString command = formatStartupCommand(exePathProvider_());
        if (!command.isEmpty()) {
            const std::wstring wCommand = command.toStdWString();
            const auto* data = reinterpret_cast<const BYTE*>(wCommand.c_str());
            const auto bytes = static_cast<DWORD>((wCommand.size() + 1U) * sizeof(wchar_t));
            const LONG status = ::RegSetValueExW(key, wName.c_str(), 0, REG_SZ, data, bytes);
            ok = status == ERROR_SUCCESS;
        }
    } else {
        const LONG delStatus = ::RegDeleteValueW(key, wName.c_str());
        ok = delStatus == ERROR_SUCCESS || delStatus == ERROR_FILE_NOT_FOUND;
    }

    ::RegCloseKey(key);
    if (enabled && ok) { clearDisabledStartupApprovalIfPresent(wName); }
    return ok;
}

} // namespace dish::source
