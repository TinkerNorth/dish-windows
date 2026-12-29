// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenAudioOutput.h"

#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/ScreenWire.h"
#include "core/thread/Seqlock.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#include <algorithm>
#include <array>
#include <cwctype>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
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
// Inline PKEY_AudioEndpoint_FormFactor, PKEY_Device_FriendlyName, and
// PKEY_Device_DeviceDesc so no external devpkey export is required.
constexpr PROPERTYKEY kPkeyAudioEndpointFormFactor = {
    {0x1da5d803UL, 0xd492U, 0x4eddU, {0x8cU, 0x23U, 0xe0U, 0xc0U, 0xffU, 0xeeU, 0x7fU, 0x0eU}},
    0UL};
constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254eUL, 0xdf1cU, 0x4efdU, {0x80U, 0x20U, 0x67U, 0xd1U, 0x46U, 0xa8U, 0x50U, 0xe0U}},
    14UL};
constexpr PROPERTYKEY kPkeyDeviceDesc = {
    {0xa45c254eUL, 0xdf1cU, 0x4efdU, {0x80U, 0x20U, 0x67U, 0xd1U, 0x46U, 0xa8U, 0x50U, 0xe0U}},
    2UL};

constexpr REFERENCE_TIME kFallbackBufferDuration100ns = 100'000LL; // 10 ms
constexpr DWORD kAudioWaitTimeoutMs = 50UL;
constexpr DWORD kEndpointReopenDelayMs = 100UL;

bool isHeadphoneOrHeadsetEndpoint(IMMDevice* device) noexcept {
    if (device == nullptr) { return false; }
    Microsoft::WRL::ComPtr<IPropertyStore> props;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &props)) || props == nullptr) { return false; }
    PROPVARIANT pv;
    ::PropVariantInit(&pv);
    bool removablePersonal = false;
    bool ambiguousFormFactor = true;
    if (SUCCEEDED(props->GetValue(kPkeyAudioEndpointFormFactor, &pv)) && pv.vt == VT_UI4) {
        const ULONG ff = pv.uintVal;
        if (ff == static_cast<ULONG>(Headphones) || ff == static_cast<ULONG>(Headset)) {
            removablePersonal = true;
            ambiguousFormFactor = false;
        } else if (ff != static_cast<ULONG>(UnknownFormFactor) &&
                   ff != static_cast<ULONG>(LineLevel)) {
            ambiguousFormFactor = false;
        }
    }
    ::PropVariantClear(&pv);

    if (!removablePersonal && ambiguousFormFactor) {
        for (const PROPERTYKEY& key : {kPkeyDeviceFriendlyName, kPkeyDeviceDesc}) {
            ::PropVariantInit(&pv);
            if (SUCCEEDED(props->GetValue(key, &pv)) && pv.vt == VT_LPWSTR &&
                pv.pwszVal != nullptr) {
                if (ScreenAudioOutput::friendlyNameIndicatesHeadphone(pv.pwszVal)) {
                    removablePersonal = true;
                }
            }
            ::PropVariantClear(&pv);
            if (removablePersonal) { break; }
        }
    }
    return removablePersonal;
}

dish::screen::MixFormatInfo inspectMixFormat(const WAVEFORMATEX* fmt) noexcept {
    if (fmt == nullptr) { return {}; }
    bool extFloat = false;
    bool extPcm = false;
    std::uint16_t channels = fmt->nChannels;
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        fmt->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        extFloat = (::IsEqualGUID(ext->SubFormat, kSubformatIeeeFloat) != FALSE);
        extPcm = (::IsEqualGUID(ext->SubFormat, kSubformatPcm) != FALSE);
        channels = ScreenAudioOutput::effectiveChannelsFromMask(fmt->nChannels, ext->dwChannelMask);
    }
    return ScreenAudioOutput::classifyMixFormat(fmt->wFormatTag, fmt->wBitsPerSample,
                                                fmt->nSamplesPerSec, channels, extFloat, extPcm);
}

