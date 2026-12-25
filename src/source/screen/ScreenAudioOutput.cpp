// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenAudioOutput.h"

#include "core/screen/ScreenWire.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <audioclient.h>
#include <mmdeviceapi.h>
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

constexpr REFERENCE_TIME kFallbackBufferDuration100ns = 100'000LL; // 10 ms
constexpr DWORD kAudioWaitTimeoutMs = 50UL;
constexpr std::uint32_t kScratchFrames = 2048U;
constexpr float kInt16Scale = 1.0F / 32768.0F;

enum class MixSampleFormat : std::uint8_t {
    Float32,
    Int16,
    Unsupported,
};

struct MixFormatInfo {
    MixSampleFormat sampleFormat = MixSampleFormat::Unsupported;
    std::uint32_t sampleRate = 0U;
    std::uint32_t channels = 0U;
};

MixFormatInfo inspectMixFormat(const WAVEFORMATEX* fmt) noexcept {
    MixFormatInfo info{};
    if (fmt == nullptr || fmt->nChannels == 0U || fmt->nSamplesPerSec == 0U) { return info; }
    info.sampleRate = fmt->nSamplesPerSec;
    info.channels = fmt->nChannels;

    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32U) {
        info.sampleFormat = MixSampleFormat::Float32;
        return info;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_PCM && fmt->wBitsPerSample == 16U) {
        info.sampleFormat = MixSampleFormat::Int16;
        return info;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        fmt->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        if (::IsEqualGUID(ext->SubFormat, kSubformatIeeeFloat) != FALSE &&
            fmt->wBitsPerSample == 32U) {
            info.sampleFormat = MixSampleFormat::Float32;
        } else if (::IsEqualGUID(ext->SubFormat, kSubformatPcm) != FALSE &&
                   fmt->wBitsPerSample == 16U) {
            info.sampleFormat = MixSampleFormat::Int16;
        }
    }
    return info;
}

class EndpointWatcher final : public IMMNotificationClient {
  public:
    using InvalidateFn = std::function<void()>;

    explicit EndpointWatcher(InvalidateFn onInvalidated)
        : onInvalidated_(std::move(onInvalidated)) {}

    void setActiveEndpointId(const wchar_t* id) {
        const std::lock_guard<std::mutex> lock(mtx_);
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
            const std::lock_guard<std::mutex> lock(mtx_);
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
        const std::lock_guard<std::mutex> lock(mtx_);
        return !activeId_.empty() && activeId_ == deviceId;
    }

    void triggerInvalidated() {
        if (onInvalidated_) { onInvalidated_(); }
    }

    std::atomic<ULONG> refCount_{1UL};
    mutable std::mutex mtx_;
    std::wstring activeId_;
    InvalidateFn onInvalidated_;
};

// Zero-allocation converter/resampler from 48 kHz stereo int16 PCM into the
// WASAPI shared-mode render buffer.
class RenderFeeder {
  public:
    void configure(const MixFormatInfo& info) noexcept {
        info_ = info;
        phase_ = 0.0;
        prevL_ = 0.0F;
        prevR_ = 0.0F;
        havePrev_ = false;
    }

    void reset() noexcept {
        phase_ = 0.0;
        prevL_ = 0.0F;
        prevR_ = 0.0F;
        havePrev_ = false;
    }

    void fill(dish::screen::PlaybackBuffer& buffer, BYTE* dst, std::uint32_t outFrames) noexcept {
        if (dst == nullptr || outFrames == 0U || info_.channels == 0U) { return; }

        if (info_.sampleRate == dish::screen::kSoundRateHz) {
            fillDirect(buffer, dst, outFrames);
            return;
        }
        fillResampled(buffer, dst, outFrames);
    }

  private:
    void writeSample(BYTE* dst, std::uint32_t frameIdx, float left, float right) const noexcept {
        const std::uint32_t ch = info_.channels;
        if (info_.sampleFormat == MixSampleFormat::Float32) {
            auto* out = reinterpret_cast<float*>(dst) + (static_cast<std::size_t>(frameIdx) * ch);
            if (ch == 1U) {
                out[0] = 0.5F * (left + right);
            } else {
                out[0] = left;
                out[1] = right;
                for (std::uint32_t c = 2U; c < ch; ++c) { out[c] = 0.0F; }
            }
            return;
        }
        if (info_.sampleFormat == MixSampleFormat::Int16) {
            auto* out =
                reinterpret_cast<std::int16_t*>(dst) + (static_cast<std::size_t>(frameIdx) * ch);
            const auto toI16 = [](float v) noexcept -> std::int16_t {
                const float clamped = std::clamp(v * 32767.0F, -32768.0F, 32767.0F);
                return static_cast<std::int16_t>(clamped);
            };
            if (ch == 1U) {
                out[0] = toI16(0.5F * (left + right));
            } else {
                out[0] = toI16(left);
                out[1] = toI16(right);
                for (std::uint32_t c = 2U; c < ch; ++c) { out[c] = 0; }
            }
        }
    }

