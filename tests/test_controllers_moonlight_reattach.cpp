// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A saved Moonlight binding coming back when its pad does. Which binding goes to
// which pad is core/moonlight/MoonlightBindingReattach's; here it reaches the
// host, and the person hears of it when Dish cannot know that it is the same pad.

#include "qml/ControllersViewModel.h"

#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightManager.h"
#include "QSettingsFixture.h"
#include "repository/MoonlightHostRepository.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QSettings>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {

using dish::models::ControllerSlot;
using dish::models::MoonlightBinding;

const QString kHostId = QStringLiteral("ml:ip:192.0.2.11");
const QString kFirstPlace = QStringLiteral("guid:030000005e0400008e02000000007801/xinput:0");
const QString kSecondPlace = QStringLiteral("guid:030000005e0400008e02000000007801/xinput:1");
const QString kOtherModel = QStringLiteral("guid:030000005e040000ea02000000007801/xinput:0");
const QString kDualSense = QStringLiteral("guid:0300509d4c050000e60c000000016800/serial:7c-66-ef");

struct Notice {
    QString message;
    QString actionLabel;
    std::function<void()> action;
};

// One run of Dish, with one pad attached, on settings the runs before it left.
class Run {
  public:
    Run(std::shared_ptr<QSettings> settings, const QString& padIdentity)
        : moonlight_(std::move(settings)), vm_(ports()) {
        pad_.id = QStringLiteral("sdl:4");
        pad_.name = QStringLiteral("Xbox 360 Controller");
        pad_.bindable = true;
        pad_.padIdentity = padIdentity;
    }

    void padAppears() { vm_.onModelStateChanged({pad_}, {}); }
    void bindPadTo(const QString& hostId) {
        CHECK(vm_.applyMoonlightBinding(pad_.id, hostId, dish::models::kMoonlightDeviceAuto)
                  .isEmpty());
    }
    QString hostOfPad() const { return moonlight_.boundHostFor(pad_.id); }
    QList<MoonlightBinding> saved() const { return moonlight_.bindings(); }
    const std::vector<Notice>& notices() const { return notices_; }

  private:
    dish::qml::ControllersPorts ports() {
        dish::qml::ControllersPorts p;
        p.moonlight = &moonlight_;
        p.allSlots = [this] { return QList<ControllerSlot>{pad_}; };
        p.slotById = [this](const QString& id) { return id == pad_.id ? &pad_ : nullptr; };
        p.postActionToast = [this](const QString& message, const QString& /*severity*/,
                                   const QString& label, std::function<void()> action) {
            notices_.push_back({message, label, std::move(action)});
        };
        return p;
    }

    ControllerSlot pad_;
    std::vector<Notice> notices_;
    dish::net::MoonlightManager moonlight_;
    dish::qml::ControllersViewModel vm_;
};

std::shared_ptr<QSettings> settingsWithHost() {
    dish::test::ensureApp();
    auto settings = dish::test::makeSharedSettings();
    dish::models::MoonlightHost host;
    host.name = QStringLiteral("Study PC");
    host.ip = QStringLiteral("192.0.2.11");
    host.paired = true;
    dish::repository::MoonlightHostRepository(settings).rememberHost(host);
    return settings;
}

} // namespace

TEST_CASE("moonlight reattach: the pad on the place a binding is saved for gets it, and it is said",
          "[moonlight][reattach]") {
    const auto settings = settingsWithHost();
    {
        Run first(settings, kFirstPlace);
        first.bindPadTo(kHostId);
        CHECK(first.notices().empty()); // the person did this themselves
    }
    Run next(settings, kFirstPlace);
    next.padAppears();
    CHECK(next.hostOfPad() == kHostId);
    REQUIRE(next.notices().size() == 1);
    CHECK(next.notices().front().message ==
          QStringLiteral("Xbox 360 Controller is Xbox controller 1, so it is bound to Study PC "
                         "again"));

    next.padAppears(); // nothing new to say
    CHECK(next.notices().size() == 1);
}

TEST_CASE("moonlight reattach: undoing it unbinds the pad and forgets the binding",
          "[moonlight][reattach]") {
    const auto settings = settingsWithHost();
    Run(settings, kFirstPlace).bindPadTo(kHostId);

    Run next(settings, kFirstPlace);
    next.padAppears();
    REQUIRE(next.notices().size() == 1);
    CHECK(next.notices().front().actionLabel == QStringLiteral("Undo"));
    next.notices().front().action();
    CHECK(next.hostOfPad().isEmpty());
    CHECK(next.saved().isEmpty());
    next.padAppears();
    CHECK(next.hostOfPad().isEmpty());
}

TEST_CASE("moonlight reattach: another model on the place, or another place, gets nothing",
          "[moonlight][reattach]") {
    const auto settings = settingsWithHost();
    Run(settings, kFirstPlace).bindPadTo(kHostId);
    for (const QString& identity : {kOtherModel, kSecondPlace}) {
        CAPTURE(identity.toStdString());
        Run next(settings, identity);
        next.padAppears();
        CHECK(next.hostOfPad().isEmpty());
        CHECK(next.notices().empty());
    }
}

TEST_CASE("moonlight reattach: a pad known by itself gets its binding without a word",
          "[moonlight][reattach]") {
    const auto settings = settingsWithHost();
    Run(settings, kDualSense).bindPadTo(kHostId);
    Run next(settings, kDualSense);
    next.padAppears();
    CHECK(next.hostOfPad() == kHostId);
    CHECK(next.notices().empty());
}

TEST_CASE("moonlight reattach: a binding 2.9.0 saved for a pad on XInput still comes back",
          "[moonlight][reattach]") {
    const auto settings = settingsWithHost();
    MoonlightBinding old;
    old.slotId = QStringLiteral("sdl:0");
    old.hostId = kHostId;
    old.padIdentity = QStringLiteral("guid:0300fa675e0400008e02000014017801/path:XInput#0");
    dish::repository::MoonlightHostRepository(settings).rememberBinding(old);

    Run next(settings, kFirstPlace);
    next.padAppears();
    CHECK(next.hostOfPad() == kHostId);
    CHECK(next.notices().size() == 1);
    REQUIRE(next.saved().size() == 1);
    CHECK(next.saved().front().padIdentity == kFirstPlace);
}

TEST_CASE("moonlight reattach: a host that is gone is not said to be back",
          "[moonlight][reattach]") {
    dish::test::ensureApp();
    const auto settings = dish::test::makeSharedSettings();
    MoonlightBinding orphan;
    orphan.slotId = QStringLiteral("sdl:0");
    orphan.hostId = kHostId;
    orphan.padIdentity = kFirstPlace;
    dish::repository::MoonlightHostRepository(settings).rememberBinding(orphan);

    Run next(settings, kFirstPlace);
    next.padAppears();
    CHECK(next.hostOfPad().isEmpty());
    CHECK(next.notices().empty());
}