// PKEY_AudioEngine_DeviceFormat ({F19F064D-082C-4E27-BC73-6882A1BB8E4C}, 0)
constexpr PROPERTYKEY kPkeyAudioEngineDeviceFormat = {
    {0xF19F064DUL, 0x082CU, 0x4E27U, {0xBCU, 0x73U, 0x68U, 0x82U, 0xA1U, 0xBBU, 0x8EU, 0x4CU}},
    0UL};

struct EndpointNameSnapshot {
    static constexpr std::size_t kMaxBytes = 192U;
    std::array<char, kMaxBytes> utf8{};
    std::uint16_t length = 0U;
};

void readDeviceFriendlyNameUtf8(IMMDevice* device, EndpointNameSnapshot& out) noexcept {
    out = EndpointNameSnapshot{};
    if (device == nullptr) { return; }
    Microsoft::WRL::ComPtr<IPropertyStore> props;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &props)) || props == nullptr) { return; }
    PROPVARIANT pv{};
    ::PropVariantInit(&pv);
    if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &pv)) && pv.vt == VT_LPWSTR &&
        pv.pwszVal != nullptr) {
        const int needed =
            ::WideCharToMultiByte(CP_UTF8, 0UL, pv.pwszVal, -1, nullptr, 0, nullptr, nullptr);
        if (needed > 1) {
            std::array<char, EndpointNameSnapshot::kMaxBytes + 1U> buf{};
            const int written = ::WideCharToMultiByte(
                CP_UTF8, 0UL, pv.pwszVal, -1, buf.data(),
                static_cast<int>(EndpointNameSnapshot::kMaxBytes), nullptr, nullptr);
            if (written > 1) {
                const auto copyLen = std::min<std::size_t>(static_cast<std::size_t>(written - 1),
                                                           EndpointNameSnapshot::kMaxBytes);
                std::memcpy(out.utf8.data(), buf.data(), copyLen);
                out.length = static_cast<std::uint16_t>(copyLen);
            }
        }
    }
    ::PropVariantClear(&pv);
}

// Fixed-size trivially copyable snapshot published by MediaAudio runLoop() and
// read lock-free by COM RPC IMMNotificationClient callbacks (0 TrackedMutexes,
// 0 heap allocations on MediaAudio).
struct EndpointIdSnapshot {
    static constexpr std::size_t kMaxChars = 256U;
    std::array<wchar_t, kMaxChars> chars{};
    std::uint16_t length = 0U;
    bool isHeadphone = false;
};

// Shared guard between ScreenAudioOutput and IMMNotificationClient callbacks so
// an in-flight MMDevice RPC notification during teardown cannot use-after-free
// Impl or signal a closed Win32 HANDLE.
struct WatcherState {
    std::atomic<bool> endpointLost{false};
    std::atomic<bool> formatReprobeNeeded{false};
    dish::thread::TrackedMutex wakeMtx{"screen.audio.wake"};
    bool detached = false;
    HANDLE wakeEvent = nullptr;

    void signalEndpointLost() noexcept {
        endpointLost.store(true, std::memory_order_release);
        wakeWaiter();
    }

    void signalFormatReprobe() noexcept {
        formatReprobeNeeded.store(true, std::memory_order_release);
        wakeWaiter();
    }

