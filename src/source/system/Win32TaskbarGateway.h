// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Win32/COM Windows 11 taskbar gateway: ITaskbarList3 overlay badge and
// progress bar (surviving Explorer restarts via TaskbarButtonCreated) plus
// ICustomDestinationList Jump Lists launching dish:// deep links. Zero WinRT.

#pragma once

#include "source/system/TaskbarGateway.h"

#include <QAbstractNativeEventFilter>
#include <QObject>

#include <memory>

namespace dish::source {

class Win32TaskbarGateway final : public QObject,
                                  public TaskbarGateway,
                                  public QAbstractNativeEventFilter {
    Q_OBJECT
  public:
    static constexpr const wchar_t* kAppUserModelId = L"TinkerNorth.Dish";

    explicit Win32TaskbarGateway(QObject* parent = nullptr);
    ~Win32TaskbarGateway() override;

    Win32TaskbarGateway(const Win32TaskbarGateway&) = delete;
    Win32TaskbarGateway& operator=(const Win32TaskbarGateway&) = delete;

    void attachWindow(void* nativeWindow) override;
    void setCopy(const TaskbarCopy& copy) override;
    void setOverlay(const reducer::TaskbarOverlayState& overlay) override;
    void setProgress(const reducer::TaskbarProgressState& progress) override;
    void setJumpList(const std::vector<reducer::JumpListPcEntry>& pairedPcs) override;

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

  private:
    struct Native;

    void ensureTaskbarList();
    void applyOverlayNow();
    void applyProgressNow();

    std::unique_ptr<Native> native_;
    TaskbarCopy copy_;
    reducer::TaskbarOverlayState lastOverlay_;
    reducer::TaskbarProgressState lastProgress_;
    bool filterInstalled_ = false;
};

} // namespace dish::source
