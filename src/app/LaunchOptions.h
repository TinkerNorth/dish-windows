// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The options a Dish command line may carry, in one place so that main() and the tests parse with
// the same set.

#pragma once

#include "update/UpdateHandoff.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QLatin1StringView>
#include <QString>

namespace dish {

inline void addLaunchOptions(QCommandLineParser& parser) {
    parser.addOption(QCommandLineOption(QStringLiteral("background")));
    parser.addOption(QCommandLineOption(QStringLiteral("handheld")));
    // Already acted on by UpdateHandoff::runStartupHandoff, which runs before Qt does.
    const QLatin1StringView noHandoff(update::UpdateHandoff::kNoHandoffFlag);
    parser.addOption(QCommandLineOption(noHandoff.sliced(2)));
}

} // namespace dish
