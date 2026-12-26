// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenMediaControls.h"

#include <atomic>
#include <cwchar>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objidl.h>
#include <roapi.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.media.h>
#include <winstring.h>
#include <wrl/client.h>
#endif

namespace dish::source::screen {

#ifdef _WIN32
namespace {

using SmtcInterface = ABI::Windows::Media::ISystemMediaTransportControls;
using SmtcDisplayUpdater = ABI::Windows::Media::ISystemMediaTransportControlsDisplayUpdater;
using SmtcMusicProps = ABI::Windows::Media::IMusicDisplayProperties;
using SmtcButtonArgs = ABI::Windows::Media::ISystemMediaTransportControlsButtonPressedEventArgs;
using SmtcButtonHandlerBase = ABI::Windows::Foundation::ITypedEventHandler<
    ABI::Windows::Media::SystemMediaTransportControls*,
    ABI::Windows::Media::SystemMediaTransportControlsButtonPressedEventArgs*>;

class ScopedHString {
  public:
    explicit ScopedHString(const wchar_t* text) noexcept {
        if (text != nullptr) {
            const auto len = static_cast<UINT32>(std::wcslen(text));
            if (FAILED(::WindowsCreateString(text, len, &value_))) { value_ = nullptr; }
        }
    }
    ~ScopedHString() {
        if (value_ != nullptr) { ::WindowsDeleteString(value_); }
    }
    ScopedHString(const ScopedHString&) = delete;
    ScopedHString& operator=(const ScopedHString&) = delete;

    HSTRING get() const noexcept { return value_; }

