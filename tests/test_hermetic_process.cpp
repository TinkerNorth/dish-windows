// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticProcess.cpp from the inside: what the code under test saves stays in this process.

#include "InstalledCatalog.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QString>

// Pulls windows.h, so it stays last: no Win32 macro may reach the Qt headers.
#include <windows.h>

#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

bool hasValue(HKEY user, const std::wstring& subkey, const wchar_t* name) {
    return ::RegGetValueW(user, subkey.c_str(), name, RRF_RT_ANY, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

// HermeticProcess.cpp leaves this mark in the hive it makes, and nowhere else.
bool inThePrivateHive() {
    return hasValue(HKEY_CURRENT_USER, L"Software\\DishTests", L"PrivateHive");
}

// Stands for a QSettings or a store at namespace scope in any test file: made before main, and
// gone after it.
struct StaticObject {
    const bool madeInThePrivateHive = inThePrivateHive();
    ~StaticObject() {
        if (inThePrivateHive()) { return; }
        std::fputs("a static object outlived the private hive\n", stderr);
        std::_Exit(EXIT_FAILURE);
    }
};
const StaticObject staticObject;

// A test process's folder, as far as its name goes.
fs::path folderOf(const wchar_t* whom) {
    const fs::path folder = fs::temp_directory_path() / (std::wstring(L"dish-tests-") + whom +
                                                         std::to_wstring(::GetCurrentProcessId()));
    fs::create_directories(folder / L"LOCALAPPDATA");
    return folder;
}

} // namespace

TEST_CASE("A static object in a test file never sees the person's registry", "[hermetic]") {
    CHECK(staticObject.madeInThePrivateHive); // its destructor checks the way out
}

TEST_CASE("What the code under test saves stays out of the person's registry", "[hermetic]") {
    REQUIRE(inThePrivateHive()); // without it the case ends before it writes anything

    HKEY person = nullptr; // the real hive, whatever HKEY_CURRENT_USER stands for here
    REQUIRE(::RegOpenCurrentUser(KEY_READ, &person) == ERROR_SUCCESS);
    for (const QString organization : {QStringLiteral("Dish"), QStringLiteral("TinkerNorth")}) {
        QSettings(organization, QStringLiteral("Dish")).setValue(QStringLiteral("probe"), 1);
        const std::wstring subkey = L"Software\\" + organization.toStdWString() + L"\\Dish";
        CHECK(hasValue(HKEY_CURRENT_USER, subkey, L"probe"));
        CHECK_FALSE(hasValue(person, subkey, L"probe"));
    }
    ::RegCloseKey(person);
}

TEST_CASE("The code under test looks for its files outside the person's profile", "[hermetic]") {
    PWSTR person = nullptr;
    REQUIRE(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &person) == S_OK);
    CHECK(qEnvironmentVariable("LOCALAPPDATA") != QString::fromWCharArray(person));
    ::CoTaskMemFree(person);
    CHECK(QStandardPaths::isTestModeEnabled());
}

TEST_CASE("The next test process clears away what dead ones left", "[hermetic]") {
    dish::test::ensureApp();
    const fs::path killed = folderOf(L"killed-");
    std::ofstream(killed / L"hkcu.dat").put('x'); // which nobody holds open
    const fs::path halfCleared = folderOf(L"half-cleared-");
    fs::last_write_time(halfCleared, fs::file_time_type::clock::now() - std::chrono::minutes(2));
    const fs::path starting = folderOf(L"starting-"); // its hive comes next

    REQUIRE(QProcess::execute(QCoreApplication::applicationFilePath(),
                              {QStringLiteral("--libidentify")}) == 0);

    CHECK_FALSE(fs::exists(killed));
    CHECK_FALSE(fs::exists(halfCleared));
    CHECK(fs::exists(starting));
    CHECK(fs::exists(qEnvironmentVariable("APPDATA").toStdWString())); // of this process, alive
    for (const fs::path& folder : {killed, halfCleared, starting}) { fs::remove_all(folder); }
}

TEST_CASE("A test process that gets no folder of its own never reaches main", "[hermetic]") {
    dish::test::ensureApp();
    const QString own = qEnvironmentVariable("LOCALAPPDATA");
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TMP"), own + QStringLiteral("/nowhere"));
    environment.insert(QStringLiteral("TEMP"), own + QStringLiteral("/nowhere"));

    QProcess next;
    next.setProcessEnvironment(environment);
    next.setWorkingDirectory(own); // which takes the folder of a process that goes on regardless
    next.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--libidentify")});
    REQUIRE(next.waitForFinished());

    CHECK(next.exitCode() == EXIT_FAILURE);
    CHECK(next.readAllStandardError().contains(
        "finding the temporary folder failed; refusing to test on the real settings"));
    CHECK(next.readAllStandardOutput().isEmpty()); // where main() says what it is
}
