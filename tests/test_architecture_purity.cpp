// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Static architecture & purity enforcement for Dish 1.0 (D-26, D-72, D-75, D-76, D-77):
// - Zero `import QtQuick.Controls.Basic` in QML (FluentWinUI3 is the sole style).
// - Zero lint/compiler suppressions (`NOLINT`, `#pragma warning(disable)`, `qmllint` disables).
// - Zero `App.` domain references inside `src/qml/kit/` (except `KitGallery.qml`).
// - Exact 3-file `Dish.Kit.Face` adapter module.
// - Zero retired `Tokens.textMeta` / `Tokens.textChip` sub-12px references.
// - Zero bundled Inter TTFs and zero Inter font references in `packaging/dish.qrc`.
// - Crash reporting defaults OFF (opt-in per D-72).
// - Test-only `tests/fixtures/i18n/dish_en_XA.ts` exists and never enters production CMake.
// - Every `src/` C++/QML file carries an SPDX LGPL-3.0-or-later header.

#include "source/store/CrashReportingStore.h"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path repoRoot() { return fs::path(DISH_REPO_ROOT); }

std::string readText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

TEST_CASE("QML uses FluentWinUI3 with zero bare QtQuick.Controls.Basic imports",
          "[architecture][qml]") {
    const fs::path qmlDir = repoRoot() / "src" / "qml";
    REQUIRE(fs::exists(qmlDir));
    for (const auto& entry : fs::recursive_directory_iterator(qmlDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".qml") { continue; }
        const std::string text = readText(entry.path());
        INFO("file: " << entry.path().string());
        CHECK(text.find("import QtQuick.Controls.Basic") == std::string::npos);
        CHECK(text.find("Tokens.textMeta") == std::string::npos);
        CHECK(text.find("Tokens.textChip") == std::string::npos);
        CHECK(text.find("qmllint disable") == std::string::npos);
    }
    const std::string checkQmlScript = readText(repoRoot() / "scripts" / "check-qml.ps1");
    CHECK(checkQmlScript.find("--max-warnings 0") != std::string::npos);
}

TEST_CASE("Dish.Kit.Face consists of exactly the 3 Windows adapter files",
          "[architecture][qml][face]") {
    const fs::path faceDir = repoRoot() / "src" / "qml" / "kit" / "face";
    REQUIRE(fs::exists(faceDir));
    std::set<std::string> files;
    for (const auto& entry : fs::directory_iterator(faceDir)) {
        if (entry.is_regular_file()) { files.insert(entry.path().filename().string()); }
    }
    CHECK(files == std::set<std::string>{"ButtonFace.qml", "ControlFace.qml", "FocusFace.qml"});
}

TEST_CASE("src/qml/kit carries zero App.* domain references (except KitGallery.qml)",
          "[architecture][qml][kit]") {
    const fs::path kitDir = repoRoot() / "src" / "qml" / "kit";
    REQUIRE(fs::exists(kitDir));
    for (const auto& entry : fs::recursive_directory_iterator(kitDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".qml") { continue; }
        if (entry.path().filename() == "KitGallery.qml") { continue; }
        std::ifstream in(entry.path());
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            INFO("kit file: " << entry.path().string() << ":" << lineNo);
            CHECK(line.find("App.") == std::string::npos);
        }
    }
}

TEST_CASE("Zero lint/compiler suppressions and valid SPDX headers across src/",
          "[architecture][purity]") {
    const fs::path srcDir = repoRoot() / "src";
    REQUIRE(fs::exists(srcDir));
    for (const auto& entry : fs::recursive_directory_iterator(srcDir)) {
        if (!entry.is_regular_file()) { continue; }
        const auto ext = entry.path().extension();
        if (ext != ".h" && ext != ".cpp" && ext != ".qml") { continue; }
        const std::string text = readText(entry.path());
        INFO("source file: " << entry.path().string());
        CHECK(text.find("SPDX-License-Identifier: LGPL-3.0-or-later") != std::string::npos);
        CHECK(text.find("NOLINT") == std::string::npos);
        CHECK(text.find("#pragma warning(disable") == std::string::npos);
    }
}