  private:
    HSTRING value_ = nullptr;
};

class ButtonPressedHandler final : public SmtcButtonHandlerBase, public IAgileObject {
  public:
    ButtonPressedHandler(ScreenMediaControls::ActionCallback onPlay,
                         ScreenMediaControls::ActionCallback onPause)
        : onPlay_(std::move(onPlay)), onPause_(std::move(onPause)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1UL, std::memory_order_relaxed) + 1UL;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = refCount_.fetch_sub(1UL, std::memory_order_acq_rel) - 1UL;
        if (remaining == 0UL) { delete this; }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (ppvObject == nullptr) { return E_POINTER; }
        if (::IsEqualIID(riid, __uuidof(IUnknown)) != FALSE ||
            ::IsEqualIID(riid, __uuidof(SmtcButtonHandlerBase)) != FALSE) {
            *ppvObject = static_cast<SmtcButtonHandlerBase*>(this);
            AddRef();
            return S_OK;
        }
        if (::IsEqualIID(riid, __uuidof(IAgileObject)) != FALSE) {
            *ppvObject = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(SmtcInterface* /*sender*/, SmtcButtonArgs* args) override {
        if (args == nullptr) { return S_OK; }
        ABI::Windows::Media::SystemMediaTransportControlsButton button =
            ABI::Windows::Media::SystemMediaTransportControlsButton_Play;
        if (FAILED(args->get_Button(&button))) { return S_OK; }

        if (button == ABI::Windows::Media::SystemMediaTransportControlsButton_Play) {
            if (onPlay_) { onPlay_(); }
        } else if (button == ABI::Windows::Media::SystemMediaTransportControlsButton_Pause ||
                   button == ABI::Windows::Media::SystemMediaTransportControlsButton_Stop) {
            if (onPause_) { onPause_(); }
        }
        return S_OK;
    }

  private:
    ~ButtonPressedHandler() = default;

    std::atomic<ULONG> refCount_{1UL};
    ScreenMediaControls::ActionCallback onPlay_;
    ScreenMediaControls::ActionCallback onPause_;
};

} // namespace
#endif

struct ScreenMediaControls::Impl {
#ifdef _WIN32
    Microsoft::WRL::ComPtr<SmtcInterface> smtc;
    Microsoft::WRL::ComPtr<ButtonPressedHandler> handler;
    EventRegistrationToken buttonToken{};
    bool hasButtonToken = false;
    bool active = false;
#endif
};

ScreenMediaControls::ScreenMediaControls() : impl_(std::make_unique<Impl>()) {}

ScreenMediaControls::~ScreenMediaControls() { detach(); }

bool ScreenMediaControls::attachWindow(void* hwnd, ActionCallback onPlayRequested,
                                       ActionCallback onPauseRequested) {
    detach();
#ifdef _WIN32
    if (hwnd == nullptr) { return false; }

    const ScopedHString className(RuntimeClass_Windows_Media_SystemMediaTransportControls);
    if (className.get() == nullptr) { return false; }

    Microsoft::WRL::ComPtr<ISystemMediaTransportControlsInterop> interop;
    HRESULT hr = ::RoGetActivationFactory(className.get(), IID_PPV_ARGS(&interop));
    if (FAILED(hr) || interop == nullptr) { return false; }

    Microsoft::WRL::ComPtr<SmtcInterface> smtc;
    hr = interop->GetForWindow(static_cast<HWND>(hwnd), IID_PPV_ARGS(&smtc));
    if (FAILED(hr) || smtc == nullptr) { return false; }

    Microsoft::WRL::ComPtr<ButtonPressedHandler> handler;
    handler.Attach(
        new ButtonPressedHandler(std::move(onPlayRequested), std::move(onPauseRequested)));

    EventRegistrationToken token{};
    hr = smtc->add_ButtonPressed(handler.Get(), &token);
    if (FAILED(hr)) { return false; }

    smtc->put_IsEnabled(static_cast<boolean>(0));
    smtc->put_IsPlayEnabled(static_cast<boolean>(0));
    smtc->put_IsPauseEnabled(static_cast<boolean>(0));
    smtc->put_IsStopEnabled(static_cast<boolean>(0));
    smtc->put_PlaybackStatus(ABI::Windows::Media::MediaPlaybackStatus_Closed);

    impl_->smtc = std::move(smtc);
    impl_->handler = std::move(handler);
    impl_->buttonToken = token;
    impl_->hasButtonToken = true;
    impl_->active = false;
    return true;
#else
    static_cast<void>(hwnd);
    static_cast<void>(onPlayRequested);
    static_cast<void>(onPauseRequested);
    return false;
#endif
}

void ScreenMediaControls::detach() {
#ifdef _WIN32
    if (!impl_) { return; }
    if (impl_->smtc != nullptr) {
        if (impl_->hasButtonToken) {
            impl_->smtc->remove_ButtonPressed(impl_->buttonToken);
            impl_->hasButtonToken = false;
        }
        impl_->smtc->put_IsEnabled(static_cast<boolean>(0));
        impl_->smtc->put_PlaybackStatus(ABI::Windows::Media::MediaPlaybackStatus_Closed);
        Microsoft::WRL::ComPtr<SmtcDisplayUpdater> updater;
        if (SUCCEEDED(impl_->smtc->get_DisplayUpdater(&updater)) && updater != nullptr) {
            updater->ClearAll();
            updater->Update();
        }
        impl_->smtc.Reset();
    }
    impl_->handler.Reset();
    impl_->active = false;
#endif
}

void ScreenMediaControls::setState(bool soundAloneActive, bool playing, const std::wstring& title) {
#ifdef _WIN32
    if (!impl_ || impl_->smtc == nullptr) { return; }
    if (!soundAloneActive) {
        if (!impl_->active) { return; }
        impl_->active = false;
        impl_->smtc->put_IsPlayEnabled(static_cast<boolean>(0));
        impl_->smtc->put_IsPauseEnabled(static_cast<boolean>(0));
        impl_->smtc->put_IsStopEnabled(static_cast<boolean>(0));
        impl_->smtc->put_IsEnabled(static_cast<boolean>(0));
        impl_->smtc->put_PlaybackStatus(ABI::Windows::Media::MediaPlaybackStatus_Closed);
        Microsoft::WRL::ComPtr<SmtcDisplayUpdater> updater;
        if (SUCCEEDED(impl_->smtc->get_DisplayUpdater(&updater)) && updater != nullptr) {
            updater->ClearAll();
            updater->Update();
        }
        return;
    }

    impl_->active = true;
    impl_->smtc->put_IsEnabled(static_cast<boolean>(1));
    impl_->smtc->put_IsPlayEnabled(static_cast<boolean>(1));
    impl_->smtc->put_IsPauseEnabled(static_cast<boolean>(1));
    impl_->smtc->put_IsStopEnabled(static_cast<boolean>(1));
    impl_->smtc->put_PlaybackStatus(playing ? ABI::Windows::Media::MediaPlaybackStatus_Playing
                                            : ABI::Windows::Media::MediaPlaybackStatus_Paused);

    Microsoft::WRL::ComPtr<SmtcDisplayUpdater> updater;
    if (SUCCEEDED(impl_->smtc->get_DisplayUpdater(&updater)) && updater != nullptr) {
        updater->put_Type(ABI::Windows::Media::MediaPlaybackType_Music);
        Microsoft::WRL::ComPtr<SmtcMusicProps> music;
        if (SUCCEEDED(updater->get_MusicProperties(&music)) && music != nullptr) {
            const ScopedHString titleStr(title.empty() ? L"PC sound" : title.c_str());
            if (titleStr.get() != nullptr) { music->put_Title(titleStr.get()); }
            const ScopedHString artistStr(L"Dish");
            if (artistStr.get() != nullptr) { music->put_Artist(artistStr.get()); }
        }
        updater->Update();
    }
#else
    static_cast<void>(soundAloneActive);
    static_cast<void>(playing);
    static_cast<void>(title);
#endif
}

bool ScreenMediaControls::isAttached() const noexcept {
#ifdef _WIN32
    return impl_ && impl_->smtc != nullptr;
#else
    return false;
#endif
}

} // namespace dish::source::screen
