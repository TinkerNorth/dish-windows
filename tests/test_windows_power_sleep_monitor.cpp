// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The monitor is driven with the messages Windows sends, through the filter and
// through its own window, so what each one reports is pinned without a real
// suspend, a dark screen or the shell. Whether Windows takes the lid's and the
// screen's registration is logged, not asserted: a PC may have neither.

#include "source/system/SleepMonitor.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "InstalledCatalog.h"

#include <QByteArray>
#include <QObject>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <optional>
#include <vector>

using dish::reducer::LidPosition;
using dish::reducer::PowerFact;
using dish::source::WindowsPowerSleepMonitor;

namespace {

// Everything a monitor reported, by kind. QSignalSpy stand-in: DishTests links
// Catch2, not Qt6::Test.
struct Heard {
    std::vector<PowerFact> power;
    std::vector<LidPosition> lid;
    std::vector<bool> locks;
    explicit Heard(WindowsPowerSleepMonitor* monitor) {
        QObject::connect(monitor, &WindowsPowerSleepMonitor::powerChanged,
                         [this](PowerFact fact) { power.push_back(fact); });
        QObject::connect(monitor, &WindowsPowerSleepMonitor::lidPositionChanged,
                         [this](LidPosition position) { lid.push_back(position); });
        QObject::connect(monitor, &WindowsPowerSleepMonitor::sessionLockedChanged,
                         [this](bool locked) { locks.push_back(locked); });
    }
    bool nothing() const { return power.empty() && lid.empty() && locks.empty(); }
};

MSG powerBroadcast(WPARAM powerEvent) {
    MSG msg{};
    msg.message = WM_POWERBROADCAST;
    msg.wParam = powerEvent;
    return msg;
}

const QByteArray kWindowsEvent = QByteArrayLiteral("windows_generic_MSG");

// GUID_LIDSWITCH_STATE_CHANGE as Microsoft documents it.
constexpr GUID kLidSwitch = {
    0xba3e0f4d, 0xb817, 0x4094, {0xa2, 0xd1, 0xd5, 0x63, 0x79, 0xe6, 0xa0, 0xf3}};
// GUID_CONSOLE_DISPLAY_STATE.
constexpr GUID kDisplayState = {
    0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};
// GUID_BATTERY_PERCENTAGE_REMAINING: a setting this monitor never asked about.
constexpr GUID kBatteryPercentage = {
    0xa7ad8041, 0xb45a, 0x4cae, {0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1}};

constexpr DWORD kLidClosed = 0;
constexpr DWORD kLidOpen = 1;

constexpr UINT kSessionChange = 0x02B1; // WM_WTSSESSION_CHANGE
constexpr WPARAM kLock = 0x7;           // WTS_SESSION_LOCK
constexpr WPARAM kUnlock = 0x8;         // WTS_SESSION_UNLOCK
constexpr WPARAM kLogon = 0x5;          // WTS_SESSION_LOGON

// POWERBROADCAST_SETTING ends in a one-byte Data[1]; the DWORD a lid change
// carries runs past it, so the buffer is sized for both, the way Windows
// allocates it.
struct PowerSetting {
    alignas(POWERBROADCAST_SETTING)
        std::array<unsigned char, sizeof(POWERBROADCAST_SETTING) + sizeof(DWORD)> bytes{};

    PowerSetting(const GUID& guid, DWORD state, DWORD length = static_cast<DWORD>(sizeof(DWORD))) {
        POWERBROADCAST_SETTING header{};
        header.PowerSetting = guid;
        header.DataLength = length;
        std::memcpy(bytes.data(), &header, sizeof(header));
        std::memcpy(bytes.data() + offsetof(POWERBROADCAST_SETTING, Data), &state, sizeof(state));
    }

    const void* data() const { return bytes.data(); }
    LPARAM lParam() const { return reinterpret_cast<LPARAM>(bytes.data()); }
};

MSG settingChange(const PowerSetting& setting) {
    MSG msg = powerBroadcast(PBT_POWERSETTINGCHANGE);
    msg.lParam = setting.lParam();
    return msg;
}

// Hands the monitor one message as Qt would, and says whether it kept it to itself.
bool consumes(WindowsPowerSleepMonitor& monitor, MSG msg) {
    qintptr result = 0;
    return monitor.nativeEventFilter(kWindowsEvent, &msg, &result);
}

// The started monitor's window. By this thread's own: a Dish running on the PC has one of the
// same class.
HWND powerWindow() {
    HWND window = nullptr;
    while ((window = FindWindowExW(HWND_MESSAGE, window, L"DishPowerWindow", nullptr)) != nullptr) {
        if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) { return window; }
    }
    return nullptr;
}

} // namespace

