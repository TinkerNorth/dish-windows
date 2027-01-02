// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/Win32TaskbarGateway.h"

#include "source/net/DeepLinkCodec.h"
#include "update/UpdateHandoff.h"

#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QImageReader>
#include <QLoggingCategory>
#include <QSize>
#include <QString>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

// Pulls windows.h and COM headers, so these stay last.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objbase.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishTaskbar, "dish.taskbar")

constexpr const char* kStreamingBadgeResource = ":/brand/dish-receiving.svg";

// Minimal RAII COM smart pointer: zero WinRT, zero lint suppressions.
template <typename T> class ComPtr {
  public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void attach(T* raw) noexcept {
        reset();
        ptr_ = raw;
    }

    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    void reset() noexcept {
        if (ptr_ != nullptr) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

  private:
    T* ptr_ = nullptr;
};

struct ScopedPropVariant {
    PROPVARIANT value{};

    ScopedPropVariant() { ::PropVariantInit(&value); }
    ~ScopedPropVariant() { ::PropVariantClear(&value); }

    ScopedPropVariant(const ScopedPropVariant&) = delete;
    ScopedPropVariant& operator=(const ScopedPropVariant&) = delete;
};

HICON loadStreamingOverlayIcon() {
    const int cx = ::GetSystemMetrics(SM_CXSMICON);
    const int cy = ::GetSystemMetrics(SM_CYSMICON);
    QImageReader reader(QString::fromLatin1(kStreamingBadgeResource));
    reader.setScaledSize(QSize(cx > 0 ? cx : 16, cy > 0 ? cy : 16));
    const QImage image = reader.read();
    if (image.isNull()) { return nullptr; }
    return image.toHICON();
}

ComPtr<IShellLinkW> createJumpListLink(const std::wstring& exePath, const std::wstring& args,
                                       const std::wstring& title) {
    IShellLinkW* rawLink = nullptr;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&rawLink)))) {
        return {};
    }
    ComPtr<IShellLinkW> link;
    link.attach(rawLink);

    if (FAILED(link->SetPath(exePath.c_str()))) { return {}; }
    if (FAILED(link->SetArguments(args.c_str()))) { return {}; }
    link->SetIconLocation(exePath.c_str(), 0);
    link->SetDescription(title.c_str());

    IPropertyStore* rawStore = nullptr;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&rawStore)))) { return {}; }
    ComPtr<IPropertyStore> store;
    store.attach(rawStore);

    ScopedPropVariant prop;
    if (FAILED(::InitPropVariantFromString(title.c_str(), &prop.value))) { return {}; }
    if (FAILED(store->SetValue(PKEY_Title, prop.value))) { return {}; }
    if (FAILED(store->Commit())) { return {}; }
    return link;
}

} // namespace

struct Win32TaskbarGateway::Native {
    HWND hwnd = nullptr;
    UINT taskbarButtonCreated = 0;
    HICON overlayIcon = nullptr;
    ComPtr<ITaskbarList3> taskbar;
};

Win32TaskbarGateway::Win32TaskbarGateway(QObject* parent)
    : QObject(parent), native_(std::make_unique<Native>()) {
    native_->taskbarButtonCreated = ::RegisterWindowMessageW(L"TaskbarButtonCreated");
    native_->overlayIcon = loadStreamingOverlayIcon();
}

Win32TaskbarGateway::~Win32TaskbarGateway() {
    if (filterInstalled_) {
        if (auto* app = QCoreApplication::instance()) { app->removeNativeEventFilter(this); }
        filterInstalled_ = false;
    }
    if (native_ != nullptr && native_->overlayIcon != nullptr) {
        ::DestroyIcon(native_->overlayIcon);
        native_->overlayIcon = nullptr;
    }
}

