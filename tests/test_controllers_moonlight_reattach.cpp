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
const QString kHostBId = QStringLiteral("ml:ip:192.0.2.12");
const QString kFirstPlace = QStringLiteral("guid:030000005e0400008e02000000007801/xinput:0");
const QString kSecondPlace = QStringLiteral("guid:030000005e0400008e02000000007801/xinput:1");
const QString kOtherModel = QStringLiteral("guid:030000005e040000ea02000000007801/xinput:0");
const QString kDualSense = QStringLiteral("guid:0300509d4c050000e60c000000016800/serial:7c-66-ef");
const QString kThirdPad = QStringLiteral("guid:0300aaaa4c050000e60c000000016800/serial:11-22-33");

struct Notice {
    QString message;
    QString actionLabel;
    std::function<void()> action;
};

// One run of Dish, supporting one or more attached pads, on settings left by earlier runs.
class MultiPadRun {
  public:
    explicit MultiPadRun(std::shared_ptr<QSettings> settings)
        : moonlight_(std::move(settings)), vm_(ports()) {}

    void plugIn(const QString& slotId, const QString& padIdentity,
                const QString& name = QStringLiteral("Controller")) {
        ControllerSlot s;
        s.id = slotId;
        s.name = name;
        s.bindable = true;
        s.padIdentity = padIdentity;
        slots_.append(s);
        vm_.onModelStateChanged(slots_, {});
    }

    void plugInMany(const QList<std::pair<QString, QString>>& pads) {
        for (const auto& [slotId, identity] : pads) {
            ControllerSlot s;
            s.id = slotId;
            s.name = QStringLiteral("Controller");
            s.bindable = true;
            s.padIdentity = identity;
            slots_.append(s);
        }
        vm_.onModelStateChanged(slots_, {});
    }

    void bind(const QString& slotId, const QString& hostId) {
        CHECK(vm_.applyMoonlightBinding(slotId, hostId, dish::models::kMoonlightDeviceAuto)
                  .isEmpty());
    }

    void unbind(const QString& slotId) { vm_.unbindSlot(slotId); }
    QString hostOf(const QString& slotId) const { return moonlight_.boundHostFor(slotId); }
    QList<MoonlightBinding> saved() const { return moonlight_.bindings(); }
    const std::vector<Notice>& notices() const { return notices_; }

  private:
    dish::qml::ControllersPorts ports() {
        dish::qml::ControllersPorts p;
        p.moonlight = &moonlight_;
        p.allSlots = [this] { return slots_; };
        p.slotById = [this](const QString& id) -> const ControllerSlot* {
            for (const auto& s : slots_) {
                if (s.id == id) { return &s; }
            }
            return nullptr;
        };
        p.postActionToast = [this](const QString& message, const QString& /*severity*/,
                                   const QString& label, std::function<void()> action) {
            notices_.push_back({message, label, std::move(action)});
        };
        return p;
    }

    QList<ControllerSlot> slots_;
    std::vector<Notice> notices_;
    dish::net::MoonlightManager moonlight_;
    dish::qml::ControllersViewModel vm_;
};

std::shared_ptr<QSettings> settingsWithTwoHosts() {
    dish::test::ensureApp();
    auto settings = dish::test::makeSharedSettings();
    dish::repository::MoonlightHostRepository repo(settings);
    for (const auto& [name, ip] :
         {std::make_pair(QStringLiteral("Study PC"), QStringLiteral("192.0.2.11")),
          std::make_pair(QStringLiteral("Living Room PC"), QStringLiteral("192.0.2.12"))}) {
        dish::models::MoonlightHost host;
        host.name = name;
        host.ip = ip;
        host.paired = true;
        repo.rememberHost(host);
    }
    return settings;
}

std::shared_ptr<QSettings> settingsWithTwoBoundPads() {
    auto settings = settingsWithTwoHosts();
    MultiPadRun first(settings);
    first.plugInMany(
        {{QStringLiteral("sdl:0"), kFirstPlace}, {QStringLiteral("sdl:1"), kDualSense}});
    first.bind(QStringLiteral("sdl:0"), kHostId);
    first.bind(QStringLiteral("sdl:1"), kHostBId);
    return settings;
}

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