TEST_CASE("power facts: what each power event reports", "[sleep][windows]") {
    struct Row {
        const char* what;
        WPARAM powerEvent;
        std::optional<PowerFact> fact;
    };
    // PBT_APMRESUMEAUTOMATIC always arrives and PBT_APMRESUMESUSPEND follows it when a user woke
    // the machine: mapping both keeps a resume from being missed.
    const auto row =
        GENERATE(Row{"suspend", PBT_APMSUSPEND, PowerFact::Suspending},
                 Row{"resume", PBT_APMRESUMEAUTOMATIC, PowerFact::Resumed},
                 Row{"resume by a user", PBT_APMRESUMESUSPEND, PowerFact::Resumed},
                 Row{"power source", PBT_APMPOWERSTATUSCHANGE, std::nullopt},
                 Row{"a setting change without a setting", PBT_POWERSETTINGCHANGE, std::nullopt},
                 Row{"none", 0, std::nullopt});
    INFO(row.what);
    CHECK(WindowsPowerSleepMonitor::powerFactFor(row.powerEvent, nullptr) == row.fact);
}

TEST_CASE("power facts: what each setting change reports", "[sleep][windows]") {
    struct Row {
        const char* what;
        PowerSetting setting;
        std::optional<PowerFact> fact;
    };
    const auto row =
        GENERATE(Row{"screen off", {kDisplayState, PowerMonitorOff}, PowerFact::DisplayOff},
                 Row{"screen on", {kDisplayState, PowerMonitorOn}, PowerFact::DisplayOn},
                 Row{"screen dimmed", {kDisplayState, PowerMonitorDim}, std::nullopt},
                 Row{"screen, one byte", {kDisplayState, PowerMonitorOff, 1}, std::nullopt},
                 Row{"lid", {kLidSwitch, kLidClosed}, std::nullopt},
                 Row{"battery", {kBatteryPercentage, 0}, std::nullopt});
    INFO(row.what);
    CHECK(WindowsPowerSleepMonitor::powerFactFor(PBT_POWERSETTINGCHANGE, row.setting.data()) ==
          row.fact);
}

TEST_CASE("power filter: a suspend and a resume broadcast are reported and never consumed",
          "[sleep][windows]") {
    WindowsPowerSleepMonitor monitor;
    const Heard heard(&monitor);
    CHECK_FALSE(consumes(monitor, powerBroadcast(PBT_APMSUSPEND)));
    CHECK_FALSE(consumes(monitor, powerBroadcast(PBT_APMRESUMEAUTOMATIC)));
    CHECK(heard.power == std::vector<PowerFact>{PowerFact::Suspending, PowerFact::Resumed});
    CHECK(heard.lid.empty());
    CHECK(heard.locks.empty());
}

TEST_CASE("power filter: other messages and other event types report nothing", "[sleep][windows]") {
    WindowsPowerSleepMonitor monitor;
    const Heard heard(&monitor);
    qintptr result = 0;

    CHECK_FALSE(consumes(monitor, powerBroadcast(PBT_APMPOWERSTATUSCHANGE)));
    MSG timer = powerBroadcast(PBT_APMSUSPEND);
    timer.message = WM_TIMER;
    CHECK_FALSE(consumes(monitor, timer));
    MSG suspend = powerBroadcast(PBT_APMSUSPEND);
    CHECK_FALSE(
        monitor.nativeEventFilter(QByteArrayLiteral("xcb_generic_event_t"), &suspend, &result));
    CHECK_FALSE(monitor.nativeEventFilter(kWindowsEvent, nullptr, &result));

    CHECK(heard.nothing());
}

TEST_CASE("power filter: a dark screen is reported as a dark screen, never as a sleep",
          "[sleep][display][windows]") {
    WindowsPowerSleepMonitor monitor;
    const Heard heard(&monitor);
    const PowerSetting dark(kDisplayState, PowerMonitorOff);
    const PowerSetting lit(kDisplayState, PowerMonitorOn);
    CHECK_FALSE(consumes(monitor, settingChange(dark)));
    CHECK_FALSE(consumes(monitor, settingChange(lit)));
    CHECK(heard.power == std::vector<PowerFact>{PowerFact::DisplayOff, PowerFact::DisplayOn});
    CHECK(heard.lid.empty());
}

TEST_CASE("session lock: a lock and an unlock say so, and nothing about power",
          "[sleep][lock][windows]") {
    WindowsPowerSleepMonitor monitor;
    const Heard heard(&monitor);
    monitor.onSessionChange(kLock);
    monitor.onSessionChange(kUnlock);
    monitor.onSessionChange(kLogon);
    CHECK(heard.locks == std::vector<bool>{true, false});
    CHECK(heard.power.empty());
    CHECK(heard.lid.empty());
}

TEST_CASE("lid setting: the lid switch's DWORD decodes to closed and open",
          "[sleep][lid][windows]") {
    const PowerSetting closed(kLidSwitch, kLidClosed);
    const PowerSetting open(kLidSwitch, kLidOpen);
    REQUIRE(WindowsPowerSleepMonitor::lidPositionFor(closed.data()) == LidPosition::Closed);
    REQUIRE(WindowsPowerSleepMonitor::lidPositionFor(open.data()) == LidPosition::Open);
}