void Win32TaskbarGateway::attachWindow(void* nativeWindow) {
    if (native_ == nullptr) { return; }
    auto* hwnd = static_cast<HWND>(nativeWindow);
    native_->hwnd = hwnd;

    if (hwnd == nullptr) {
        if (filterInstalled_) {
            if (auto* app = QCoreApplication::instance()) { app->removeNativeEventFilter(this); }
            filterInstalled_ = false;
        }
        return;
    }

    if (!filterInstalled_) {
        if (auto* app = QCoreApplication::instance()) {
            app->installNativeEventFilter(this);
            filterInstalled_ = true;
        }
    }

    if (native_->taskbarButtonCreated != 0U) {
        ::ChangeWindowMessageFilterEx(hwnd, native_->taskbarButtonCreated, MSGFLT_ALLOW, nullptr);
    }

    ensureTaskbarList();
    applyOverlayNow();
    applyProgressNow();
}

void Win32TaskbarGateway::setCopy(const TaskbarCopy& copy) {
    copy_ = copy;
    applyOverlayNow();
}

void Win32TaskbarGateway::setOverlay(const reducer::TaskbarOverlayState& overlay) {
    lastOverlay_ = overlay;
    applyOverlayNow();
}

void Win32TaskbarGateway::setProgress(const reducer::TaskbarProgressState& progress) {
    lastProgress_ = progress;
    applyProgressNow();
}

void Win32TaskbarGateway::setJumpList(const std::vector<reducer::JumpListPcEntry>& pairedPcs) {
    const QString exePathQt = update::UpdateHandoff::runningExecutablePath();
    if (exePathQt.isEmpty()) { return; }
    const std::wstring exePath = QDir::toNativeSeparators(exePathQt).toStdWString();

    ICustomDestinationList* rawList = nullptr;
    if (FAILED(::CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&rawList)))) {
        qCDebug(lcDishTaskbar) << "ICustomDestinationList creation failed";
        return;
    }
    ComPtr<ICustomDestinationList> list;
    list.attach(rawList);

    list->SetAppID(kAppUserModelId);

    UINT minSlots = 0;
    IObjectArray* rawRemoved = nullptr;
    if (FAILED(list->BeginList(&minSlots, IID_PPV_ARGS(&rawRemoved)))) {
        qCDebug(lcDishTaskbar) << "Jump List BeginList failed";
        return;
    }
    ComPtr<IObjectArray> removed;
    removed.attach(rawRemoved);

    const auto makeCollection = []() -> ComPtr<IObjectCollection> {
        IObjectCollection* raw = nullptr;
        if (FAILED(::CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw)))) {
            return {};
        }
        ComPtr<IObjectCollection> collection;
        collection.attach(raw);
        return collection;
    };

    if (!pairedPcs.empty()) {
        ComPtr<IObjectCollection> pcCollection = makeCollection();
        if (pcCollection) {
            const std::size_t maxSlots =
                minSlots > 0U
                    ? std::min<std::size_t>(pairedPcs.size(), static_cast<std::size_t>(minSlots))
                    : pairedPcs.size();
            for (std::size_t i = 0; i < maxSlots; ++i) {
                net::DishDeepLink deepLink;
                deepLink.target = net::DeepLinkTarget::PcDetail;
                deepLink.id = pairedPcs[i].id;
                const QString uri = QString::fromStdString(net::formatDishDeepLink(deepLink));
                const QString label = QString::fromStdString(pairedPcs[i].label);
                ComPtr<IShellLinkW> item =
                    createJumpListLink(exePath, uri.toStdWString(), label.toStdWString());
                if (item) { pcCollection->AddObject(item.get()); }
            }
            IObjectArray* rawArray = nullptr;
            if (SUCCEEDED(pcCollection->QueryInterface(IID_PPV_ARGS(&rawArray)))) {
                ComPtr<IObjectArray> pcArray;
                pcArray.attach(rawArray);
                const std::wstring category = copy_.pairedPcsCategory.toStdWString();
                if (!category.empty()) { list->AppendCategory(category.c_str(), pcArray.get()); }
            }
        }
    }

    ComPtr<IObjectCollection> tasks = makeCollection();
    if (tasks) {
        const auto addTask = [&](const wchar_t* arg, const QString& label) {
            if (label.isEmpty()) { return; }
            ComPtr<IShellLinkW> item =
                createJumpListLink(exePath, std::wstring(arg), label.toStdWString());
            if (item) { tasks->AddObject(item.get()); }
        };
        addTask(L"dish://scan", copy_.scanForPcsTask);
        addTask(L"dish://setup", copy_.setupControllerTask);
        addTask(L"dish://diagnostics", copy_.diagnosticsTask);
        addTask(L"dish://settings", copy_.settingsTask);

        IObjectArray* rawTasks = nullptr;
        if (SUCCEEDED(tasks->QueryInterface(IID_PPV_ARGS(&rawTasks)))) {
            ComPtr<IObjectArray> taskArray;
            taskArray.attach(rawTasks);
            list->AddUserTasks(taskArray.get());
        }
    }

    if (FAILED(list->CommitList())) { qCDebug(lcDishTaskbar) << "Jump List CommitList failed"; }
}