TEST_CASE("Bundled Inter TTFs are removed and system fonts are used", "[architecture][fonts]") {
    const fs::path qrc = repoRoot() / "packaging" / "dish.qrc";
    REQUIRE(fs::exists(qrc));
    CHECK(readText(qrc).find("Inter-") == std::string::npos);

    const fs::path fontsDir = repoRoot() / "packaging" / "fonts";
    if (fs::exists(fontsDir)) {
        for (const auto& entry : fs::directory_iterator(fontsDir)) {
            INFO("font file: " << entry.path().string());
            CHECK(entry.path().filename().string().find("Inter") == std::string::npos);
        }
    }
}

TEST_CASE("Crash reporting is strictly opt-in and en_XA stays test-only (D-72, D-77)",
          "[architecture][privacy][i18n]") {
    CHECK_FALSE(dish::source::CrashReportingStore::kDefaultEnabled);

    const fs::path xaFixture = repoRoot() / "tests" / "fixtures" / "i18n" / "dish_en_XA.ts";
    CHECK(fs::exists(xaFixture));

    const std::string cmakeText = readText(repoRoot() / "CMakeLists.txt");
    CHECK(cmakeText.find("dish_en_XA") == std::string::npos);
}

TEST_CASE("Hot-path subsystems contain zero raw std::mutex, QMutex, or std::condition_variable",
          "[architecture][hotpath][locks]") {
    const fs::path srcDir = repoRoot() / "src";
    const std::vector<fs::path> hotDirs = {
        srcDir / "Input",
        srcDir / "core" / "screen",
        srcDir / "core" / "audio",
        srcDir / "core" / "input",
        srcDir / "core" / "moonlight",
        srcDir / "source" / "audio",
        srcDir / "source" / "screen",
        srcDir / "source" / "usb",
    };
    const std::vector<fs::path> hotFiles = {
        srcDir / "app" / "SlotRouter.h",
        srcDir / "app" / "SlotRouter.cpp",
        srcDir / "Network" / "SatelliteClient.h",
        srcDir / "Network" / "SatelliteClient.cpp",
        srcDir / "Network" / "SatelliteSender.h",
        srcDir / "Network" / "SatelliteSender.cpp",
        srcDir / "Network" / "MoonlightControlChannel.h",
        srcDir / "Network" / "MoonlightControlChannel.cpp",
        srcDir / "Network" / "MoonlightMediaReceiver.h",
        srcDir / "Network" / "MoonlightMediaReceiver.cpp",
        srcDir / "Network" / "MoonlightSession.h",
        srcDir / "Network" / "MoonlightSession.cpp",
        srcDir / "core" / "moonlight" / "MoonlightVideoStream.h",
        srcDir / "core" / "moonlight" / "MoonlightVideoStream.cpp",
        srcDir / "core" / "moonlight" / "MoonlightAudioStream.h",
        srcDir / "core" / "moonlight" / "MoonlightAudioStream.cpp",
        srcDir / "source" / "input" / "DesktopInputCapture.h",
        srcDir / "source" / "input" / "DesktopInputCapture.cpp",
        srcDir / "qml" / "DirectDxgiPresenter.h",
        srcDir / "qml" / "DirectDxgiPresenter.cpp",
        srcDir / "qml" / "ScreenVideoItem.h",
        srcDir / "qml" / "ScreenVideoItem.cpp",
    };

    auto inspectFile = [](const fs::path& file) {
        std::ifstream in(file);
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            INFO("hot-path file: " << file.string() << ":" << lineNo);
            CHECK(line.find("std::mutex") == std::string::npos);
            CHECK(line.find("QMutex") == std::string::npos);
            CHECK(line.find("std::condition_variable") == std::string::npos);
            CHECK(line.find("Observable<") == std::string::npos);
            CHECK(line.find("QVariant") == std::string::npos);
            if (file.filename() == "DirectDxgiPresenter.cpp") {
                CHECK(line.find("QMetaObject::invokeMethod") == std::string::npos);
            }
        }
    };

    for (const auto& dir : hotDirs) {
        REQUIRE(fs::exists(dir));
        for (const auto& entry : fs::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) { continue; }
            const auto ext = entry.path().extension();
            if (ext != ".h" && ext != ".cpp") { continue; }
            inspectFile(entry.path());
        }
    }
    for (const auto& file : hotFiles) {
        REQUIRE(fs::exists(file));
        inspectFile(file);
    }

    // Verify ScreenVideoItem drives steady-state frames from frameSwapped via
    // ScreenVideoWakeGate rather than per-frame QMetaObject::invokeMethod.
    const std::string videoItemCpp = readText(srcDir / "qml" / "ScreenVideoItem.cpp");
    CHECK(videoItemCpp.find("frameSwapped") != std::string::npos);
    CHECK(videoItemCpp.find("wakeGate_.consumeWakeOnProduce()") != std::string::npos);
}

