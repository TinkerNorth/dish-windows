// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/tray/Win32TrayIcon.h"

#include "source/tray/NotifyIconShell.h"

#include <QImage>
#include <QImageReader>
#include <QLoggingCategory>
#include <QSize>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>

#include <cstring>
#include <utility>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishTray, "dish.tray")

// The callback the shell posts for every interaction with the item.
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kTrayIconId = 1;
constexpr const wchar_t* kWindowClassName = L"DishTrayWindow";
// The icon the exe's resource script embeds (packaging/dish.rc), addressed by
// its name: the script defines no numeric id, so the resource compiler keeps
// the identifier as a string.
constexpr const wchar_t* kAppIconResource = L"IDI_DISH_ICON";
constexpr const char* kStreamingGlyphResource = ":/brand/dish-receiving.svg";
constexpr int kBalloonIconPx = 32;

// Small-icon size for the taskbar's monitor DPI, falling back to system metrics.
QSize taskbarSmallIconSize() {
#if defined(WINVER) && WINVER >= 0x0605
    HWND taskbar = ::FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT dpi = taskbar != nullptr ? ::GetDpiForWindow(taskbar) : 0U;
    if (dpi == 0U) { dpi = ::GetDpiForSystem(); }
    if (dpi > 0U) {
        const int cx = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        const int cy = ::GetSystemMetricsForDpi(SM_CYSMICON, dpi);
        if (cx > 0 && cy > 0) { return {cx, cy}; }
    }
#endif
    return {::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON)};
}

// The exe's own icon at the requested size, or the stock application icon when
// the resource is missing (a test binary carries no dish.rc).
HICON loadAppIcon(int cx, int cy) {
    auto* icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), kAppIconResource,
                                               IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
    if (icon != nullptr) { return icon; }
    return LoadIconW(nullptr, IDI_APPLICATION);
}

// The brand's receiving glyph, rendered for the streaming state. Null when the
// resource or the SVG plugin is absent, and the caller keeps the app icon then.
HICON loadStreamingIcon(int cx, int cy) {
    QImageReader reader(QString::fromLatin1(kStreamingGlyphResource));
    reader.setScaledSize(QSize(cx, cy));
    const QImage image = reader.read();
    if (image.isNull()) { return nullptr; }
    return image.toHICON();
}

} // namespace

struct Win32TrayIcon::Native {
    HWND hwnd = nullptr;
    ATOM windowClass = 0;
    HICON idleIcon = nullptr;
    HICON streamingIcon = nullptr;
    HICON balloonIcon = nullptr;
    UINT taskbarCreated = 0;
    Win32TrayIcon* owner = nullptr;
    std::unique_ptr<NotifyIconShell> shell;

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        // A close sent to every top-level window (taskkill without /F) is the
        // main window's to answer; this one lives exactly as long as the item.
        if (message == WM_CLOSE) { return 0; }
        auto* self = reinterpret_cast<Win32TrayIcon*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self != nullptr && self->native_ != nullptr) {
            if (message == kTrayCallbackMessage) {
                const unsigned event = LOWORD(lParam);
                if (eventOpensMenu(event)) {
                    self->openMenu();
                } else {
                    self->runCommand(commandForEvent(event));
                }
                return 0;
            }
            // Explorer came back after a restart or a crash and has forgotten
            // every icon: put ours back if it is meant to be there.
            if (message == self->native_->taskbarCreated && self->shown_) {
                self->setAvailable(self->addIcon());
                return 0;
            }
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    NOTIFYICONDATAW data() const {
        NOTIFYICONDATAW nid;
        std::memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        return nid;
    }
};

Win32TrayIcon::Win32TrayIcon(std::unique_ptr<NotifyIconShell> shell, QObject* parent)
    : TrayIcon(parent), native_(new Native) {
    native_->owner = this;
    native_->shell = std::move(shell);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc;
    std::memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Native::windowProc;
    wc.hInstance = instance;
    wc.lpszClassName = kWindowClassName;
    // A second registration (two icons in one process) reuses the first.
    native_->windowClass = RegisterClassExW(&wc);
    if (native_->windowClass == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        qCWarning(lcDishTray) << "tray window class registration failed:" << GetLastError();
        return;
    }
    native_->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClassName, L"Dish", 0, 0, 0, 0, 0,
                                    nullptr, nullptr, instance, nullptr);
    if (native_->hwnd == nullptr) {
        qCWarning(lcDishTray) << "tray window creation failed:" << GetLastError();
        return;
    }
    SetWindowLongPtrW(native_->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    native_->taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    // An elevated Dish sits above Explorer, and UIPI drops what a lower process
    // posts unless the window lets that message through.
    ChangeWindowMessageFilterEx(native_->hwnd, native_->taskbarCreated, MSGFLT_ALLOW, nullptr);

    const QSize smallSize = taskbarSmallIconSize();
    native_->idleIcon = loadAppIcon(smallSize.width(), smallSize.height());
    native_->streamingIcon = loadStreamingIcon(smallSize.width(), smallSize.height());
    native_->balloonIcon = loadAppIcon(kBalloonIconPx, kBalloonIconPx);
}