bool Win32TaskbarGateway::nativeEventFilter(const QByteArray& eventType, void* message,
                                            qintptr* /*result*/) {
    if (native_ == nullptr || message == nullptr || native_->hwnd == nullptr) { return false; }
    if (eventType != QByteArrayLiteral("windows_generic_MSG")) { return false; }
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->hwnd == native_->hwnd && native_->taskbarButtonCreated != 0U &&
        msg->message == native_->taskbarButtonCreated) {
        native_->taskbar.reset();
        ensureTaskbarList();
        applyOverlayNow();
        applyProgressNow();
    }
    return false;
}

void Win32TaskbarGateway::ensureTaskbarList() {
    if (native_ == nullptr || native_->taskbar) { return; }
    ITaskbarList3* raw = nullptr;
    if (FAILED(::CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&raw)))) {
        return;
    }
    ComPtr<ITaskbarList3> candidate;
    candidate.attach(raw);
    if (FAILED(candidate->HrInit())) { return; }
    native_->taskbar = std::move(candidate);
}

void Win32TaskbarGateway::applyOverlayNow() {
    if (native_ == nullptr || native_->hwnd == nullptr) { return; }
    ensureTaskbarList();
    if (!native_->taskbar) { return; }

    if (lastOverlay_.active && native_->overlayIcon != nullptr) {
        const QString formatted =
            copy_.streamingOverlayDescription
                ? copy_.streamingOverlayDescription(lastOverlay_.streamingSlots)
                : QString();
        const std::wstring desc = formatted.toStdWString();
        native_->taskbar->SetOverlayIcon(native_->hwnd, native_->overlayIcon, desc.c_str());
    } else {
        native_->taskbar->SetOverlayIcon(native_->hwnd, nullptr, L"");
    }
}

void Win32TaskbarGateway::applyProgressNow() {
    if (native_ == nullptr || native_->hwnd == nullptr) { return; }
    ensureTaskbarList();
    if (!native_->taskbar) { return; }

    switch (lastProgress_.mode) {
    case reducer::TaskbarProgressMode::None:
        native_->taskbar->SetProgressState(native_->hwnd, TBPF_NOPROGRESS);
        break;
    case reducer::TaskbarProgressMode::Indeterminate:
        native_->taskbar->SetProgressState(native_->hwnd, TBPF_INDETERMINATE);
        break;
    case reducer::TaskbarProgressMode::Normal:
        native_->taskbar->SetProgressState(native_->hwnd, TBPF_NORMAL);
        native_->taskbar->SetProgressValue(native_->hwnd, lastProgress_.completed,
                                           lastProgress_.total);
        break;
    case reducer::TaskbarProgressMode::Error:
        native_->taskbar->SetProgressState(native_->hwnd, TBPF_ERROR);
        native_->taskbar->SetProgressValue(native_->hwnd, lastProgress_.completed,
                                           lastProgress_.total);
        break;
    }
}

} // namespace dish::source