TEST_CASE("moonlight reattach: two bound pads connecting in the opposite order keep both records",
          "[moonlight][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugIn(QStringLiteral("sdl:0"), kDualSense);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostBId);
    CHECK(next.saved().size() == 2);

    next.plugIn(QStringLiteral("sdl:1"), kFirstPlace);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostBId);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostId);
    CHECK(next.saved().size() == 2);
}

TEST_CASE("moonlight reattach: two bound pads whose slot ids both shifted keep both records",
          "[moonlight][reattach]") {
    const auto settings = settingsWithTwoHosts();
    {
        MultiPadRun first(settings);
        first.plugIn(QStringLiteral("sdl:0"), kFirstPlace);
        first.plugIn(QStringLiteral("sdl:1"), kSecondPlace);
        first.bind(QStringLiteral("sdl:0"), kHostId);
        first.bind(QStringLiteral("sdl:1"), kHostBId);
    }
    MultiPadRun next(settings);
    next.plugIn(QStringLiteral("sdl:1"), kFirstPlace);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostId);
    CHECK(next.saved().size() == 2);

    next.plugIn(QStringLiteral("sdl:2"), kSecondPlace);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostId);
    CHECK(next.hostOf(QStringLiteral("sdl:2")) == kHostBId);
    CHECK(next.saved().size() == 2);
}

TEST_CASE("moonlight reattach: both pads arriving together in swapped order keep both records",
          "[moonlight][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugInMany(
        {{QStringLiteral("sdl:0"), kDualSense}, {QStringLiteral("sdl:1"), kFirstPlace}});
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostBId);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostId);
    CHECK(next.saved().size() == 2);
}

TEST_CASE("moonlight reattach: binding a third pad while both saved pads are away keeps all three",
          "[moonlight][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugIn(QStringLiteral("sdl:0"), kThirdPad);
    next.bind(QStringLiteral("sdl:0"), kHostBId);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostBId);
    CHECK(next.saved().size() == 3);
}

TEST_CASE("moonlight reattach: using only the second pad for a run leaves the first pad's binding",
          "[moonlight][reattach]") {
    const auto settings = settingsWithTwoBoundPads();
    {
        MultiPadRun day(settings);
        day.plugIn(QStringLiteral("sdl:0"), kDualSense);
        CHECK(day.hostOf(QStringLiteral("sdl:0")) == kHostBId);
        CHECK(day.saved().size() == 2);
    }
    MultiPadRun later(settings);
    later.plugIn(QStringLiteral("sdl:0"), kFirstPlace);
    CHECK(later.hostOf(QStringLiteral("sdl:0")) == kHostId);
    CHECK(later.saved().size() == 2);
}

TEST_CASE("moonlight reattach: unbinding one of two swapped pads leaves the other's record",
          "[moonlight][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugInMany(
        {{QStringLiteral("sdl:0"), kDualSense}, {QStringLiteral("sdl:1"), kFirstPlace}});
    next.unbind(QStringLiteral("sdl:0"));
    CHECK(next.hostOf(QStringLiteral("sdl:0")).isEmpty());
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostId);
    REQUIRE(next.saved().size() == 1);
    CHECK(next.saved().front().padIdentity == kFirstPlace);
    CHECK(next.saved().front().hostId == kHostId);
}

