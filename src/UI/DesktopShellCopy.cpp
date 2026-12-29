// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "UI/DesktopShellCopy.h"

namespace dish::ui {

ShellNoticeCopy DesktopShellCopy::backgroundNotice(composer::BackgroundNoticeKind kind) {
    switch (kind) {
    case composer::BackgroundNoticeKind::StillRunning:
        return {tr("Dish is still running"),
                tr("Controllers keep streaming. Quit from the tray icon.")};
    }
    return {};
}

} // namespace dish::ui