    void wakeWaiter() noexcept {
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

    // Single-writer (MediaAudio thread) wait-free Seqlock update: zero mutexes,
    // zero heap allocations.
    void setActiveEndpointId(const wchar_t* id, bool isHeadphone = false) noexcept {
        EndpointIdSnapshot snap{};
        snap.isHeadphone = isHeadphone;
        if (id != nullptr) {
            std::size_t len = 0U;
            while (len < EndpointIdSnapshot::kMaxChars && id[len] != L'\0') {
                snap.chars[len] = id[len];
                ++len;
            }
            snap.length = static_cast<std::uint16_t>(len);
        }
        activeSeq_.beginWrite();
        activeSnapshot_.store(snap);
        activeSeq_.endWrite();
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
        const EndpointIdSnapshot snap = readActiveSnapshot();
        if (snap.length == 0U) { return S_OK; }
        const std::wstring_view activeView(snap.chars.data(), snap.length);
        const bool changed = (pwstrDefaultDeviceId == nullptr ||
                              activeView != std::wstring_view(pwstrDefaultDeviceId));
        if (changed) { triggerInvalidated(); }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR pwstrDeviceId,
                                                     const PROPERTYKEY key) override {
        if (key.pid == kPkeyAudioEngineDeviceFormat.pid &&
            ::IsEqualGUID(key.fmtid, kPkeyAudioEngineDeviceFormat.fmtid) != FALSE &&
            matchesActive(pwstrDeviceId)) {
            if (state_ != nullptr) { state_->signalFormatReprobe(); }
        }
        return S_OK;
    }

  private:
    ~EndpointWatcher() = default;

    EndpointIdSnapshot readActiveSnapshot() const noexcept {
        EndpointIdSnapshot out{};
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (activeSeq_.read([&] { out = activeSnapshot_.load(); })) { return out; }
        }
        return EndpointIdSnapshot{};
    }

    bool matchesActive(LPCWSTR deviceId) const noexcept {
        if (deviceId == nullptr) { return false; }
        const EndpointIdSnapshot snap = readActiveSnapshot();
        if (snap.length == 0U) { return false; }
        return std::wstring_view(snap.chars.data(), snap.length) == std::wstring_view(deviceId);
    }

    void triggerInvalidated() noexcept {
        if (state_ != nullptr) { state_->signalEndpointLost(); }
    }

    std::atomic<ULONG> refCount_{1UL};
    dish::thread::Seqlock activeSeq_;
    dish::thread::AtomicWords<EndpointIdSnapshot> activeSnapshot_;
    std::shared_ptr<WatcherState> state_;
};
#endif

} // namespace

bool ScreenAudioOutput::friendlyNameIndicatesHeadphone(std::wstring_view name) noexcept {
    if (name.empty()) { return false; }
    std::array<wchar_t, 256> lower{};
    const std::size_t n = std::min(name.size(), lower.size());
    for (std::size_t i = 0U; i < n; ++i) {
        lower[i] = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(name[i])));
    }
    const std::wstring_view folded(lower.data(), n);
    constexpr std::array<std::wstring_view, 8> kKeywords{
        L"headphone", L"headset",    L"earbud",   L"airpods",
        L"buds",      L"hands-free", L"bt audio", L"earphone",
    };
    for (const std::wstring_view kw : kKeywords) {
        if (folded.find(kw) != std::wstring_view::npos) { return true; }
    }
    return false;
}

dish::screen::MixFormatInfo
ScreenAudioOutput::classifyMixFormat(std::uint16_t formatTag, std::uint16_t bitsPerSample,
                                     std::uint32_t sampleRate, std::uint16_t channels,
                                     bool extensibleFloat, bool extensiblePcm) noexcept {
    dish::screen::MixFormatInfo info{};
    if (channels == 0U || sampleRate == 0U) { return info; }
    info.sampleRate = sampleRate;
    info.channels = channels;

    constexpr std::uint16_t kTagPcm = 0x0001U;
    constexpr std::uint16_t kTagIeeeFloat = 0x0003U;
    constexpr std::uint16_t kTagExtensible = 0xFFFEU;

    const bool isFloat =
        (formatTag == kTagIeeeFloat) || (formatTag == kTagExtensible && extensibleFloat);
    const bool isPcm = (formatTag == kTagPcm) || (formatTag == kTagExtensible && extensiblePcm);

    if (isFloat && bitsPerSample == 32U) {
        info.sampleFormat = dish::screen::MixSampleFormat::Float32;
    } else if (isPcm && bitsPerSample == 16U) {
        info.sampleFormat = dish::screen::MixSampleFormat::Int16;
    } else if (isPcm && bitsPerSample == 24U) {
        info.sampleFormat = dish::screen::MixSampleFormat::Int24;
    } else if (isPcm && bitsPerSample == 32U) {
        info.sampleFormat = dish::screen::MixSampleFormat::Int32;
    }
    return info;
}

