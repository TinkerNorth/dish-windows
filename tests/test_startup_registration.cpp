// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// StartupRegistration pure parser and command-line formatting tests.

#include "source/system/StartupRegistration.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

#include <array>
#include <cstdint>

using dish::source::formatStartupCommand;
using dish::source::isStartupApprovedBytes;
using dish::source::StartupGateway;
using dish::source::StartupStatus;

namespace {

class FakeStartupGateway final : public StartupGateway {
  public:
    StartupStatus status() const override { return status_; }
    bool setEnabled(bool enabled) override {
        status_ = enabled ? StartupStatus::Enabled : StartupStatus::Disabled;
        return true;
    }

    void setBlocked() { status_ = StartupStatus::BlockedByWindows; }

  private:
    StartupStatus status_ = StartupStatus::Disabled;
};

} // namespace

TEST_CASE("StartupApproved byte parser distinguishes enabled vs Task Manager disabled",
          "[startup]") {
    CHECK(isStartupApprovedBytes(nullptr, 0U));

    constexpr std::array<std::uint8_t, 12> kEnabled02{0x02U, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 12> kEnabled06{0x06U, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 12> kDisabled03{0x03U, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 12> kDisabled07{0x07U, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    CHECK(isStartupApprovedBytes(kEnabled02.data(), kEnabled02.size()));
    CHECK(isStartupApprovedBytes(kEnabled06.data(), kEnabled06.size()));
    CHECK_FALSE(isStartupApprovedBytes(kDisabled03.data(), kDisabled03.size()));
    CHECK_FALSE(isStartupApprovedBytes(kDisabled07.data(), kDisabled07.size()));
}

TEST_CASE("formatStartupCommand quotes paths with spaces and appends --background", "[startup]") {
    CHECK(formatStartupCommand(QString()).isEmpty());
    CHECK(formatStartupCommand(QStringLiteral("   ")).isEmpty());

    const QString cmd = formatStartupCommand(QStringLiteral("C:/Program Files/Dish/dish.exe"));
    CHECK(cmd.startsWith(QLatin1Char('"')));
    CHECK(cmd.contains(QStringLiteral("dish.exe\"")));
    CHECK(cmd.endsWith(QStringLiteral(" --background")));
}

TEST_CASE("StartupGateway contract defaults disabled and surfaces blocked state", "[startup]") {
    FakeStartupGateway gw;
    CHECK(gw.status() == StartupStatus::Disabled);
    REQUIRE(gw.setEnabled(true));
    CHECK(gw.status() == StartupStatus::Enabled);
    gw.setBlocked();
    CHECK(gw.status() == StartupStatus::BlockedByWindows);
    REQUIRE(gw.setEnabled(false));
    CHECK(gw.status() == StartupStatus::Disabled);
}