TEST_CASE("lid setting: another power setting, a bad length or no setting is not the lid",
          "[sleep][lid][windows]") {
    const PowerSetting display(kDisplayState, kLidClosed);
    const PowerSetting shortPayload(kLidSwitch, kLidClosed, 1);
    REQUIRE_FALSE(WindowsPowerSleepMonitor::lidPositionFor(display.data()).has_value());
    REQUIRE_FALSE(WindowsPowerSleepMonitor::lidPositionFor(shortPayload.data()).has_value());
    REQUIRE_FALSE(WindowsPowerSleepMonitor::lidPositionFor(nullptr).has_value());
}

TEST_CASE("lid filter: a lid change reports the position, never a power fact, and is not consumed",
          "[sleep][lid][windows]") {
    WindowsPowerSleepMonitor monitor;
    const Heard heard(&monitor);
    const PowerSetting closed(kLidSwitch, kLidClosed);
    const PowerSetting open(kLidSwitch, kLidOpen);
    CHECK_FALSE(consumes(monitor, settingChange(closed)));
    CHECK_FALSE(consumes(monitor, settingChange(open)));
    CHECK(heard.lid == std::vector<LidPosition>{LidPosition::Closed, LidPosition::Open});
    CHECK(heard.power.empty());
}

TEST_CASE(
    "setting filter: a change this monitor did not ask about, or without data, reports nothing",
    "[sleep][lid][display][windows]") {
    WindowsPowerSleepMonitor monitor;
    const Heard heard(&monitor);
    const PowerSetting battery(kBatteryPercentage, 0);
    CHECK_FALSE(consumes(monitor, settingChange(battery)));
    CHECK_FALSE(consumes(monitor, powerBroadcast(PBT_POWERSETTINGCHANGE)));
    CHECK(heard.nothing());
}

TEST_CASE("power window: Windows' messages to it are reported before the send returns",
          "[sleep][lid][lock][windows]") {
    dish::test::ensureApp();
    WindowsPowerSleepMonitor monitor;
    monitor.start();
    const HWND window = powerWindow();
    REQUIRE(window != nullptr);
    // Not what this PC's own lid and screen say when asked: that waits for the event loop.
    const Heard heard(&monitor);

    const PowerSetting closed(kLidSwitch, kLidClosed);
    CHECK(SendMessageW(window, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, closed.lParam()) == TRUE);
    CHECK(SendMessageW(window, WM_POWERBROADCAST, PBT_APMSUSPEND, 0) == TRUE);
    CHECK(SendMessageW(window, kSessionChange, kLock, 0) == TRUE);
    SendMessageW(window, WM_TIMER, PBT_APMSUSPEND, 0);

    CHECK(heard.lid == std::vector<LidPosition>{LidPosition::Closed});
    CHECK(heard.power == std::vector<PowerFact>{PowerFact::Suspending});
    CHECK(heard.locks == std::vector<bool>{true});
}

TEST_CASE("power window: a started monitor has asked to be told before a suspend",
          "[sleep][windows]") {
    // Modern Standby tells no program that did not ask, and pauses Dish without a word.
    dish::test::ensureApp();
    WindowsPowerSleepMonitor monitor;
    CHECK_FALSE(monitor.isWatchingSuspends());
    monitor.start();
    CHECK(monitor.isWatchingSuspends());
    monitor.stop();
    CHECK_FALSE(monitor.isWatchingSuspends());
    CHECK(powerWindow() == nullptr);
}

TEST_CASE("power monitor: starting twice and stopping twice are the same as once",
          "[sleep][windows]") {
    dish::test::ensureApp();
    WindowsPowerSleepMonitor monitor;
    REQUIRE_FALSE(monitor.isStarted());
    monitor.start();
    REQUIRE(monitor.isStarted());
    monitor.start();
    REQUIRE(monitor.isStarted());
    monitor.stop();
    REQUIRE_FALSE(monitor.isStarted());
    monitor.stop();
    REQUIRE_FALSE(monitor.isStarted());
}

TEST_CASE("power monitor: display state is watched only on Modern Standby (AoAc)",
          "[sleep][display][windows]") {
    dish::test::ensureApp();
    static_cast<void>(WindowsPowerSleepMonitor::hostUsesModernStandby());

    WindowsPowerSleepMonitor classic([] { return false; });
    classic.start();
    CHECK(classic.isWatchingSuspends());
    CHECK_FALSE(classic.isWatchingDisplay());
    classic.stop();

    WindowsPowerSleepMonitor modernStandby([] { return true; });
    modernStandby.start();
    CHECK(modernStandby.isWatchingSuspends());
    CHECK(modernStandby.isWatchingDisplay());
    modernStandby.stop();
    CHECK_FALSE(modernStandby.isWatchingDisplay());
}