struct ScreenAudioOutput::Impl {
#ifdef _WIN32
    HANDLE wakeEvent = nullptr;
    HANDLE audioEvent = nullptr;
    std::shared_ptr<WatcherState> watcherState;
    dish::thread::Seqlock nameSeq;
    dish::thread::AtomicWords<EndpointNameSnapshot> nameSnap;

    void setEndpointName(const EndpointNameSnapshot& snap) noexcept {
        nameSeq.beginWrite();
        nameSnap.store(snap);
        nameSeq.endWrite();
    }

    std::string readEndpointName() const {
        EndpointNameSnapshot snap{};
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (nameSeq.read([&] { snap = nameSnap.load(); })) {
                return std::string(snap.utf8.data(), snap.length);
            }
        }
        return {};
    }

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

std::string ScreenAudioOutput::activeEndpointFriendlyName() const {
#ifdef _WIN32
    return impl_ ? impl_->readEndpointName() : std::string{};
#else
    return {};
#endif
}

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
    std::array<wchar_t, EndpointIdSnapshot::kMaxChars + 1U> activeEndpointIdBuf{};
    std::size_t activeEndpointIdLen = 0U;
    std::size_t openFailures = 0U;

    const auto teardownStream = [&] {
        if (client != nullptr && streamStarted) { client->Stop(); }
        streamStarted = false;
        activeEndpointIsHeadphone = false;
        activeEndpointIdLen = 0U;
        activeEndpointIdBuf[0] = L'\0';
        renderClient.Reset();
        client.Reset();
        bufferFrameCount = 0U;
        enginePeriodFrames_.store(0U, std::memory_order_release);
        usedAudioClient3_.store(false, std::memory_order_release);
        activeEndpointChannels_.store(0U, std::memory_order_release);
        impl_->setEndpointName(EndpointNameSnapshot{});
        watcher->setActiveEndpointId(nullptr, false);
        feeder.reset();
    };

    const auto openStream = [&]() -> bool {
        teardownStream();
        watcherState->endpointLost.store(false, std::memory_order_release);
        watcherState->formatReprobeNeeded.store(false, std::memory_order_release);

        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
            device == nullptr) {
            return false;
        }

        const bool isHeadphone = isHeadphoneOrHeadsetEndpoint(device.Get());
        EndpointNameSnapshot nameSnap{};
        readDeviceFriendlyNameUtf8(device.Get(), nameSnap);
        impl_->setEndpointName(nameSnap);
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(device->GetId(&rawId)) && rawId != nullptr) {
            std::size_t len = 0U;
            while (len < EndpointIdSnapshot::kMaxChars && rawId[len] != L'\0') {
                activeEndpointIdBuf[len] = rawId[len];
                ++len;
            }
            activeEndpointIdBuf[len] = L'\0';
            activeEndpointIdLen = len;
            watcher->setActiveEndpointId(rawId, isHeadphone);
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
                const UINT32 safePeriod = clampWasapiSharedPeriod(minPeriod, fundamentalPeriod,
                                                                  maxPeriod, fmtInfo.sampleRate);
                const HRESULT init3Hr = client3->InitializeSharedAudioStream(
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK, safePeriod, mixFormat, nullptr);
                if (SUCCEEDED(init3Hr)) {
                    initialized = true;
                    usedClient3 = true;
                    chosenPeriod = safePeriod;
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
        activeEndpointChannels_.store(fmtInfo.channels, std::memory_order_release);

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

    const auto checkHeadphoneUnplugRace = [&](bool wasHeadphone, const wchar_t* priorId,
                                              std::size_t priorLen) -> bool {
        if (!wasHeadphone || priorLen == 0U) { return false; }
        bool priorStillActive = false;
        Microsoft::WRL::ComPtr<IMMDevice> priorDev;
        if (SUCCEEDED(enumerator->GetDevice(priorId, &priorDev)) && priorDev != nullptr) {
            DWORD dwState = 0UL;
            if (SUCCEEDED(priorDev->GetState(&dwState)) && dwState == DEVICE_STATE_ACTIVE) {
                priorStillActive = true;
            }
        }
        bool defaultChangedToOther = false;
        Microsoft::WRL::ComPtr<IMMDevice> curDefault;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &curDefault)) &&
            curDefault != nullptr) {
            LPWSTR curId = nullptr;
            if (SUCCEEDED(curDefault->GetId(&curId)) && curId != nullptr) {
                const bool sameId =
                    std::wstring_view(priorId, priorLen) == std::wstring_view(curId);
                if (!sameId && !isHeadphoneOrHeadsetEndpoint(curDefault.Get())) {
                    defaultChangedToOther = true;
                }
                ::CoTaskMemFree(curId);
            }
        } else {
            defaultChangedToOther = true;
        }
        return isHeadphoneUnplugRace(wasHeadphone, priorStillActive, defaultChangedToOther);
    };

    const auto handleEndpointInvalidated = [&](bool endpointSwitchedOrRemoved, bool wasHeadphone) {
        std::array<wchar_t, EndpointIdSnapshot::kMaxChars + 1U> priorIdCopy = activeEndpointIdBuf;
        const std::size_t priorLenCopy = activeEndpointIdLen;
        if (!endpointSwitchedOrRemoved &&
            checkHeadphoneUnplugRace(wasHeadphone, priorIdCopy.data(), priorLenCopy)) {
            endpointSwitchedOrRemoved = true;
        }
        teardownStream();
        buffer_.reprimeConsumer();
        openFailures = 0U;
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
                openFailures = 0U;
            }
            continue;
        }

        if (watcherState->formatReprobeNeeded.exchange(false, std::memory_order_acq_rel)) {
            // Non-destructive mix-format change (e.g. Windows Sound settings 2.0 <-> 5.1/7.1):
            // reopen cleanly without firing StopOnRemovableLoss (DESK-EDGE-10).
            if (streamStarted || wantPlay) {
                handleEndpointInvalidated(/*endpointSwitchedOrRemoved=*/false,
                                          /*wasHeadphone=*/false);
            } else {
                teardownStream();
                buffer_.reprimeConsumer();
                openFailures = 0U;
            }
            continue;
        }

        if (!wantPlay) {
            openFailures = 0U;
            if (streamStarted) {
                teardownStream();
                buffer_.reprimeConsumer();
            }
            ::WaitForSingleObject(impl_->wakeEvent, kAudioWaitTimeoutMs);
            continue;
        }

        if (!streamStarted) {
            if (openFailures == 0U) { systemStopFired_.store(false, std::memory_order_release); }
            if (!openStream()) {
                if (openFailures >= kReopenBackoffMs.size()) {
                    openFailures = 0U;
                    buffer_.reprimeConsumer();
                    notifySystemStopped(StopCause::OpenFailed);
                } else {
                    const auto delayMs = static_cast<DWORD>(kReopenBackoffMs[openFailures]);
                    ++openFailures;
                    ::WaitForSingleObject(impl_->wakeEvent, delayMs);
                }
                continue;
            }
            openFailures = 0U;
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
    // `watcherState->detach()` runs in `stop()` after `thread_.join()` so
    // ThreadRole::MediaAudio never touches a TrackedMutex even during teardown.
    watcher.Reset();
    enumerator.Reset();
    if (comOwned) { ::CoUninitialize(); }
#else
    static_cast<void>(buffer_);
#endif
}

} // namespace dish::source::screen
