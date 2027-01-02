// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/WindowsMachineAnchor.h"

#include <QByteArray>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QString>

#include <array>
#include <cstddef>
#include <system_error>
#include <utility>

// Pulls windows.h last so Win32 macros never reach Qt headers.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishMachineAnchor, "dish.identity.anchor")

constexpr const wchar_t* kCryptographySubkey = L"SOFTWARE\\Microsoft\\Cryptography";
constexpr const wchar_t* kMachineGuidValue = L"MachineGuid";
constexpr std::size_t kMaxAnchorFileBytes = 128;

class ScopedHandle {
  public:
    explicit ScopedHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~ScopedHandle() { reset(); }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& other) noexcept
        : handle_(std::exchange(other.handle_, INVALID_HANDLE_VALUE)) {}
    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = std::exchange(other.handle_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }

    void reset() noexcept {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            ::CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
    }

    HANDLE get() const noexcept { return handle_; }
    bool valid() const noexcept { return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr; }

  private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

std::string trimAsciiWhitespace(std::string_view sv) {
    std::size_t start = 0;
    std::size_t end = sv.size();
    const auto isSpace = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    while (start < end && isSpace(sv[start])) { ++start; }
    while (end > start && isSpace(sv[end - 1])) { --end; }
    return std::string(sv.substr(start, end - start));
}

} // namespace

WindowsMachineAnchor::WindowsMachineAnchor(std::filesystem::path anchorFilePath,
                                           std::optional<reducer::AnchorRead> machineGuidOverride)
    : customAnchorPath_(std::move(anchorFilePath)),
      machineGuidOverride_(std::move(machineGuidOverride)) {}

std::filesystem::path WindowsMachineAnchor::defaultAnchorFilePath() {
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (localAppData.isEmpty()) { return {}; }
    return std::filesystem::path(localAppData.toStdWString()) / L"TinkerNorth" / L"Dish" /
           L"install-anchor";
}

std::filesystem::path WindowsMachineAnchor::resolvedAnchorPath() const {
    if (customAnchorPath_.has_value()) { return *customAnchorPath_; }
    return defaultAnchorFilePath();
}

reducer::AnchorRead WindowsMachineAnchor::readMachineGuid() const {
    if (machineGuidOverride_.has_value()) { return *machineGuidOverride_; }
    std::array<wchar_t, 128> buffer{};
    auto byteCount = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    const LSTATUS status =
        ::RegGetValueW(HKEY_LOCAL_MACHINE, kCryptographySubkey, kMachineGuidValue,
                       RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buffer.data(), &byteCount);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        return {reducer::AnchorReadStatus::Missing, {}};
    }
    if (status != ERROR_SUCCESS || byteCount < sizeof(wchar_t)) {
        qCWarning(lcDishMachineAnchor) << "RegGetValueW(MachineGuid) failed:" << status;
        return {reducer::AnchorReadStatus::Unreadable, {}};
    }
    // RegGetValueW guarantees NUL termination; bound length defensively anyway.
    buffer.back() = L'\0';
    const QString text = QString::fromWCharArray(buffer.data());
    const std::string trimmed = trimAsciiWhitespace(text.toUtf8().toStdString());
    if (trimmed.empty()) { return {reducer::AnchorReadStatus::Unreadable, {}}; }
    return {reducer::AnchorReadStatus::Ok, trimmed};
}

reducer::AnchorRead WindowsMachineAnchor::readLocalAnchor() const {
    const std::filesystem::path path = resolvedAnchorPath();
    if (path.empty()) { return {reducer::AnchorReadStatus::Unreadable, {}}; }

    const ScopedHandle file(::CreateFileW(path.c_str(), GENERIC_READ,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return {reducer::AnchorReadStatus::Missing, {}};
        }
        qCWarning(lcDishMachineAnchor) << "CreateFileW(install-anchor) read failed:" << err;
        return {reducer::AnchorReadStatus::Unreadable, {}};
    }

    LARGE_INTEGER fileSize{};
    if (::GetFileSizeEx(file.get(), &fileSize) == FALSE || fileSize.QuadPart <= 0 ||
        static_cast<std::size_t>(fileSize.QuadPart) > kMaxAnchorFileBytes) {
        return {reducer::AnchorReadStatus::Unreadable, {}};
    }

    std::array<char, kMaxAnchorFileBytes> buf{};
    DWORD bytesRead = 0;
    if (::ReadFile(file.get(), buf.data(), static_cast<DWORD>(fileSize.QuadPart), &bytesRead,
                   nullptr) == FALSE ||
        bytesRead == 0) {
        qCWarning(lcDishMachineAnchor) << "ReadFile(install-anchor) failed:" << ::GetLastError();
        return {reducer::AnchorReadStatus::Unreadable, {}};
    }

    const std::string token = trimAsciiWhitespace(std::string_view(buf.data(), bytesRead));
    if (!reducer::isValidAnchorToken(token)) { return {reducer::AnchorReadStatus::Unreadable, {}}; }
    return {reducer::AnchorReadStatus::Ok, token};
}

bool WindowsMachineAnchor::writeLocalAnchor(const std::string& token) {
    if (!reducer::isValidAnchorToken(token)) { return false; }
    const std::filesystem::path path = resolvedAnchorPath();
    if (path.empty()) { return false; }

    std::error_code ec;
    if (const std::filesystem::path parent = path.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            qCWarning(lcDishMachineAnchor)
                << "create_directories(install-anchor) failed:" << ec.value();
            return false;
        }
    }

    std::filesystem::path tmpPath;
    bool writeAndFlushOk = false;
    {
        ScopedHandle file(INVALID_HANDLE_VALUE);
        for (int attempt = 0; attempt < 4; ++attempt) {
            const quint64 nonce = QRandomGenerator::system()->generate64();
            const QString nonceHex =
                QStringLiteral("%1").arg(nonce, 16, 16, QLatin1Char('0')).toLower();
            tmpPath = path.parent_path() /
                      (path.filename().wstring() + L".tmp." +
                       std::to_wstring(::GetCurrentProcessId()) + L"." + nonceHex.toStdWString());
            ScopedHandle candidate(::CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                                 CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (candidate.valid()) {
                file = std::move(candidate);
                break;
            }
            if (::GetLastError() != ERROR_FILE_EXISTS) {
                qCWarning(lcDishMachineAnchor)
                    << "CreateFileW(install-anchor temp) failed:" << ::GetLastError();
                return false;
            }
        }
        if (!file.valid()) {
            qCWarning(lcDishMachineAnchor)
                << "CreateFileW(install-anchor temp) failed after retries";
            return false;
        }
        const std::string content = token + "\n";
        DWORD written = 0;
        const bool writeOk =
            ::WriteFile(file.get(), content.data(), static_cast<DWORD>(content.size()), &written,
                        nullptr) != FALSE &&
            written == static_cast<DWORD>(content.size());
        writeAndFlushOk = writeOk && ::FlushFileBuffers(file.get()) != FALSE;
        if (!writeAndFlushOk) {
            qCWarning(lcDishMachineAnchor)
                << "WriteFile/FlushFileBuffers(install-anchor) failed:" << ::GetLastError();
        }
    }

    // `file` is now closed, so removing the temporary file cannot hit ERROR_SHARING_VIOLATION.
    if (!writeAndFlushOk) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    if (::MoveFileExW(tmpPath.c_str(), path.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
        qCWarning(lcDishMachineAnchor) << "MoveFileExW(install-anchor) failed:" << ::GetLastError();
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    return true;
}

} // namespace dish::source
