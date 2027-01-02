// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Localized copy for native desktop-shell surfaces that exist when no QML
// window is open (background running toast, tray/shell edges). Compiled in
// dish_app_qml so dish_composer stays 100% tr()-free.

#pragma once

#include "core/model/BackgroundNoticeKind.h"
#include "source/system/TaskbarGateway.h"
#include "source/tray/Win32TrayIcon.h"

#include <QCoreApplication>
#include <QString>

namespace dish::ui {

struct ShellNoticeCopy {
    QString title;
    QString body;
};

class DesktopShellCopy {
    Q_DECLARE_TR_FUNCTIONS(DesktopShellCopy)

  public:
    static ShellNoticeCopy backgroundNotice(composer::BackgroundNoticeKind kind);
    static source::TrayCopy trayCopy();
    static source::TaskbarCopy taskbarCopy();
};

} // namespace dish::ui
