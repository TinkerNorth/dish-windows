// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Loads Main.qml, attaches the native frameless chrome, applies Mica and runs.
// Kept out of main.cpp so the QML headers stay clear of its core init (crash
// handler, Winsock, libsodium).

#pragma once

#include <QString>

namespace dish {
class AppModel;
}

namespace dish::source {
class SingleInstanceGuard;
}

namespace dish::qml {

struct StartupOptions {
    QString initialDeepLink;
    bool startInBackground = false;
    bool forceHandheld = false;
    dish::source::SingleInstanceGuard* singleInstance = nullptr;
};

// Returns the exec() code. `model` must already be started, and must outlive
// the engine: the AppViewModel wrapping it is the `App` singleton.
int runQmlApp(dish::AppModel& model, const StartupOptions& options = {});

} // namespace dish::qml
