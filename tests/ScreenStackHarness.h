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
#include "source/screen/CastTargetPoller.h"
#include "source/screen/ScreenControlTransport.h"
#include "source/screen/ScreenMediaViewerAdapter.h"
#include "source/system/QtTimerScheduler.h"

#include <memory>

namespace dish::test {

struct ScreenStackHarness {
    FakeClock clock;
    dish::source::QtTimerScheduler scheduler;
    dish::source::screen::ScreenControlTransport transport;
    dish::source::screen::CastTargetPoller castPoller;
    dish::composer::ScreenSessionRegistry registry;
    dish::composer::MediaPipelineSupervisor media;
    dish::composer::MultiStreamController multiStream;
    dish::composer::PowerLifecycleBridge power;

    ScreenStackHarness(dish::net::WifiConnectionManager* wifi, dish::net::ConnectionStore* store,
                       std::int64_t initialNowMs = 100'000)
        : clock(initialNowMs), scheduler(nullptr), transport(wifi, store, nullptr),
          castPoller(&transport, &scheduler, nullptr),
          registry(&transport, &castPoller, &clock, &scheduler, nullptr),
          media(&transport, std::make_unique<dish::source::screen::ScreenMediaViewerAdapter>(),
                std::make_unique<dish::source::screen::WinSystemMediaControlsAdapter>(), nullptr,
                nullptr, &clock, &scheduler, nullptr),
          multiStream(&transport, &registry, &media, &castPoller, nullptr),
          power(&transport, &registry, &media, &multiStream, &castPoller, nullptr, &clock,
                &scheduler, nullptr) {}

    ~ScreenStackHarness() { power.prepareQuitStopScreen(); }
};

} // namespace dish::test