TEST_CASE("moonlight reattach: a handheld's built-in XInput controls keep their binding silently "
          "when another pad takes place 1",
          "[moonlight][reattach]") {
    const QString legionGoOld =
        QStringLiteral("guid:0300fa67ef1700008261000014017801/path:XInput#0");
    const QString legionGoModel = QStringLiteral("guid:03000000ef1700008261000000007801");
    const auto settings = settingsWithTwoHosts();

    // Seed a legacy 2.9.0 record for Legion Go saved at XInput#0.
    MoonlightBinding old;
    old.slotId = QStringLiteral("sdl:0");
    old.hostId = kHostId;
    old.padIdentity = legionGoOld;
    dish::repository::MoonlightHostRepository(settings).rememberBinding(old);

    // Next run: an external Xbox pad takes place 1 first; Legion Go is at sdl:1 (model identity).
    MultiPadRun next(settings);
    next.plugIn(QStringLiteral("sdl:0"), kFirstPlace, QStringLiteral("Xbox 360 Controller"));
    next.plugIn(QStringLiteral("sdl:1"), legionGoModel, QStringLiteral("Legion Go Controller"));

    CHECK(next.hostOf(QStringLiteral("sdl:0")).isEmpty());
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostId);
    CHECK(next.notices().empty());
    REQUIRE(next.saved().size() == 1);
    CHECK(next.saved().front().padIdentity == legionGoModel);
}

TEST_CASE("moonlight reattach: WGI model-only, port-only, direct, and legacy identity-less "
          "bindings surface a clear notice with Undo (WIN-31)",
          "[moonlight][reattach][win31]") {
    const QString wgiModel = QStringLiteral("guid:0300509d4c050000e60c000000016800");
    const QString usbPort = wgiModel + QStringLiteral("/path:\\\\?\\hid#vid_054c&pid_0ce6#0001");

    SECTION("Windows.Gaming.Input model-only pad") {
        const auto settings = settingsWithHost();
        Run(settings, wgiModel).bindPadTo(kHostId);
        Run next(settings, wgiModel);
        next.padAppears();
        CHECK(next.hostOfPad() == kHostId);
        REQUIRE(next.notices().size() == 1);
        CHECK(next.notices().front().message ==
              QStringLiteral("Xbox 360 Controller matches the saved controller model, so it is "
                             "bound to Study PC again"));
        CHECK(next.notices().front().actionLabel == QStringLiteral("Undo"));
        next.notices().front().action();
        CHECK(next.hostOfPad().isEmpty());
        CHECK(next.saved().isEmpty());
    }

    SECTION("USB port-only pad") {
        const auto settings = settingsWithHost();
        Run(settings, usbPort).bindPadTo(kHostId);
        Run next(settings, usbPort);
        next.padAppears();
        CHECK(next.hostOfPad() == kHostId);
        REQUIRE(next.notices().size() == 1);
        CHECK(next.notices().front().message ==
              QStringLiteral("Xbox 360 Controller is on the saved USB port, so it is bound to "
                             "Study PC again"));
        CHECK(next.notices().front().actionLabel == QStringLiteral("Undo"));
    }

    SECTION("directly driven pad with no identity") {
        const auto settings = settingsWithHost();
        Run(settings, QString()).bindPadTo(kHostId);
        Run next(settings, QString());
        next.padAppears();
        CHECK(next.hostOfPad() == kHostId);
        REQUIRE(next.notices().size() == 1);
        CHECK(next.notices().front().message ==
              QStringLiteral("Xbox 360 Controller took the saved controller slot, so it is bound "
                             "to Study PC again"));
        CHECK(next.notices().front().actionLabel == QStringLiteral("Undo"));
    }

    SECTION("legacy identity-less record matching a pad that now carries a serial") {
        const auto settings = settingsWithHost();
        MoonlightBinding legacy;
        legacy.slotId = QStringLiteral("sdl:4");
        legacy.hostId = kHostId;
        legacy.padIdentity = QString();
        dish::repository::MoonlightHostRepository(settings).rememberBinding(legacy);

        Run next(settings, kDualSense);
        next.padAppears();
        CHECK(next.hostOfPad() == kHostId);
        REQUIRE(next.notices().size() == 1);
        CHECK(next.notices().front().message ==
              QStringLiteral("Xbox 360 Controller took the saved controller slot, so it is bound "
                             "to Study PC again"));
    }
}
