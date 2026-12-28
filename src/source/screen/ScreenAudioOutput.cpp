// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenAudioOutput.h"

#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/ScreenWire.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#include <array>
#include <mutex>
#include <new>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <windows.h>
#include <wrl/client.h>
#endif

namespace dish::source::screen {

namespace {

#ifdef _WIN32
// Canonical KS subformat GUIDs defined inline so no ksuser.lib export drift can
// affect linking.
constexpr GUID kSubformatIeeeFloat = {
    0x00000003UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
constexpr GUID kSubformatPcm = {
    0x00000001UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
// Inline PKEY_AudioEndpoint_FormFactor so no external devpkey export is required.
constexpr PROPERTYKEY kPkeyAudioEndpointFormFactor = {
    {0x1da5d803UL, 0xd492U, 0x4eddU, {0x8cU, 0x23U, 0xe0U, 0xc0U, 0xffU, 0xeeU, 0x7fU, 0x0eU}},
    0UL};

constexpr REFERENCE_TIME kFallbackBufferDuration100ns = 100'000LL; // 10 ms
constexpr DWORD kAudioWaitTimeoutMs = 50UL;
constexpr DWORD kEndpointReopenDelayMs = 100UL;
constexpr int kMaxOpenAttempts = 5;

bool isHeadphoneOrHeadsetEndpoint(IMMDevice* device) noexcept {
    if (device == nullptr) { return false; }
    Microsoft::WRL::ComPtr<IPropertyStore> props;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &props)) || props == nullptr) { return false; }
    PROPVARIANT pv;
    ::PropVariantInit(&pv);
    bool removablePersonal = false;
    if (SUCCEEDED(props->GetValue(kPkeyAudioEndpointFormFactor, &pv)) && pv.vt == VT_UI4) {
        // EndpointFormFactor: Headphones (3), Headset (5). HDMI/DisplayPort is
        // DigitalAudioDisplayDevice (9) and Speakers is (1), both recover automatically.
        removablePersonal = (pv.uintVal == static_cast<ULONG>(Headphones) ||
                             pv.uintVal == static_cast<ULONG>(Headset));
    }
    ::PropVariantClear(&pv);
    return removablePersonal;
}

dish::screen::MixFormatInfo inspectMixFormat(const WAVEFORMATEX* fmt) noexcept {
    dish::screen::MixFormatInfo info{};
    if (fmt == nullptr || fmt->nChannels == 0U || fmt->nSamplesPerSec == 0U) { return info; }
    info.sampleRate = fmt->nSamplesPerSec;
    info.channels = fmt->nChannels;

    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32U) {
        info.sampleFormat = dish::screen::MixSampleFormat::Float32;
        return info;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_PCM && fmt->wBitsPerSample == 16U) {
        info.sampleFormat = dish::screen::MixSampleFormat::Int16;
        return info;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        fmt->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        if (::IsEqualGUID(ext->SubFormat, kSubformatIeeeFloat) != FALSE &&
            fmt->wBitsPerSample == 32U) {
            info.sampleFormat = dish::screen::MixSampleFormat::Float32;
        } else if (::IsEqualGUID(ext->SubFormat, kSubformatPcm) != FALSE &&
                   fmt->wBitsPerSample == 16U) {
            info.sampleFormat = dish::screen::MixSampleFormat::Int16;
        }
    }
    return info;
}

// Shared guard between ScreenAudioOutput and IMMNotificationClient callbacks so
// an in-flight MMDevice RPC notification during teardown cannot use-after-free
// Impl or signal a closed Win32 HANDLE.
struct WatcherState {
    std::atomic<bool> endpointLost{false};
    dish::thread::TrackedMutex wakeMtx{"screen.audio.wake"};
    bool detached = false;
    HANDLE wakeEvent = nullptr;