TEST_CASE("src/core and src/architecture contain zero Qt header includes",
          "[architecture][core][purity]") {
    const fs::path srcDir = repoRoot() / "src";
    for (const auto& sub : {"architecture", "core"}) {
        const fs::path dir = srcDir / sub;
        REQUIRE(fs::exists(dir));
        for (const auto& entry : fs::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) { continue; }
            const auto ext = entry.path().extension();
            if (ext != ".h" && ext != ".hpp" && ext != ".cpp") { continue; }
            std::ifstream in(entry.path());
            REQUIRE(in.good());
            std::string line;
            int lineNo = 0;
            while (std::getline(in, line)) {
                ++lineNo;
                const auto firstNonWs = line.find_first_not_of(" \t\r");
                if (firstNonWs == std::string::npos) { continue; }
                if (line.compare(firstNonWs, 8, "#include") != 0) { continue; }
                INFO("core/architecture file: " << entry.path().string() << ":" << lineNo);
                CHECK(line.find("<Q") == std::string::npos);
                CHECK(line.find("<Qt") == std::string::npos);
            }
        }
    }
}

TEST_CASE("src/composer contains zero qml/ includes, zero UI/ includes, zero QVariant, and zero "
          "tr() calls",
          "[architecture][composer][purity]") {
    const fs::path composerDir = repoRoot() / "src" / "composer";
    REQUIRE(fs::exists(composerDir));
    auto containsTrCall = [](const std::string& s) {
        std::size_t pos = 0;
        while ((pos = s.find("tr(", pos)) != std::string::npos) {
            if (pos == 0) { return true; }
            const unsigned char prev = static_cast<unsigned char>(s[pos - 1]);
            if (std::isalnum(prev) == 0 && prev != '_') { return true; }
            pos += 3;
        }
        return false;
    };
    for (const auto& entry : fs::recursive_directory_iterator(composerDir)) {
        if (!entry.is_regular_file()) { continue; }
        const auto ext = entry.path().extension();
        if (ext != ".h" && ext != ".cpp") { continue; }
        std::ifstream in(entry.path());
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            INFO("composer file: " << entry.path().string() << ":" << lineNo);
            CHECK(line.find("\"qml/") == std::string::npos);
            CHECK(line.find("\"UI/") == std::string::npos);
            CHECK(line.find("<QtQuick") == std::string::npos);
            CHECK(line.find("<QtQml") == std::string::npos);
            CHECK(line.find("QGuiApplication") == std::string::npos);
            CHECK(line.find("QVariant") == std::string::npos);
            CHECK_FALSE(containsTrCall(line));
            CHECK(line.find("QCoreApplication::translate") == std::string::npos);
        }
    }
}

TEST_CASE("Zero em-dashes in user-facing QML strings (D-102 copy hygiene)",
          "[architecture][copy]") {
    const fs::path qmlDir = repoRoot() / "src" / "qml";
    REQUIRE(fs::exists(qmlDir));
    const std::string emDash = "\xE2\x80\x94";
    for (const auto& entry : fs::recursive_directory_iterator(qmlDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".qml") { continue; }
        std::ifstream in(entry.path());
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            const auto commentPos = line.find("//");
            const std::string codePart =
                commentPos == std::string::npos ? line : line.substr(0, commentPos);
            INFO("QML file: " << entry.path().string() << ":" << lineNo);
            CHECK(codePart.find(emDash) == std::string::npos);
        }
    }
}