    void fillDirect(dish::screen::PlaybackBuffer& buffer, BYTE* dst,
                    std::uint32_t outFrames) noexcept {
        std::uint32_t offset = 0U;
        while (offset < outFrames) {
            const std::uint32_t chunk = std::min(outFrames - offset, kScratchFrames);
            const std::uint32_t got = buffer.take(scratch_.data(), chunk);
            for (std::uint32_t i = 0U; i < got; ++i) {
                const float l =
                    static_cast<float>(scratch_[static_cast<std::size_t>(i) * 2U]) * kInt16Scale;
                const float r =
                    static_cast<float>(scratch_[(static_cast<std::size_t>(i) * 2U) + 1U]) *
                    kInt16Scale;
                writeSample(dst, offset + i, l, r);
            }
            for (std::uint32_t i = got; i < chunk; ++i) {
                writeSample(dst, offset + i, 0.0F, 0.0F);
            }
            offset += chunk;
        }
    }

    void fillResampled(dish::screen::PlaybackBuffer& buffer, BYTE* dst,
                       std::uint32_t outFrames) noexcept {
        const double step =
            static_cast<double>(dish::screen::kSoundRateHz) / static_cast<double>(info_.sampleRate);
        for (std::uint32_t i = 0U; i < outFrames; ++i) {
            while (!havePrev_ || phase_ >= 1.0) {
                std::array<std::int16_t, 2> one{};
                const std::uint32_t got = buffer.take(one.data(), 1U);
                const float nextL = got == 1U ? (static_cast<float>(one[0]) * kInt16Scale) : 0.0F;
                const float nextR = got == 1U ? (static_cast<float>(one[1]) * kInt16Scale) : 0.0F;
                if (!havePrev_) {
                    prevL_ = nextL;
                    prevR_ = nextR;
                    currL_ = nextL;
                    currR_ = nextR;
                    havePrev_ = true;
                } else {
                    prevL_ = currL_;
                    prevR_ = currR_;
                    currL_ = nextL;
                    currR_ = nextR;
                    phase_ -= 1.0;
                }
            }
            const auto frac = static_cast<float>(phase_);
            const float l = prevL_ + ((currL_ - prevL_) * frac);
            const float r = prevR_ + ((currR_ - prevR_) * frac);
            writeSample(dst, i, l, r);
            phase_ += step;
        }
    }

    MixFormatInfo info_{};
    std::array<std::int16_t,
               static_cast<std::size_t>(kScratchFrames) * dish::screen::kSoundChannels>
        scratch_{};
    double phase_ = 0.0;
    float prevL_ = 0.0F;
    float prevR_ = 0.0F;
    float currL_ = 0.0F;
    float currR_ = 0.0F;
    bool havePrev_ = false;
};
#endif

} // namespace

struct ScreenAudioOutput::Impl {
#ifdef _WIN32
    HANDLE wakeEvent = nullptr;
    HANDLE audioEvent = nullptr;
    std::atomic<bool> endpointLost{false};