    void signalEndpointLost() noexcept {
        endpointLost.store(true, std::memory_order_release);
        try {
            const std::lock_guard<dish::thread::TrackedMutex> lock(wakeMtx);
            if (!detached && wakeEvent != nullptr) { ::SetEvent(wakeEvent); }
        } catch (...) {
            // Notification must never throw across COM RPC boundaries.
            endpointLost.store(true, std::memory_order_release);
        }
    }

    void detach() noexcept {
        try {
            const std::lock_guard<dish::thread::TrackedMutex> lock(wakeMtx);
            detached = true;
            wakeEvent = nullptr;
        } catch (...) {
            detached = true;
            wakeEvent = nullptr;
        }
    }
};

class EndpointWatcher final : public IMMNotificationClient {
  public:
    explicit EndpointWatcher(std::shared_ptr<WatcherState> state) noexcept
        : state_(std::move(state)) {}

    void setActiveEndpointId(const wchar_t* id) {
        const std::lock_guard<dish::thread::TrackedMutex> lock(mtx_);
        activeId_ = id != nullptr ? std::wstring(id) : std::wstring();
    }

    // IUnknown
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
            ::IsEqualIID(riid, __uuidof(IMMNotificationClient)) != FALSE) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    // IMMNotificationClient
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR pwstrDeviceId,
                                                   DWORD dwNewState) override {
        if (dwNewState != DEVICE_STATE_ACTIVE && matchesActive(pwstrDeviceId)) {
            triggerInvalidated();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR /*pwstrDeviceId*/) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR pwstrDeviceId) override {
        if (matchesActive(pwstrDeviceId)) { triggerInvalidated(); }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                     LPCWSTR pwstrDefaultDeviceId) override {
        if (flow != eRender || role != eConsole) { return S_OK; }
        bool changed = false;
        {
            const std::lock_guard<dish::thread::TrackedMutex> lock(mtx_);
            if (!activeId_.empty()) {
                changed = (pwstrDefaultDeviceId == nullptr || activeId_ != pwstrDefaultDeviceId);
            }
        }
        if (changed) { triggerInvalidated(); }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR /*pwstrDeviceId*/,
                                                     const PROPERTYKEY /*key*/) override {
        return S_OK;
    }

  private:
    ~EndpointWatcher() = default;

    bool matchesActive(LPCWSTR deviceId) const {
        if (deviceId == nullptr) { return false; }
        const std::lock_guard<dish::thread::TrackedMutex> lock(mtx_);
        return !activeId_.empty() && activeId_ == deviceId;
    }

    void triggerInvalidated() noexcept {
        if (state_ != nullptr) { state_->signalEndpointLost(); }
    }

    std::atomic<ULONG> refCount_{1UL};
    mutable dish::thread::TrackedMutex mtx_{"screen.audio.endpoint"};
    std::wstring activeId_;
    std::shared_ptr<WatcherState> state_;
};
#endif

} // namespace

struct ScreenAudioOutput::Impl {
#ifdef _WIN32
    HANDLE wakeEvent = nullptr;
    HANDLE audioEvent = nullptr;
    std::shared_ptr<WatcherState> watcherState;

    ~Impl() {
        if (watcherState != nullptr) {
            watcherState->detach();
            watcherState.reset();
        }
        if (audioEvent != nullptr) {
            ::CloseHandle(audioEvent);
            audioEvent = nullptr;
        }
        if (wakeEvent != nullptr) {
            ::CloseHandle(wakeEvent);
            wakeEvent = nullptr;
        }
    }
#endif
};

ScreenAudioOutput::ScreenAudioOutput(dish::screen::PlaybackBuffer& buffer,
                                     SystemStoppedCallback onSystemStopped,
                                     EndpointLossPolicy lossPolicy)
    : buffer_(buffer), onSystemStopped_(std::move(onSystemStopped)), lossPolicy_(lossPolicy),
      impl_(std::make_unique<Impl>()) {}

ScreenAudioOutput::~ScreenAudioOutput() { stop(); }

