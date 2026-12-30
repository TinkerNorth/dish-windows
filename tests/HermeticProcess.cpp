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

class HermeticProcess {
  public:
    HermeticProcess() {
        LARGE_INTEGER ticks{};
        QueryPerformanceCounter(&ticks);
        std::error_code error;
        root_ = fs::temp_directory_path(error) /
                (L"dish-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(ticks.QuadPart));
        require(fs::create_directory(root_, error), "creating a profile folder");

        require(RegLoadAppKeyW((root_ / L"hkcu.dat").c_str(), &hive_, KEY_ALL_ACCESS,
                               REG_PROCESS_APPKEY, 0) == ERROR_SUCCESS,
                "loading a private registry hive");
        require(RegOverridePredefKey(HKEY_CURRENT_USER, hive_) == ERROR_SUCCESS &&
                    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\DishTests", L"PrivateHive",
                                    REG_SZ, L"", sizeof(wchar_t)) == ERROR_SUCCESS,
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
