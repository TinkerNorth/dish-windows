// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable (tests/CMakeLists.txt adds it). Before anything else runs, the
// process gets a registry hive and a profile folder of its own, so no test can read or write the
// settings of the person running it. Production code opens QSettings("Dish", "Dish") and
// %LOCALAPPDATA% by itself, so a test that forgets to inject a store lands here instead of in the
// real one.

#include "BeforeStaticObjects.h"

#include <windows.h>

#ifdef QT_CORE_LIB
#include <QStandardPaths>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;

void require(bool done, const char* step) {
    if (done) { return; }
    std::fprintf(stderr, "HermeticProcess: %s failed; refusing to test on the real settings\n",
                 step);
    std::_Exit(EXIT_FAILURE); // not abort(), whose debug dialog would hang an unattended run
}

constexpr const wchar_t* kHive = L"hkcu.dat";

// Whether the process a folder was made for is gone. Windows holds a hive's file for as long as the
// process that loaded it lives, so a file that can be deleted says so. The process id in the name
// would not: Windows hands ids out again. A folder without the file is still being made, or was
// cleared by half, and a minute tells those apart.
bool isNobodys(const fs::path& folder) {
    if (DeleteFileW((folder / kHive).c_str()) != FALSE) { return true; }
    if (GetLastError() != ERROR_FILE_NOT_FOUND) { return false; }
    std::error_code error;
    const auto touched = fs::last_write_time(folder, error);
    return !error && fs::file_time_type::clock::now() - touched > std::chrono::minutes(1);
}

// A run that crashed or was killed could not clear up after itself.
void clearAwayTheDead(const fs::path& temp) {
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW((temp / L"dish-tests-*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) { return; }
    do {
        const fs::path folder = temp / found.cFileName;
        std::error_code error;
        if (isNobodys(folder)) { fs::remove_all(folder, error); }
    } while (FindNextFileW(search, &found) != FALSE);
    FindClose(search);
}

class HermeticProcess {
  public:
    HermeticProcess() {
        LARGE_INTEGER ticks{};
        QueryPerformanceCounter(&ticks);
        std::error_code error;
        const fs::path temp = fs::temp_directory_path(error);
        require(!error, "finding the temporary folder");
        clearAwayTheDead(temp);
        root_ = temp / (L"dish-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                        std::to_wstring(ticks.QuadPart));
        require(fs::create_directory(root_, error), "creating a profile folder");

        require(RegLoadAppKeyW((root_ / kHive).c_str(), &hive_, KEY_ALL_ACCESS, REG_PROCESS_APPKEY,
                               0) == ERROR_SUCCESS,
                "loading a private registry hive");
        // The mark goes in by the hive's own handle, so it can never end up in the real registry.
        require(RegSetKeyValueW(hive_, L"Software\\DishTests", L"PrivateHive", REG_SZ, L"",
                                sizeof(wchar_t)) == ERROR_SUCCESS &&
                    RegOverridePredefKey(HKEY_CURRENT_USER, hive_) == ERROR_SUCCESS,
                "replacing HKEY_CURRENT_USER");

        for (const wchar_t* variable : {L"LOCALAPPDATA", L"APPDATA"}) {
            const fs::path folder = root_ / variable;
            require(fs::create_directory(folder, error) &&
                        _wputenv_s(variable, folder.c_str()) == 0,
                    "redirecting the profile folders");
        }
        // Qt keeps compiled QML in the profile; a developer's own DSN would arm crash uploads.
        require(_wputenv_s(L"QML_DISK_CACHE_PATH", (root_ / L"qmlcache").c_str()) == 0 &&
                    _wputenv_s(L"SENTRY_DSN", L"") == 0,
                "setting the environment");
#ifdef QT_CORE_LIB
        QStandardPaths::setTestModeEnabled(true);
#endif
    }

    ~HermeticProcess() {
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        RegCloseKey(hive_);
        // Windows lets go of the hive's files a moment after the hive itself.
        for (int attempt = 0; attempt < 20; ++attempt) {
            std::error_code error;
            fs::remove_all(root_, error);
            if (!error) { return; }
            Sleep(10);
        }
    }

    HermeticProcess(const HermeticProcess&) = delete;
    HermeticProcess& operator=(const HermeticProcess&) = delete;
    HermeticProcess(HermeticProcess&&) = delete;
    HermeticProcess& operator=(HermeticProcess&&) = delete;

  private:
    fs::path root_;
    HKEY hive_ = nullptr;
};

void enterPrivateProfile() { static const HermeticProcess process; }

} // namespace

DISH_BEFORE_STATIC_OBJECTS(enterPrivateProfile)
