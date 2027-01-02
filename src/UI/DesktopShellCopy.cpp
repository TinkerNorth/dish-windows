// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "UI/DesktopShellCopy.h"

namespace dish::ui {

ShellNoticeCopy DesktopShellCopy::backgroundNotice(composer::BackgroundNoticeKind kind) {
    if (kind == composer::BackgroundNoticeKind::StillRunning) {
        return {tr("Dish is still running"),
                tr("Controllers keep streaming. Quit from the tray icon.")};
    }
    return {};
}

source::TrayCopy DesktopShellCopy::trayCopy() {
    source::TrayCopy copy;
    copy.tooltip = [](const reducer::TrayPresentation& presentation) -> QString {
        if (presentation.activity == reducer::TrayActivity::Streaming) {
            //: The tray item's tooltip while controllers stream; %n is the count.
            return tr("Dish · %n controllers streaming", "", presentation.streamingSlots);
        }
        if (!presentation.soundAlonePcName.empty()) {
            return tr("Dish · Sound on %1")
                .arg(QString::fromStdString(presentation.soundAlonePcName));
        }
        if (presentation.onlinePcs > 0) {
            //: The tray item's tooltip when PCs are online; %n is the count.
            return tr("Dish · %n PCs connected", "", presentation.onlinePcs);
        }
        if (presentation.scanning) { return tr("Dish · Scanning for PCs…"); }
        return QStringLiteral("Dish");
    };
    copy.statusHeader = [](const reducer::TrayPresentation& presentation) -> QString {
        if (presentation.activity == reducer::TrayActivity::Streaming) {
            //: Disabled status line at the top of the tray menu while streaming; %n is the count.
            return tr("Streaming · %n controllers", "", presentation.streamingSlots);
        }
        if (presentation.onlinePcs > 0) {
            //: Disabled status line at the top of the tray menu when PCs are online; %n is the
            //: count.
            return tr("Connected · %n PCs", "", presentation.onlinePcs);
        }
        if (presentation.scanning) { return tr("Scanning for PCs…"); }
        return tr("Idle");
    };
    copy.showDish = tr("Show Dish");
    copy.stopStreaming = tr("Stop streaming");
    copy.soundOnPc = [](const QString& pcName) { return tr("Sound on %1").arg(pcName); };
    copy.stopSound = tr("Stop playing the sound");
    copy.muteMic = tr("Mute microphone");
    copy.unmuteMic = tr("Unmute microphone");
    copy.scanningForPcs = tr("Scanning for PCs…");
    copy.scanForPcs = tr("Scan for PCs");
    copy.diagnostics = tr("Diagnostics");
    copy.settings = tr("Settings");
    copy.quit = tr("Quit");
    return copy;
}

source::TaskbarCopy DesktopShellCopy::taskbarCopy() {
    source::TaskbarCopy copy;
    copy.pairedPcsCategory = tr("Paired PCs");
    copy.scanForPcsTask = tr("Scan for PCs");
    copy.setupControllerTask = tr("Set up controller");
    copy.diagnosticsTask = tr("Diagnostics");
    copy.settingsTask = tr("Settings");
    copy.streamingOverlayDescription = [](int streamingSlots) {
        return tr("Streaming (%n controllers)", "", streamingSlots);
    };
    return copy;
}

} // namespace dish::ui