    ~Impl() {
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
                                     SystemStoppedCallback onSystemStopped)
    : buffer_(buffer), onSystemStopped_(std::move(onSystemStopped)),
      impl_(std::make_unique<Impl>()) {}

ScreenAudioOutput::~ScreenAudioOutput() { stop(); }

bool ScreenAudioOutput::start() {
#ifdef _WIN32
    if (thread_.joinable()) { return true; }
    impl_->wakeEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    impl_->audioEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (impl_->wakeEvent == nullptr || impl_->audioEvent == nullptr) { return false; }
    stopping_.store(false, std::memory_order_release);
    systemStopFired_.store(false, std::memory_order_release);
    impl_->endpointLost.store(false, std::memory_order_release);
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
    playing_.store(false, std::memory_order_release);
}

void ScreenAudioOutput::setPlaying(bool playing) noexcept {
    playing_.store(playing, std::memory_order_release);
#ifdef _WIN32
    if (impl_ && impl_->wakeEvent != nullptr) { ::SetEvent(impl_->wakeEvent); }
#endif
}

void ScreenAudioOutput::notifySystemStopped() noexcept {
    if (systemStopFired_.exchange(true, std::memory_order_acq_rel)) { return; }
    playing_.store(false, std::memory_order_release);
    if (onSystemStopped_) {
        try {
            onSystemStopped_();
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
    HRESULT hr = ::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || enumerator == nullptr) {
        if (comOwned) { ::CoUninitialize(); }
        return;
    }

    auto* rawWatcher = new (std::nothrow) EndpointWatcher([this] {
        impl_->endpointLost.store(true, std::memory_order_release);
        if (impl_->wakeEvent != nullptr) { ::SetEvent(impl_->wakeEvent); }
    });
    if (rawWatcher == nullptr) {
        if (comOwned) { ::CoUninitialize(); }
        return;
    }
    Microsoft::WRL::ComPtr<EndpointWatcher> watcher;
    watcher.Attach(rawWatcher);
    const bool watcherRegistered =
        SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(watcher.Get()));

    RenderFeeder feeder;
    Microsoft::WRL::ComPtr<IAudioClient> client;
    Microsoft::WRL::ComPtr<IAudioRenderClient> renderClient;
    UINT32 bufferFrameCount = 0U;
    bool streamStarted = false;

    const auto teardownStream = [&] {
        if (client != nullptr && streamStarted) { client->Stop(); }
        streamStarted = false;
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
        impl_->endpointLost.store(false, std::memory_order_release);

        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
            device == nullptr) {
            return false;
        }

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

        const MixFormatInfo fmtInfo = inspectMixFormat(mixFormat);
        if (fmtInfo.sampleFormat == MixSampleFormat::Unsupported) {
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
        streamStarted = true;
        return true;
    };

    const std::array<HANDLE, 2> waitHandles{impl_->wakeEvent, impl_->audioEvent};
    while (!stopping_.load(std::memory_order_seq_cst)) {
        const bool wantPlay = playing_.load(std::memory_order_acquire);

        if (impl_->endpointLost.exchange(false, std::memory_order_acq_rel)) {
            const bool wasActive = streamStarted;
            teardownStream();
            if (wasActive || wantPlay) { notifySystemStopped(); }
            continue;
        }

        if (!wantPlay) {
            if (streamStarted) {
                teardownStream();
                buffer_.reset();
            }
            ::WaitForSingleObject(impl_->wakeEvent, kAudioWaitTimeoutMs);
            continue;
        }

        if (!streamStarted) {
            systemStopFired_.store(false, std::memory_order_release);
            if (!openStream()) {
                ::WaitForSingleObject(impl_->wakeEvent, kAudioWaitTimeoutMs);
                continue;
            }
        }

        const DWORD waitRc = ::WaitForMultipleObjects(
            static_cast<DWORD>(waitHandles.size()), waitHandles.data(), FALSE, kAudioWaitTimeoutMs);
        if (stopping_.load(std::memory_order_seq_cst)) { break; }
        if (waitRc == WAIT_OBJECT_0) { continue; }
        if (waitRc != (WAIT_OBJECT_0 + 1UL)) { continue; }

        UINT32 padding = 0U;
        const HRESULT padHr = client->GetCurrentPadding(&padding);
        if (padHr == AUDCLNT_E_DEVICE_INVALIDATED) {
            teardownStream();
            notifySystemStopped();
            continue;
        }
        if (FAILED(padHr) || padding >= bufferFrameCount) { continue; }

        const UINT32 available = bufferFrameCount - padding;
        BYTE* dst = nullptr;
        const HRESULT bufHr = renderClient->GetBuffer(available, &dst);
        if (bufHr == AUDCLNT_E_DEVICE_INVALIDATED) {
            teardownStream();
            notifySystemStopped();
            continue;
        }
        if (FAILED(bufHr) || dst == nullptr) { continue; }

        feeder.fill(buffer_, dst, available);
        const HRESULT relHr = renderClient->ReleaseBuffer(available, 0UL);
        if (relHr == AUDCLNT_E_DEVICE_INVALIDATED) {
            teardownStream();
            notifySystemStopped();
        }
    }

    teardownStream();
    if (watcherRegistered) { enumerator->UnregisterEndpointNotificationCallback(watcher.Get()); }
    watcher.Reset();
    enumerator.Reset();
    if (comOwned) { ::CoUninitialize(); }
#endif
}

} // namespace dish::source::screen