bool ScreenAudioOutput::start() {
#ifdef _WIN32
    if (thread_.joinable()) { return true; }
    if (impl_->wakeEvent == nullptr) {
        impl_->wakeEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (impl_->audioEvent == nullptr) {
        impl_->audioEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (impl_->wakeEvent == nullptr || impl_->audioEvent == nullptr) { return false; }
    impl_->watcherState = std::make_shared<WatcherState>();
    impl_->watcherState->wakeEvent = impl_->wakeEvent;
    stopping_.store(false, std::memory_order_release);
    systemStopFired_.store(false, std::memory_order_release);
    thread_ = std::thread([this] { run(); });
    return true;
#else
    return false;
#endif
}

void ScreenAudioOutput::stop() {
    stopping_.store(true, std::memory_order_seq_cst);
#ifdef _WIN32
    if (impl_ && impl_->wakeEvent != nullptr) { ::SetEvent(impl_->wakeEvent); }
#endif
    if (thread_.joinable()) { thread_.join(); }
#ifdef _WIN32
    if (impl_ && impl_->watcherState != nullptr) { impl_->watcherState->detach(); }
#endif
    playing_.store(false, std::memory_order_release);
}

void ScreenAudioOutput::setPlaying(bool playing) noexcept {
    playing_.store(playing, std::memory_order_release);
#ifdef _WIN32
    if (impl_ && impl_->wakeEvent != nullptr) { ::SetEvent(impl_->wakeEvent); }
#endif
}

void ScreenAudioOutput::notifySystemStopped(StopCause cause) noexcept {
    if (systemStopFired_.exchange(true, std::memory_order_acq_rel)) { return; }
    playing_.store(false, std::memory_order_release);
    if (onSystemStopped_) {
        try {
            onSystemStopped_(cause);
        } catch (...) {
            // System-stopped callback must not escape the audio thread.
            enginePeriodFrames_.store(0U, std::memory_order_relaxed);
        }
    }
}

void ScreenAudioOutput::run() noexcept {
    try {
        runLoop();
    } catch (...) { enginePeriodFrames_.store(0U, std::memory_order_relaxed); }
}

void ScreenAudioOutput::runLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaAudio);
    const ScopedThreadPriority priority(thread::ThreadRole::MediaAudio);

#ifdef _WIN32
    const HRESULT coHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comOwned = SUCCEEDED(coHr);
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) { return; }

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    const HRESULT hr = ::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                          IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || enumerator == nullptr) {
        if (comOwned) { ::CoUninitialize(); }
        return;
    }

    const std::shared_ptr<WatcherState> watcherState = impl_->watcherState;
    auto* rawWatcher = new (std::nothrow) EndpointWatcher(watcherState);
    if (rawWatcher == nullptr) {
        if (comOwned) { ::CoUninitialize(); }
        return;
    }
    Microsoft::WRL::ComPtr<EndpointWatcher> watcher;
    watcher.Attach(rawWatcher);
    const bool watcherRegistered =
        SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(watcher.Get()));

    dish::screen::AudioRenderFeeder feeder;
    Microsoft::WRL::ComPtr<IAudioClient> client;
    Microsoft::WRL::ComPtr<IAudioRenderClient> renderClient;
    UINT32 bufferFrameCount = 0U;
    bool streamStarted = false;
    bool activeEndpointIsHeadphone = false;
    int openFailures = 0;

    const auto teardownStream = [&] {
        if (client != nullptr && streamStarted) { client->Stop(); }
        streamStarted = false;
        activeEndpointIsHeadphone = false;
        renderClient.Reset();
        client.Reset();
        bufferFrameCount = 0U;
        enginePeriodFrames_.store(0U, std::memory_order_release);
        usedAudioClient3_.store(false, std::memory_order_release);
        watcher->setActiveEndpointId(nullptr);
        feeder.reset();
    };

    const auto openStream = [&]() -> bool {
        teardownStream();
        watcherState->endpointLost.store(false, std::memory_order_release);

        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
            device == nullptr) {
            return false;
        }

        const bool isHeadphone = isHeadphoneOrHeadsetEndpoint(device.Get());
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(device->GetId(&rawId)) && rawId != nullptr) {
            watcher->setActiveEndpointId(rawId);
            ::CoTaskMemFree(rawId);
        }

        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(client.GetAddressOf()))) ||
            client == nullptr) {
            teardownStream();
            return false;
        }

        WAVEFORMATEX* mixFormat = nullptr;
        if (FAILED(client->GetMixFormat(&mixFormat)) || mixFormat == nullptr) {
            teardownStream();
            return false;
        }

        const dish::screen::MixFormatInfo fmtInfo = inspectMixFormat(mixFormat);
        if (fmtInfo.sampleFormat == dish::screen::MixSampleFormat::Unsupported) {
            ::CoTaskMemFree(mixFormat);
            teardownStream();
            return false;
        }

        bool initialized = false;
        bool usedClient3 = false;
        UINT32 chosenPeriod = 0U;

        Microsoft::WRL::ComPtr<IAudioClient3> client3;
        if (SUCCEEDED(client.As(&client3)) && client3 != nullptr) {
            UINT32 defaultPeriod = 0U;
            UINT32 fundamentalPeriod = 0U;
            UINT32 minPeriod = 0U;
            UINT32 maxPeriod = 0U;
            if (SUCCEEDED(client3->GetSharedModeEnginePeriod(
                    mixFormat, &defaultPeriod, &fundamentalPeriod, &minPeriod, &maxPeriod)) &&
                minPeriod > 0U) {
                const HRESULT init3Hr = client3->InitializeSharedAudioStream(
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minPeriod, mixFormat, nullptr);
                if (SUCCEEDED(init3Hr)) {
                    initialized = true;
                    usedClient3 = true;
                    chosenPeriod = minPeriod;
                }
            }
        }

        if (!initialized) {
            const HRESULT initHr =
                client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                   kFallbackBufferDuration100ns, 0LL, mixFormat, nullptr);
            if (FAILED(initHr)) {
                ::CoTaskMemFree(mixFormat);
                teardownStream();
                return false;
            }
        }
        ::CoTaskMemFree(mixFormat);

        if (FAILED(client->GetBufferSize(&bufferFrameCount)) || bufferFrameCount == 0U ||
            FAILED(client->SetEventHandle(impl_->audioEvent)) ||
            FAILED(client->GetService(IID_PPV_ARGS(&renderClient))) || renderClient == nullptr) {
            teardownStream();
            return false;
        }

        feeder.configure(fmtInfo);
        if (chosenPeriod == 0U) { chosenPeriod = bufferFrameCount; }
        enginePeriodFrames_.store(chosenPeriod, std::memory_order_release);
        usedAudioClient3_.store(usedClient3, std::memory_order_release);

        // Pre-fill silence before Start so the first engine period never glitches.
        BYTE* initBuf = nullptr;
        if (SUCCEEDED(renderClient->GetBuffer(bufferFrameCount, &initBuf)) && initBuf != nullptr) {
            renderClient->ReleaseBuffer(bufferFrameCount, AUDCLNT_BUFFERFLAGS_SILENT);
        }

        if (FAILED(client->Start())) {
            teardownStream();
            return false;
        }
        activeEndpointIsHeadphone = isHeadphone;
        streamStarted = true;
        return true;
    };

    const auto handleEndpointInvalidated = [&](bool endpointSwitchedOrRemoved, bool wasHeadphone) {
        teardownStream();
        buffer_.reprimeConsumer();
        openFailures = 0;
        if (shouldStopOnEndpointLoss(lossPolicy_, endpointSwitchedOrRemoved, wasHeadphone)) {
            notifySystemStopped(StopCause::EndpointLost);
        } else {
            ::WaitForSingleObject(impl_->wakeEvent, kEndpointReopenDelayMs);
        }
    };

    const std::array<HANDLE, 2> waitHandles{impl_->wakeEvent, impl_->audioEvent};
    while (!stopping_.load(std::memory_order_seq_cst)) {
        const bool wantPlay = playing_.load(std::memory_order_acquire);

        if (watcherState->endpointLost.exchange(false, std::memory_order_acq_rel)) {
            const bool wasActive = streamStarted;
            const bool wasHeadphone = activeEndpointIsHeadphone;
            if (wasActive || wantPlay) {
                handleEndpointInvalidated(/*endpointSwitchedOrRemoved=*/true, wasHeadphone);
            } else {
                teardownStream();
                buffer_.reprimeConsumer();
                openFailures = 0;
            }
            continue;
        }

        if (!wantPlay) {
            openFailures = 0;
            if (streamStarted) {
                teardownStream();
                buffer_.reprimeConsumer();
            }
            ::WaitForSingleObject(impl_->wakeEvent, kAudioWaitTimeoutMs);
            continue;
        }

        if (!streamStarted) {
            if (openFailures == 0) { systemStopFired_.store(false, std::memory_order_release); }
            if (!openStream()) {
                ++openFailures;
                if (openFailures >= kMaxOpenAttempts) {
                    openFailures = 0;
                    buffer_.reprimeConsumer();
                    notifySystemStopped(StopCause::OpenFailed);
                } else {
                    ::WaitForSingleObject(impl_->wakeEvent, kAudioWaitTimeoutMs);
                }
                continue;
            }
            openFailures = 0;
        }

        const DWORD waitRc = ::WaitForMultipleObjects(
            static_cast<DWORD>(waitHandles.size()), waitHandles.data(), FALSE, kAudioWaitTimeoutMs);
        if (stopping_.load(std::memory_order_seq_cst)) { break; }
        if (waitRc == WAIT_OBJECT_0) { continue; }
        if (waitRc != (WAIT_OBJECT_0 + 1UL)) { continue; }

        UINT32 padding = 0U;
        const HRESULT padHr = client->GetCurrentPadding(&padding);
        if (padHr == AUDCLNT_E_DEVICE_INVALIDATED) {
            const bool wasHeadphone = activeEndpointIsHeadphone;
            handleEndpointInvalidated(/*endpointSwitchedOrRemoved=*/false, wasHeadphone);
            continue;
        }
        if (FAILED(padHr) || padding >= bufferFrameCount) { continue; }

        const UINT32 available = bufferFrameCount - padding;
        BYTE* dst = nullptr;
        const HRESULT bufHr = renderClient->GetBuffer(available, &dst);
        if (bufHr == AUDCLNT_E_DEVICE_INVALIDATED) {
            const bool wasHeadphone = activeEndpointIsHeadphone;
            handleEndpointInvalidated(/*endpointSwitchedOrRemoved=*/false, wasHeadphone);
            continue;
        }
        if (FAILED(bufHr) || dst == nullptr) { continue; }

        feeder.fill(buffer_, reinterpret_cast<std::uint8_t*>(dst), available);
        const HRESULT relHr = renderClient->ReleaseBuffer(available, 0UL);
        if (relHr == AUDCLNT_E_DEVICE_INVALIDATED) {
            const bool wasHeadphone = activeEndpointIsHeadphone;
            handleEndpointInvalidated(/*endpointSwitchedOrRemoved=*/false, wasHeadphone);
        }
    }

    teardownStream();
    if (watcherRegistered) { enumerator->UnregisterEndpointNotificationCallback(watcher.Get()); }
    watcherState->detach();
    watcher.Reset();
    enumerator.Reset();
    if (comOwned) { ::CoUninitialize(); }
#else
    static_cast<void>(buffer_);
#endif
}

} // namespace dish::source::screen