Win32TrayIcon::~Win32TrayIcon() {
    if (native_ == nullptr) { return; }
    if (shown_) { deleteIcon(); }
    if (native_->hwnd != nullptr) {
        SetWindowLongPtrW(native_->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(native_->hwnd);
    }
    if (native_->balloonIcon != nullptr) { DestroyIcon(native_->balloonIcon); }
    if (native_->streamingIcon != nullptr) { DestroyIcon(native_->streamingIcon); }
    // The idle icon came from LoadImage without LR_SHARED, so it is ours to
    // destroy; the stock fallback is shared and DestroyIcon ignores it.
    if (native_->idleIcon != nullptr) { DestroyIcon(native_->idleIcon); }
}

void Win32TrayIcon::show() {
    if (native_ == nullptr || native_->hwnd == nullptr) { return; }
    shown_ = true;
    setAvailable(addIcon());
}

void Win32TrayIcon::hide() {
    if (!shown_) { return; }
    shown_ = false;
    deleteIcon();
    setAvailable(false);
}

bool Win32TrayIcon::isAvailable() const { return available_; }

void Win32TrayIcon::setPresentation(const reducer::TrayPresentation& presentation) {
    presentation_ = presentation;
    if (shown_ && available_) { applyPresentation(); }
}

void Win32TrayIcon::showBalloon(const QString& title, const QString& body) {
    if (native_ == nullptr || !shown_ || !available_) { return; }
    NOTIFYICONDATAW nid = native_->data();
    nid.uFlags = NIF_INFO;
    if (native_->balloonIcon != nullptr) {
        nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_RESPECT_QUIET_TIME;
        nid.hBalloonIcon = native_->balloonIcon;
    } else {
        nid.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
    }
    const std::wstring wtitle = title.toStdWString();
    const std::wstring wbody = body.toStdWString();
    wcsncpy_s(nid.szInfoTitle, wtitle.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, wbody.c_str(), _TRUNCATE);
    if (!native_->shell->notify(NIM_MODIFY, nid)) {
        qCDebug(lcDishTray) << "balloon refused:" << GetLastError();
    }
}

Win32TrayIcon::MenuCommand Win32TrayIcon::commandForEvent(unsigned event) {
    switch (event) {
    case NIN_SELECT:
    case NIN_KEYSELECT:
    case NIN_BALLOONUSERCLICK:
        return CommandShowWindow;
    default:
        return CommandNone;
    }
}

bool Win32TrayIcon::eventOpensMenu(unsigned event) { return event == WM_CONTEXTMENU; }

void Win32TrayIcon::runCommand(MenuCommand command) {
    switch (command) {
    case CommandShowWindow:
        emit showWindowRequested();
        break;
    case CommandStopStreaming:
        emit stopStreamingRequested();
        break;
    case CommandStopSound:
        emit stopSoundRequested();
        break;
    case CommandToggleMicMute:
        emit toggleMicMuteRequested();
        break;
    case CommandScanForPcs:
        emit scanForPcsRequested();
        break;
    case CommandOpenDiagnostics:
        emit openDiagnosticsRequested();
        break;
    case CommandOpenSettings:
        emit openSettingsRequested();
        break;
    case CommandQuit:
        emit quitRequested();
        break;
    case CommandNone:
        break;
    }
}

QString Win32TrayIcon::tooltipFor(const reducer::TrayPresentation& presentation) {
    if (presentation.activity == reducer::TrayActivity::Streaming) {
        //: The tray item's tooltip while controllers stream; %n is the count.
        return tr("Dish · %n controllers streaming", "", presentation.streamingSlots);
    }
    if (!presentation.soundAlonePcName.empty()) {
        return tr("Dish · Sound on %1").arg(QString::fromStdString(presentation.soundAlonePcName));
    }
    if (presentation.onlinePcs > 0) {
        //: The tray item's tooltip when PCs are online; %n is the count.
        return tr("Dish · %n PCs connected", "", presentation.onlinePcs);
    }
    if (presentation.scanning) { return tr("Dish · Scanning for PCs…"); }
    return QStringLiteral("Dish");
}

QString Win32TrayIcon::statusHeaderFor(const reducer::TrayPresentation& presentation) {
    if (presentation.activity == reducer::TrayActivity::Streaming) {
        //: Disabled status line at the top of the tray menu while streaming; %n is the count.
        return tr("Streaming · %n controllers", "", presentation.streamingSlots);
    }
    if (presentation.onlinePcs > 0) {
        //: Disabled status line at the top of the tray menu when PCs are online; %n is the count.
        return tr("Connected · %n PCs", "", presentation.onlinePcs);
    }
    if (presentation.scanning) { return tr("Scanning for PCs…"); }
    return tr("Idle");
}

std::vector<Win32TrayIcon::MenuEntry>
Win32TrayIcon::menuEntriesFor(const reducer::TrayPresentation& presentation) {
    std::vector<MenuEntry> entries;
    entries.push_back(MenuEntry{CommandNone, statusHeaderFor(presentation), false, false, false});
    entries.push_back(MenuEntry{CommandNone, {}, true, false, false});
    entries.push_back(MenuEntry{CommandShowWindow, tr("Show Dish"), false, true, true});

    if (presentation.activity == reducer::TrayActivity::Streaming) {
        entries.push_back(
            MenuEntry{CommandStopStreaming, tr("Stop streaming"), false, true, false});
    }
    if (!presentation.soundAlonePcName.empty()) {
        entries.push_back(
            MenuEntry{CommandNone,
                      tr("Sound on %1").arg(QString::fromStdString(presentation.soundAlonePcName)),
                      false, false, false});
        entries.push_back(
            MenuEntry{CommandStopSound, tr("Stop playing the sound"), false, true, false});
    }
    if (presentation.micArmed) {
        const QString micLabel =
            presentation.micMuted ? tr("Unmute microphone") : tr("Mute microphone");
        entries.push_back(MenuEntry{CommandToggleMicMute, micLabel, false, true, false});
    }

    entries.push_back(MenuEntry{CommandNone, {}, true, false, false});
    entries.push_back(MenuEntry{
        CommandScanForPcs, presentation.scanning ? tr("Scanning for PCs…") : tr("Scan for PCs"),
        false, !presentation.scanning, false});
    entries.push_back(MenuEntry{CommandOpenDiagnostics, tr("Diagnostics"), false, true, false});
    entries.push_back(MenuEntry{CommandOpenSettings, tr("Settings"), false, true, false});
    entries.push_back(MenuEntry{CommandNone, {}, true, false, false});
    entries.push_back(MenuEntry{CommandQuit, tr("Quit"), false, true, false});
    return entries;
}

bool Win32TrayIcon::addIcon() {
    NOTIFYICONDATAW nid = native_->data();
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kTrayCallbackMessage;
    nid.hIcon = presentation_.activity == reducer::TrayActivity::Streaming &&
                        native_->streamingIcon != nullptr
                    ? native_->streamingIcon
                    : native_->idleIcon;
    const std::wstring tip = tooltipFor(presentation_).toStdWString();
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    // NIM_ADD fails when the icon is already there (a re-add on TaskbarCreated
    // that raced the shell's own restore); a modify is the same outcome then.
    NotifyIconShell& shell = *native_->shell;
    if (!shell.notify(NIM_ADD, nid) && !shell.notify(NIM_MODIFY, nid)) {
        qCWarning(lcDishTray) << "Shell_NotifyIcon add failed:" << GetLastError();
        return false;
    }
    // Version 4: a click arrives as NIN_SELECT and the context menu request
    // as WM_CONTEXTMENU, with the coordinates on wParam rather than the cursor.
    nid.uVersion = NOTIFYICON_VERSION_4;
    if (!shell.notify(NIM_SETVERSION, nid)) {
        qCWarning(lcDishTray) << "Shell_NotifyIcon set-version failed:" << GetLastError();
    }
    return true;
}

void Win32TrayIcon::deleteIcon() {
    NOTIFYICONDATAW nid = native_->data();
    native_->shell->notify(NIM_DELETE, nid);
}

void Win32TrayIcon::applyPresentation() {
    NOTIFYICONDATAW nid = native_->data();
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = presentation_.activity == reducer::TrayActivity::Streaming &&
                        native_->streamingIcon != nullptr
                    ? native_->streamingIcon
                    : native_->idleIcon;
    const std::wstring tip = tooltipFor(presentation_).toStdWString();
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    if (!native_->shell->notify(NIM_MODIFY, nid)) {
        qCDebug(lcDishTray) << "Shell_NotifyIcon modify failed:" << GetLastError();
    }
}

void Win32TrayIcon::openMenu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) { return; }
    const auto entries = menuEntriesFor(presentation_);
    UINT defaultCmd = 0U;
    for (const MenuEntry& entry : entries) {
        if (entry.separator) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        const UINT flags = entry.enabled ? MF_STRING : (MF_STRING | MF_DISABLED | MF_GRAYED);
        const std::wstring label = entry.label.toStdWString();
        AppendMenuW(menu, flags, static_cast<UINT_PTR>(entry.command), label.c_str());
        if (entry.isDefault && entry.command != CommandNone) {
            defaultCmd = static_cast<UINT>(entry.command);
        }
    }
    if (defaultCmd != 0U) { SetMenuDefaultItem(menu, defaultCmd, FALSE); }
    // The documented dance: the menu only closes on an outside click once the
    // owner window is in the foreground, and the WM_NULL afterwards is what
    // lets the shell drop the menu's mouse capture.
    SetForegroundWindow(native_->hwnd);
    POINT cursor{};
    GetCursorPos(&cursor);
    const int picked = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                        cursor.x, cursor.y, native_->hwnd, nullptr);
    PostMessageW(native_->hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    runCommand(static_cast<MenuCommand>(picked));
}

void Win32TrayIcon::setAvailable(bool available) {
    if (available_ == available) { return; }
    available_ = available;
    emit availabilityChanged(available);
}

std::unique_ptr<Win32TrayIcon> makeSystemTrayIcon() {
    return std::make_unique<Win32TrayIcon>(std::make_unique<Win32NotifyIconShell>());
}

} // namespace dish::source
