// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wires the real decomposed Protocol 6/7/8 screen stack
// (ScreenControlTransport + CastTargetPoller + ScreenSessionRegistry +
// MediaPipelineSupervisor + MultiStreamController + PowerLifecycleBridge)
// against a WifiConnectionManager + ConnectionStore with a controllable
// FakeClock for integration tests.

#pragma once

#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/ScreenSessionRegistry.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeMediaViewerPort.h"
#include "source/screen/CastTargetPoller.h"
#include "source/screen/ScreenControlTransport.h"
#include "source/system/QtTimerScheduler.h"

#include <memory>

namespace dish::test {

struct ScreenStackHarness {
    FakeClock clock;
    dish::source::QtTimerScheduler scheduler;
    dish::source::screen::ScreenControlTransport transport;
    dish::source::screen::CastTargetPoller castPoller;
    dish::composer::ScreenSessionRegistry registry;
    FakeMediaViewerPort* viewer = nullptr;
    FakeSystemMediaControlsPort* smtc = nullptr;
    dish::composer::MediaPipelineSupervisor media;
    dish::composer::MultiStreamController multiStream;
    dish::composer::PowerLifecycleBridge power;

    ScreenStackHarness(dish::net::WifiConnectionManager* wifi, dish::net::ConnectionStore* store,
                       std::int64_t initialNowMs = 100'000)
        : clock(initialNowMs), scheduler(nullptr), transport(wifi, store, nullptr),
          castPoller(&transport, &scheduler, nullptr),
          registry(&transport, &castPoller, &clock, &scheduler, nullptr),
          media(&transport, makeViewer(viewer), makeSmtc(smtc), nullptr, nullptr, &clock,
                &scheduler, nullptr),
          multiStream(&transport, &registry, &media, &castPoller, nullptr),
          power(&transport, &registry, &media, &multiStream, &castPoller, nullptr, &clock,
                &scheduler, nullptr) {}

    ~ScreenStackHarness() { power.prepareQuitStopScreen(); }

  private:
    static std::unique_ptr<dish::source::screen::IScreenMediaViewerPort>
    makeViewer(FakeMediaViewerPort*& out) {
        auto v = std::make_unique<FakeMediaViewerPort>();
        out = v.get();
        return v;
    }
    static std::unique_ptr<dish::source::screen::ISystemMediaControlsPort>
    makeSmtc(FakeSystemMediaControlsPort*& out) {
        auto s = std::make_unique<FakeSystemMediaControlsPort>();
        out = s.get();
        return s;
    }
};

} // namespace dish::test
