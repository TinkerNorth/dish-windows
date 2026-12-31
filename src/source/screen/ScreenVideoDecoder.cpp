// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenVideoDecoder.h"

#include "core/screen/DecoderLoad.h"
#include "core/screen/HdrColorMath.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <codecapi.h>
#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <strmif.h>
#include <wrl/client.h>
#endif

namespace dish::source::screen {

namespace {

#ifdef _WIN32
Q_LOGGING_CATEGORY(lcScreenDecoder, "dish.screen.decoder")
#endif

constexpr std::uint64_t kUsPerMs = 1000ULL;
constexpr std::uint64_t kFirstPauseUs = 50'000ULL;
constexpr std::uint64_t kLongestPauseUs = 2'000'000ULL;
constexpr std::uint64_t kShortRunUs = 2'000'000ULL;
constexpr std::uint32_t kMostShortRuns = 3U;
constexpr std::uint32_t kLongSleepMs = 1000U;

enum class CodecKind : std::uint8_t {
    Unknown,
    H264,
    Hevc,
    Av1,
};

constexpr int kHwMaxWidth = 7680;
constexpr int kHwMaxHeight = 4320;
constexpr int kHwMaxFps = 240;
constexpr int kSwMaxWidth = 1920;
constexpr int kSwMaxHeight = 1080;
constexpr int kSwMaxFps = 60;

#ifdef _WIN32

CodecKind codecKindFromName(const std::string& codec) noexcept {
    if (codec == "av1") { return CodecKind::Av1; }
    if (codec == "hevc") { return CodecKind::Hevc; }
    if (codec == "h264") { return CodecKind::H264; }
    return CodecKind::Unknown;
}

VideoDecoderBackend backendForStep(std::uint32_t step) noexcept {
    if (step == 0U) { return VideoDecoderBackend::MediaFoundationD3D11; }
    return VideoDecoderBackend::MediaFoundationSoftware;
}
constexpr std::size_t kSharedRingSlots = 4U;
constexpr std::size_t kInputSamplePoolSlots = 4U;
constexpr std::size_t kCpuFramePoolSlots = 3U;
constexpr DWORD kDefaultInputBufferBytes = 256UL * 1024UL;
constexpr std::uint32_t kDefaultInitWidth = 1920U;
constexpr std::uint32_t kDefaultInitHeight = 1080U;
constexpr std::uint32_t kDefaultInitFps = 60U;
constexpr std::size_t kNoSlot = std::numeric_limits<std::size_t>::max();

std::atomic<std::uint64_t> g_nextSurfaceId{1ULL};
std::atomic<std::uint64_t> g_nextRingGeneration{1ULL};

// Media Foundation, CODECAPI, and DXVA GUIDs defined inline so zero static
// mfuuid.lib or dxguid.lib link dependency is required across MSVC and Clang.
constexpr GUID kMfMediaTypeVideo = {
    0x73646976UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
constexpr GUID kMfVideoFormatH264 = {
    0x34363248UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
constexpr GUID kMfVideoFormatHevc = {
    0x43564548UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
constexpr GUID kMfVideoFormatAv1 = {
    0x31305641UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
constexpr GUID kMfVideoFormatNv12 = {
    0x3231564eUL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};
constexpr GUID kMfVideoFormatP010 = {
    0x30313050UL, 0x0000U, 0x0010U, {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U}};

constexpr GUID kMftCategoryVideoDecoder = {
    0xd6c02d4bUL, 0x6833U, 0x45b4U, {0x97U, 0x1aU, 0x05U, 0xa4U, 0xb0U, 0x4bU, 0xabU, 0x91U}};
constexpr GUID kClsidMsH264DecoderMft = {
    0x62ce7e72UL, 0x4c71U, 0x4d20U, {0xb1U, 0x5dU, 0x45U, 0x28U, 0x31U, 0xa8U, 0x7dU, 0x9dU}};

constexpr GUID kMfMtMajorType = {
    0x48eba18eUL, 0xf8c9U, 0x4687U, {0xbfU, 0x11U, 0x0aU, 0x74U, 0xc9U, 0xf9U, 0x6aU, 0x8fU}};
constexpr GUID kMfMtSubtype = {
    0xf7e34c9aUL, 0x42e8U, 0x4714U, {0xb7U, 0x4bU, 0xcbU, 0x29U, 0xd7U, 0x2cU, 0x35U, 0xe5U}};
constexpr GUID kMfMtFrameSize = {
    0x1652c33dUL, 0xd6b2U, 0x4012U, {0xb8U, 0x34U, 0x72U, 0x03U, 0x08U, 0x49U, 0xa3U, 0x7dU}};
constexpr GUID kMfMtFrameRate = {
    0xc459a2e8UL, 0x3d2cU, 0x4e44U, {0xb1U, 0x32U, 0xfeU, 0xe5U, 0x15U, 0x6cU, 0x7bU, 0xb0U}};
constexpr GUID kMfMtInterlaceMode = {
    0xe2724bb8UL, 0xe676U, 0x4806U, {0xb4U, 0xb2U, 0xa8U, 0xd6U, 0xefU, 0xb4U, 0x4cU, 0xcdU}};
constexpr GUID kMfMtDefaultStride = {
    0x644b4e48UL, 0x1e02U, 0x4516U, {0xb0U, 0xebU, 0xc0U, 0x1cU, 0xa9U, 0xd4U, 0x9aU, 0xc6U}};
constexpr GUID kMfMtMinimumDisplayAperture = {
    0xd7388766UL, 0x18feU, 0x48c6U, {0xa1U, 0x77U, 0xeeU, 0x89U, 0x48U, 0x67U, 0xc8U, 0xc4U}};
constexpr GUID kMfMtGeometricAperture = {
    0x66758743UL, 0x7e5fU, 0x400dU, {0x98U, 0x0aU, 0xaaU, 0x85U, 0x96U, 0xc8U, 0x56U, 0x96U}};
constexpr GUID kMfMtVideoPrimaries = {
    0xdbfbe4d7UL, 0x0740U, 0x4ee0U, {0x81U, 0x92U, 0x85U, 0x0aU, 0xb0U, 0xe2U, 0x19U, 0x35U}};
constexpr GUID kMfMtTransferFunction = {
    0x5fb0fce9UL, 0xbe5cU, 0x4935U, {0xa8U, 0x11U, 0xecU, 0x83U, 0x8fU, 0x8eU, 0xedU, 0x93U}};
constexpr GUID kMfMtVideoNominalRange = {
    0xc21b8ee5UL, 0xb956U, 0x4071U, {0x8dU, 0xafU, 0x32U, 0x5eU, 0xdfU, 0x5cU, 0xabU, 0x11U}};
constexpr UINT32 kMfVideoPrimariesBt2020 = 9U;
constexpr UINT32 kMfVideoTransFunc2084 = 15U;
constexpr UINT32 kMfNominalRangeFull = 1U;
constexpr std::uint32_t kMaxTdrRecoveries = 2U;

constexpr GUID kMfSaD3D11Aware = {
    0x206b4fc8UL, 0xfcf9U, 0x4c51U, {0xafU, 0xe3U, 0x97U, 0x64U, 0x36U, 0x9eU, 0x33U, 0xa0U}};
constexpr GUID kMfTransformAsync = {
    0xf81a699aUL, 0x649aU, 0x497dU, {0x8cU, 0x73U, 0x29U, 0xf8U, 0xfeU, 0xd6U, 0xadU, 0x7aU}};
constexpr GUID kMfTransformAsyncUnlock = {
    0xe5666d6bUL, 0x3422U, 0x4eb6U, {0xa4U, 0x21U, 0xdaU, 0x7dU, 0xb1U, 0xf8U, 0xe2U, 0x07U}};
constexpr GUID kCodecApiAvLowLatencyMode = {
    0x9c27891aUL, 0xed7aU, 0x40e1U, {0x88U, 0xe8U, 0xb2U, 0x27U, 0x27U, 0xa0U, 0x24U, 0xeeU}};
constexpr GUID kCodecApiAvDecVideoAccelH264 = {
    0xf7db8a2fUL, 0x4f48U, 0x4ee8U, {0xaeU, 0x31U, 0x8bU, 0x6eU, 0xbeU, 0x55U, 0x8aU, 0xe2U}};
constexpr GUID kMfSampleExtensionCleanPoint = {
    0x9cdf01d8UL, 0xa0f0U, 0x43baU, {0xb0U, 0x77U, 0xeaU, 0xa0U, 0x6cU, 0xbdU, 0x72U, 0x8aU}};

constexpr GUID kProfileH264VldNoFgt = {
    0x1b81be68UL, 0xa0c7U, 0x11d3U, {0xb9U, 0x84U, 0x00U, 0xc0U, 0x4fU, 0x2eU, 0x73U, 0xc5U}};
constexpr GUID kProfileHevcVldMain = {
    0x5b11d51bUL, 0x2f4cU, 0x4452U, {0xbcU, 0xc3U, 0x09U, 0xf2U, 0xa1U, 0x16U, 0x0cU, 0xc0U}};
constexpr GUID kProfileHevcVldMain10 = {
    0x107af0e0UL, 0xef1aU, 0x4d19U, {0xabU, 0xa8U, 0x67U, 0xa1U, 0x63U, 0x07U, 0x3dU, 0x13U}};
constexpr GUID kProfileAv1VldProfile0 = {
    0xb8be4ccbUL, 0xcf53U, 0x46baU, {0x8dU, 0x59U, 0xd6U, 0xb8U, 0xa6U, 0xdaU, 0x5dU, 0x2aU}};
constexpr GUID kProfileAv1VldProfile1 = {
    0x6936ff0fUL, 0x45b1U, 0x4163U, {0x9cU, 0xc1U, 0x64U, 0x6eU, 0xf6U, 0x94U, 0x61U, 0x08U}};

using MfStartupFn = HRESULT(WINAPI*)(ULONG version, DWORD flags);
using MfShutdownFn = HRESULT(WINAPI*)();
using MftEnumExFn = HRESULT(WINAPI*)(GUID guidCategory, UINT32 flags,
                                     const MFT_REGISTER_TYPE_INFO* pInputType,
                                     const MFT_REGISTER_TYPE_INFO* pOutputType,
                                     IMFActivate*** pppMFTActivate, UINT32* pnumMFTActivate);
using MfCreateMediaTypeFn = HRESULT(WINAPI*)(IMFMediaType** ppMFType);
using MfCreateSampleFn = HRESULT(WINAPI*)(IMFSample** ppIMFSample);
using MfCreateMemoryBufferFn = HRESULT(WINAPI*)(DWORD cbMaxLength, IMFMediaBuffer** ppBuffer);
using MfCreateDxgiDeviceManagerFn = HRESULT(WINAPI*)(UINT* resetToken,
                                                     IMFDXGIDeviceManager** ppDeviceManager);
using D3D11CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter* pAdapter, D3D_DRIVER_TYPE driverType,
                                             HMODULE software, UINT flags,
                                             const D3D_FEATURE_LEVEL* pFeatureLevels,
                                             UINT featureLevels, UINT sdkVersion,
                                             ID3D11Device** ppDevice,
                                             D3D_FEATURE_LEVEL* pFeatureLevel,
                                             ID3D11DeviceContext** ppImmediateContext);
using CreateDxgiFactory1Fn = HRESULT(WINAPI*)(REFIID riid, void** ppFactory);

template <typename Fn> Fn loadProc(HMODULE module, const char* symbol) noexcept {
    if (module == nullptr || symbol == nullptr) { return nullptr; }
    const FARPROC raw = ::GetProcAddress(module, symbol);
    if (raw == nullptr) { return nullptr; }
    static_assert(sizeof(Fn) == sizeof(FARPROC),
                  "Win32 function pointer and FARPROC must be the same width to copy between them");
    Fn fn = nullptr;
    std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
    return fn;
}

// Process-lifetime dynamically loaded entry points for mfplat.dll, d3d11.dll,
// and dxgi.dll. Loaded strictly from System32 so Windows N (missing Media
// Feature Pack) launches cleanly and dish_core needs no static DXGI/D3D11 link.
struct MfRuntime {
    HMODULE mfplatModule = nullptr;
    HMODULE d3d11Module = nullptr;
    HMODULE dxgiModule = nullptr;
    MfStartupFn mfStartup = nullptr;
    MfShutdownFn mfShutdown = nullptr;
    MftEnumExFn mftEnumEx = nullptr;
    MfCreateMediaTypeFn mfCreateMediaType = nullptr;
    MfCreateSampleFn mfCreateSample = nullptr;
    MfCreateMemoryBufferFn mfCreateMemoryBuffer = nullptr;
    MfCreateDxgiDeviceManagerFn mfCreateDxgiDeviceManager = nullptr;
    D3D11CreateDeviceFn d3d11CreateDevice = nullptr;
    CreateDxgiFactory1Fn createDxgiFactory1 = nullptr;

    MfRuntime() noexcept {
        mfplatModule = ::LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (mfplatModule != nullptr) {
            mfStartup = loadProc<MfStartupFn>(mfplatModule, "MFStartup");
            mfShutdown = loadProc<MfShutdownFn>(mfplatModule, "MFShutdown");
            mftEnumEx = loadProc<MftEnumExFn>(mfplatModule, "MFTEnumEx");
            mfCreateMediaType = loadProc<MfCreateMediaTypeFn>(mfplatModule, "MFCreateMediaType");
            mfCreateSample = loadProc<MfCreateSampleFn>(mfplatModule, "MFCreateSample");
            mfCreateMemoryBuffer =
                loadProc<MfCreateMemoryBufferFn>(mfplatModule, "MFCreateMemoryBuffer");
            mfCreateDxgiDeviceManager =
                loadProc<MfCreateDxgiDeviceManagerFn>(mfplatModule, "MFCreateDXGIDeviceManager");
        }
        d3d11Module = ::LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (d3d11Module != nullptr) {
            d3d11CreateDevice = loadProc<D3D11CreateDeviceFn>(d3d11Module, "D3D11CreateDevice");
        }
        dxgiModule = ::LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dxgiModule != nullptr) {
            createDxgiFactory1 = loadProc<CreateDxgiFactory1Fn>(dxgiModule, "CreateDXGIFactory1");
        }
    }

    bool mfAvailable() const noexcept {
        return mfStartup != nullptr && mfShutdown != nullptr && mftEnumEx != nullptr &&
               mfCreateMediaType != nullptr && mfCreateSample != nullptr &&
               mfCreateMemoryBuffer != nullptr;
    }

    bool d3d11Available() const noexcept {
        return mfAvailable() && mfCreateDxgiDeviceManager != nullptr &&
               d3d11CreateDevice != nullptr;
    }
};

const MfRuntime& mfRuntime() noexcept {
    static const MfRuntime kRuntime;
    return kRuntime;
}

class ScopedComMf {
  public:
    ScopedComMf() noexcept {
        const MfRuntime& rt = mfRuntime();
        if (!rt.mfAvailable()) { return; }
        const HRESULT coHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        comOwned_ = SUCCEEDED(coHr);
        if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) { return; }
        if (SUCCEEDED(rt.mfStartup(MF_VERSION, MFSTARTUP_LITE))) {
            mfStarted_ = true;
        } else if (comOwned_) {
            ::CoUninitialize();
            comOwned_ = false;
        }
    }

    ~ScopedComMf() {
        if (mfStarted_) {
            mfRuntime().mfShutdown();
            mfStarted_ = false;
        }
        if (comOwned_) {
            ::CoUninitialize();
            comOwned_ = false;
        }
    }

    ScopedComMf(const ScopedComMf&) = delete;
    ScopedComMf& operator=(const ScopedComMf&) = delete;

    bool ok() const noexcept { return mfStarted_; }

  private:
    bool comOwned_ = false;
    bool mfStarted_ = false;
};

constexpr UINT64 packMfSize(std::uint32_t high, std::uint32_t low) noexcept {
    return (static_cast<UINT64>(high) << 32U) | static_cast<UINT64>(low);
}

void unpackMfSize(UINT64 packed, std::uint32_t& highOut, std::uint32_t& lowOut) noexcept {
    highOut = static_cast<std::uint32_t>((packed >> 32U) & 0xFFFFFFFFULL);
    lowOut = static_cast<std::uint32_t>(packed & 0xFFFFFFFFULL);
}

const GUID& subtypeForCodec(CodecKind codec) noexcept {
    if (codec == CodecKind::Av1) { return kMfVideoFormatAv1; }
    return codec == CodecKind::Hevc ? kMfVideoFormatHevc : kMfVideoFormatH264;
}

bool d3d11DeviceSupportsCodec(ID3D11Device* device, CodecKind codec) noexcept {
    if (device == nullptr || codec == CodecKind::Unknown) { return false; }
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&videoDevice))) || videoDevice == nullptr) {
        return false;
    }

    const UINT count = videoDevice->GetVideoDecoderProfileCount();
    for (UINT i = 0U; i < count; ++i) {
        GUID profile{};
        if (FAILED(videoDevice->GetVideoDecoderProfile(i, &profile))) { continue; }
        if (codec == CodecKind::H264 && ::IsEqualGUID(profile, kProfileH264VldNoFgt) != FALSE) {
            return true;
        }
        if (codec == CodecKind::Hevc && (::IsEqualGUID(profile, kProfileHevcVldMain) != FALSE ||
                                         ::IsEqualGUID(profile, kProfileHevcVldMain10) != FALSE)) {
            return true;
        }
        if (codec == CodecKind::Av1 && (::IsEqualGUID(profile, kProfileAv1VldProfile0) != FALSE ||
                                        ::IsEqualGUID(profile, kProfileAv1VldProfile1) != FALSE)) {
            return true;
        }
    }
    return false;
}

bool d3d11DeviceSupportsAv1Main10(ID3D11Device* device) noexcept {
    if (device == nullptr) { return false; }
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&videoDevice))) || videoDevice == nullptr) {
        return false;
    }
    bool hasProfile0 = false;
    const UINT count = videoDevice->GetVideoDecoderProfileCount();
    for (UINT i = 0U; i < count; ++i) {
        GUID profile{};
        if (FAILED(videoDevice->GetVideoDecoderProfile(i, &profile))) { continue; }
        if (::IsEqualGUID(profile, kProfileAv1VldProfile0) != FALSE) {
            hasProfile0 = true;
            break;
        }
    }
    if (!hasProfile0) { return false; }
    BOOL decoderP010 = FALSE;
    if (FAILED(videoDevice->CheckVideoDecoderFormat(&kProfileAv1VldProfile0, DXGI_FORMAT_P010,
                                                    &decoderP010)) ||
        decoderP010 == FALSE) {
        return false;
    }
    UINT formatSupport = 0U;
    constexpr UINT kRequiredSupport = static_cast<UINT>(D3D11_FORMAT_SUPPORT_TEXTURE2D) |
                                      static_cast<UINT>(D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);
    return SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_P010, &formatSupport)) &&
           (formatSupport & kRequiredSupport) == kRequiredSupport;
}

bool d3d11DeviceSupportsHevcMain10(ID3D11Device* device) noexcept {
    if (device == nullptr) { return false; }
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&videoDevice))) || videoDevice == nullptr) {
        return false;
    }

    bool hasMain10Profile = false;
    const UINT count = videoDevice->GetVideoDecoderProfileCount();
    for (UINT i = 0U; i < count; ++i) {
        GUID profile{};
        if (FAILED(videoDevice->GetVideoDecoderProfile(i, &profile))) { continue; }
        if (::IsEqualGUID(profile, kProfileHevcVldMain10) != FALSE) {
            hasMain10Profile = true;
            break;
        }
    }
    if (!hasMain10Profile) { return false; }

    BOOL decoderP010 = FALSE;
    if (FAILED(videoDevice->CheckVideoDecoderFormat(&kProfileHevcVldMain10, DXGI_FORMAT_P010,
                                                    &decoderP010)) ||
        decoderP010 == FALSE) {
        return false;
    }

    UINT formatSupport = 0U;
    constexpr UINT kRequiredSupport = static_cast<UINT>(D3D11_FORMAT_SUPPORT_TEXTURE2D) |
                                      static_cast<UINT>(D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);
    const bool textureP010 =
        SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_P010, &formatSupport)) &&
        (formatSupport & kRequiredSupport) == kRequiredSupport;
    return dish::screen::shouldAdvertiseHdr10(true, hasMain10Profile, textureP010);
}

bool createVideoD3D11Device(Microsoft::WRL::ComPtr<ID3D11Device>& deviceOut,
                            Microsoft::WRL::ComPtr<ID3D11DeviceContext>& contextOut,
                            Microsoft::WRL::ComPtr<IMFDXGIDeviceManager>& managerOut) noexcept {
    const MfRuntime& rt = mfRuntime();
    if (!rt.d3d11Available()) { return false; }

    constexpr std::array<D3D_FEATURE_LEVEL, 4> kFeatureLevels{{
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    }};
    D3D_FEATURE_LEVEL chosenLevel = D3D_FEATURE_LEVEL_11_0;
    const UINT createFlags = static_cast<UINT>(D3D11_CREATE_DEVICE_VIDEO_SUPPORT);
    const HRESULT hr = rt.d3d11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags, kFeatureLevels.data(),
        static_cast<UINT>(kFeatureLevels.size()), static_cast<UINT>(D3D11_SDK_VERSION), &deviceOut,
        &chosenLevel, &contextOut);
    if (FAILED(hr) || deviceOut == nullptr || contextOut == nullptr) {
        deviceOut.Reset();
        contextOut.Reset();
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(contextOut.As(&multithread)) && multithread != nullptr) {
        multithread->SetMultithreadProtected(TRUE);
    }

    UINT resetToken = 0U;
    if (FAILED(rt.mfCreateDxgiDeviceManager(&resetToken, &managerOut)) || managerOut == nullptr) {
        deviceOut.Reset();
        contextOut.Reset();
        return false;
    }
    if (FAILED(managerOut->ResetDevice(deviceOut.Get(), resetToken))) {
        managerOut.Reset();
        deviceOut.Reset();
        contextOut.Reset();
        return false;
    }
    return true;
}

void shutdownMft(Microsoft::WRL::ComPtr<IMFTransform>& mft,
                 Microsoft::WRL::ComPtr<IMFActivate>& activate) noexcept {
    if (mft != nullptr) {
        mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0U);
        mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0U);
        mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0U);
        Microsoft::WRL::ComPtr<IMFShutdown> shutdown;
        if (SUCCEEDED(mft.As(&shutdown)) && shutdown != nullptr) { shutdown->Shutdown(); }
        mft.Reset();
    }
    if (activate != nullptr) {
        activate->ShutdownObject();
        activate.Reset();
    }
}

void applyLowLatencyHints(IMFTransform* mft, IMFAttributes* attrs, CodecKind codec,
                          bool hardware) noexcept {
    if (attrs != nullptr) {
        attrs->SetUINT32(kCodecApiAvLowLatencyMode, 1U);
        if (hardware && codec == CodecKind::H264) {
            attrs->SetUINT32(kCodecApiAvDecVideoAccelH264, 1U);
        }
    }
    if (mft != nullptr) {
        Microsoft::WRL::ComPtr<ICodecAPI> codecApi;
        if (SUCCEEDED(mft->QueryInterface(IID_PPV_ARGS(&codecApi))) && codecApi != nullptr) {
            VARIANT lowLatency{};
            lowLatency.vt = VT_BOOL;
            lowLatency.boolVal = VARIANT_TRUE;
            codecApi->SetValue(&kCodecApiAvLowLatencyMode, &lowLatency);
        }
    }
}

bool setMftInputType(IMFTransform* mft, DWORD inputStreamId, CodecKind codec) noexcept {
    const MfRuntime& rt = mfRuntime();
    if (mft == nullptr || !rt.mfAvailable()) { return false; }

    const GUID& subtype = subtypeForCodec(codec);
    const auto trySet = [&](bool withInitialGeometry) noexcept -> bool {
        Microsoft::WRL::ComPtr<IMFMediaType> inType;
        if (FAILED(rt.mfCreateMediaType(&inType)) || inType == nullptr) { return false; }
        if (FAILED(inType->SetGUID(kMfMtMajorType, kMfMediaTypeVideo)) ||
            FAILED(inType->SetGUID(kMfMtSubtype, subtype))) {
            return false;
        }
        inType->SetUINT32(kMfMtInterlaceMode, static_cast<UINT32>(MFVideoInterlace_Progressive));
        if (withInitialGeometry) {
            inType->SetUINT64(kMfMtFrameSize, packMfSize(kDefaultInitWidth, kDefaultInitHeight));
            inType->SetUINT64(kMfMtFrameRate, packMfSize(kDefaultInitFps, 1U));
        }
        return SUCCEEDED(mft->SetInputType(inputStreamId, inType.Get(), 0UL));
    };

    return trySet(true) || trySet(false);
}

struct OutputFormatInfo {
    bool isP010 = false;
    bool isHdr10 = false;
    bool isFullRange = false;
    std::uint32_t codedWidth = 0U;
    std::uint32_t codedHeight = 0U;
    std::uint32_t cropX = 0U;
    std::uint32_t cropY = 0U;
    std::uint32_t visibleWidth = 0U;
    std::uint32_t visibleHeight = 0U;
    std::int32_t defaultStride = 0;
    std::uint32_t minSampleBytes = 0U;
    bool mftProvidesSamples = false;
};

bool readAperture(IMFMediaType* mediaType, const GUID& key, std::uint32_t& xOut,
                  std::uint32_t& yOut, std::uint32_t& wOut, std::uint32_t& hOut) noexcept {
    if (mediaType == nullptr) { return false; }
    MFVideoArea area{};
    UINT32 blobSize = 0U;
    if (FAILED(mediaType->GetBlob(key, reinterpret_cast<UINT8*>(&area),
                                  static_cast<UINT32>(sizeof(area)), &blobSize)) ||
        blobSize != sizeof(area)) {
        return false;
    }
    if (area.OffsetX.value < 0 || area.OffsetY.value < 0 || area.Area.cx < 2 || area.Area.cy < 2) {
        return false;
    }
    xOut = static_cast<std::uint32_t>(area.OffsetX.value);
    yOut = static_cast<std::uint32_t>(area.OffsetY.value);
    wOut = static_cast<std::uint32_t>(area.Area.cx);
    hOut = static_cast<std::uint32_t>(area.Area.cy);
    return true;
}

bool negotiateMftOutputType(IMFTransform* mft, DWORD outputStreamId, bool preferP010,
                            OutputFormatInfo& infoOut) noexcept {
    if (mft == nullptr) { return false; }
    // Pass 0 searches for the preferred format (P010 for HDR10, NV12 for SDR);
    // pass 1 falls back to the other supported YUV 4:2:0 format.
    for (int pass = 0; pass < 2; ++pass) {
        const bool wantP010 = (pass == 0) ? preferP010 : !preferP010;
        for (DWORD idx = 0UL;; ++idx) {
            Microsoft::WRL::ComPtr<IMFMediaType> candidate;
            const HRESULT hr = mft->GetOutputAvailableType(outputStreamId, idx, &candidate);
            if (hr == MF_E_NO_MORE_TYPES || FAILED(hr) || candidate == nullptr) { break; }

            GUID subtype{};
            if (FAILED(candidate->GetGUID(kMfMtSubtype, &subtype))) { continue; }
            const bool isNv12 = ::IsEqualGUID(subtype, kMfVideoFormatNv12) != FALSE;
            const bool isP010 = ::IsEqualGUID(subtype, kMfVideoFormatP010) != FALSE;
            if (!isNv12 && !isP010) { continue; }
            if (isP010 != wantP010) { continue; }

            if (FAILED(mft->SetOutputType(outputStreamId, candidate.Get(), 0UL))) { continue; }

            Microsoft::WRL::ComPtr<IMFMediaType> activeType;
            if (FAILED(mft->GetOutputCurrentType(outputStreamId, &activeType)) ||
                activeType == nullptr) {
                activeType = std::move(candidate);
            }

            OutputFormatInfo info{};
            info.isP010 = isP010;

            UINT32 primaries = 0U;
            UINT32 transfer = 0U;
            if (SUCCEEDED(activeType->GetUINT32(kMfMtVideoPrimaries, &primaries)) &&
                SUCCEEDED(activeType->GetUINT32(kMfMtTransferFunction, &transfer)) &&
                primaries == kMfVideoPrimariesBt2020 && transfer == kMfVideoTransFunc2084) {
                info.isHdr10 = true;
            }
            UINT32 nominalRange = 0U;
            if (SUCCEEDED(activeType->GetUINT32(kMfMtVideoNominalRange, &nominalRange)) &&
                nominalRange == kMfNominalRangeFull) {
                info.isFullRange = true;
            }

            UINT64 packedSize = 0ULL;
            if (SUCCEEDED(activeType->GetUINT64(kMfMtFrameSize, &packedSize))) {
                unpackMfSize(packedSize, info.codedWidth, info.codedHeight);
            }
            info.visibleWidth = info.codedWidth;
            info.visibleHeight = info.codedHeight;

            std::uint32_t apX = 0U;
            std::uint32_t apY = 0U;
            std::uint32_t apW = 0U;
            std::uint32_t apH = 0U;
            if (readAperture(activeType.Get(), kMfMtMinimumDisplayAperture, apX, apY, apW, apH) ||
                readAperture(activeType.Get(), kMfMtGeometricAperture, apX, apY, apW, apH)) {
                info.cropX = apX & ~1U;
                info.cropY = apY & ~1U;
                info.visibleWidth = apW & ~1U;
                info.visibleHeight = apH & ~1U;
                if (info.codedWidth != 0U && info.cropX + info.visibleWidth > info.codedWidth) {
                    info.cropX = 0U;
                    info.visibleWidth = info.codedWidth & ~1U;
                }
                if (info.codedHeight != 0U && info.cropY + info.visibleHeight > info.codedHeight) {
                    info.cropY = 0U;
                    info.visibleHeight = info.codedHeight & ~1U;
                }
            } else {
                info.visibleWidth &= ~1U;
                info.visibleHeight &= ~1U;
            }

            UINT32 rawStride = 0U;
            if (SUCCEEDED(activeType->GetUINT32(kMfMtDefaultStride, &rawStride))) {
                std::int32_t signedStride = 0;
                std::memcpy(&signedStride, &rawStride, sizeof(signedStride));
                info.defaultStride = signedStride;
            }

            MFT_OUTPUT_STREAM_INFO streamInfo{};
            if (SUCCEEDED(mft->GetOutputStreamInfo(outputStreamId, &streamInfo))) {
                const auto flags = static_cast<std::uint32_t>(streamInfo.dwFlags);
                constexpr std::uint32_t kProvidesMask =
                    static_cast<std::uint32_t>(MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) |
                    static_cast<std::uint32_t>(MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
                info.mftProvidesSamples = (flags & kProvidesMask) != 0U;
                info.minSampleBytes = static_cast<std::uint32_t>(streamInfo.cbSize);
            }

            infoOut = info;
            return true;
        }
    }
    return false;
}

struct OpenedMft {
    Microsoft::WRL::ComPtr<IMFActivate> activate;
    Microsoft::WRL::ComPtr<IMFTransform> mft;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> eventGen;
    DWORD inputStreamId = 0UL;
    DWORD outputStreamId = 0UL;
    bool isAsync = false;
    OutputFormatInfo outputFormat{};
};

bool configureCandidateMft(Microsoft::WRL::ComPtr<IMFTransform> mft,
                           Microsoft::WRL::ComPtr<IMFActivate> activate, CodecKind codec,
                           IMFDXGIDeviceManager* dxgiManager, bool preferP010,
                           OpenedMft& out) noexcept {
    if (mft == nullptr) { return false; }

    Microsoft::WRL::ComPtr<IMFAttributes> attrs;
    static_cast<void>(mft->GetAttributes(&attrs));

    bool isAsync = false;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> eventGen;
    if (attrs != nullptr) {
        UINT32 asyncFlag = 0U;
        if (SUCCEEDED(attrs->GetUINT32(kMfTransformAsync, &asyncFlag)) && asyncFlag != 0U) {
            isAsync = true;
            if (FAILED(attrs->SetUINT32(kMfTransformAsyncUnlock, 1U))) {
                shutdownMft(mft, activate);
                return false;
            }
            if (FAILED(mft.As(&eventGen)) || eventGen == nullptr) {
                shutdownMft(mft, activate);
                return false;
            }
        }
    }

    const bool hardware = dxgiManager != nullptr;
    if (hardware) {
        UINT32 d3d11Aware = 0U;
        if (attrs == nullptr || FAILED(attrs->GetUINT32(kMfSaD3D11Aware, &d3d11Aware)) ||
            d3d11Aware == 0U) {
            shutdownMft(mft, activate);
            return false;
        }
    }

    applyLowLatencyHints(mft.Get(), attrs.Get(), codec, hardware);

    if (hardware) {
        const HRESULT d3dHr = mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                                  reinterpret_cast<ULONG_PTR>(dxgiManager));
        if (FAILED(d3dHr)) {
            shutdownMft(mft, activate);
            return false;
        }
    }

    DWORD inputStreamId = 0UL;
    DWORD outputStreamId = 0UL;
    const HRESULT idHr = mft->GetStreamIDs(1UL, &inputStreamId, 1UL, &outputStreamId);
    if (FAILED(idHr)) {
        if (idHr != E_NOTIMPL) {
            shutdownMft(mft, activate);
            return false;
        }
        inputStreamId = 0UL;
        outputStreamId = 0UL;
    }

    OutputFormatInfo outFmt{};
    if (!setMftInputType(mft.Get(), inputStreamId, codec) ||
        !negotiateMftOutputType(mft.Get(), outputStreamId, preferP010, outFmt)) {
        shutdownMft(mft, activate);
        return false;
    }

    const HRESULT beginHr = mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0U);
    if (FAILED(beginHr) && beginHr != E_NOTIMPL) {
        shutdownMft(mft, activate);
        return false;
    }
    const HRESULT startHr = mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0U);
    if (FAILED(startHr) && startHr != E_NOTIMPL) {
        shutdownMft(mft, activate);
        return false;
    }

    out.activate = std::move(activate);
    out.mft = std::move(mft);
    out.eventGen = std::move(eventGen);
    out.inputStreamId = inputStreamId;
    out.outputStreamId = outputStreamId;
    out.isAsync = isAsync;
    out.outputFormat = outFmt;
    return true;
}

bool openMediaFoundationMft(CodecKind codec, IMFDXGIDeviceManager* dxgiManager, bool preferP010,
                            OpenedMft& out) noexcept {
    const MfRuntime& rt = mfRuntime();
    if (!rt.mfAvailable() || codec == CodecKind::Unknown) { return false; }

    MFT_REGISTER_TYPE_INFO inReg{};
    inReg.guidMajorType = kMfMediaTypeVideo;
    inReg.guidSubtype = subtypeForCodec(codec);

    const bool hardware = dxgiManager != nullptr;
    UINT32 enumFlags = static_cast<UINT32>(MFT_ENUM_FLAG_SYNCMFT) |
                       static_cast<UINT32>(MFT_ENUM_FLAG_ASYNCMFT) |
                       static_cast<UINT32>(MFT_ENUM_FLAG_LOCALMFT) |
                       static_cast<UINT32>(MFT_ENUM_FLAG_SORTANDFILTER);
    if (hardware) { enumFlags |= static_cast<UINT32>(MFT_ENUM_FLAG_HARDWARE); }

    IMFActivate** activates = nullptr;
    UINT32 count = 0U;
    if (SUCCEEDED(rt.mftEnumEx(kMftCategoryVideoDecoder, enumFlags, &inReg, nullptr, &activates,
                               &count)) &&
        activates != nullptr) {
        bool opened = false;
        for (UINT32 i = 0U; i < count; ++i) {
            Microsoft::WRL::ComPtr<IMFActivate> act;
            act.Attach(activates[i]);
            activates[i] = nullptr;
            if (opened || act == nullptr) { continue; }

            Microsoft::WRL::ComPtr<IMFTransform> mft;
            if (FAILED(act->ActivateObject(IID_PPV_ARGS(&mft))) || mft == nullptr) {
                act->ShutdownObject();
                continue;
            }
            if (configureCandidateMft(std::move(mft), std::move(act), codec, dxgiManager,
                                      preferP010, out)) {
                opened = true;
            }
        }
        ::CoTaskMemFree(static_cast<void*>(activates));
        if (opened) { return true; }
    }

    // Fallback: instantiate Microsoft's inbox H.264 decoder MFT directly by
    // CLSID if MFTEnumEx returned no usable activation object.
    if (codec == CodecKind::H264) {
        Microsoft::WRL::ComPtr<IMFTransform> mft;
        if (SUCCEEDED(::CoCreateInstance(kClsidMsH264DecoderMft, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&mft))) &&
            mft != nullptr) {
            return configureCandidateMft(std::move(mft), nullptr, codec, dxgiManager, preferP010,
                                         out);
        }
    }
    return false;
}

bool tryProbeCodecStep(CodecKind codec, VideoDecoderBackend backend) noexcept {
    try {
        const ScopedComMf comMf;
        if (!comMf.ok()) { return false; }

        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiManager;
        if (backend == VideoDecoderBackend::MediaFoundationD3D11) {
            if (!createVideoD3D11Device(device, context, dxgiManager)) { return false; }
            if (!d3d11DeviceSupportsCodec(device.Get(), codec)) { return false; }
        }

        OpenedMft opened{};
        if (!openMediaFoundationMft(codec, dxgiManager.Get(), /*preferP010=*/false, opened)) {
            return false;
        }
        shutdownMft(opened.mft, opened.activate);
        return true;
    } catch (...) { return false; }
}

bool tryProbeHevcMain10() noexcept {
    try {
        const ScopedComMf comMf;
        if (!comMf.ok()) { return false; }

        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiManager;
        if (!createVideoD3D11Device(device, context, dxgiManager)) { return false; }
        if (!d3d11DeviceSupportsHevcMain10(device.Get())) { return false; }

        OpenedMft opened{};
        if (!openMediaFoundationMft(CodecKind::Hevc, dxgiManager.Get(), /*preferP010=*/true,
                                    opened)) {
            return false;
        }
        shutdownMft(opened.mft, opened.activate);
        return true;
    } catch (...) { return false; }
}

std::optional<VideoDecoderBackend> probeCodecBackend(CodecKind codec) noexcept {
    if (tryProbeCodecStep(codec, VideoDecoderBackend::MediaFoundationD3D11)) {
        return VideoDecoderBackend::MediaFoundationD3D11;
    }
    if (tryProbeCodecStep(codec, VideoDecoderBackend::MediaFoundationSoftware)) {
        return VideoDecoderBackend::MediaFoundationSoftware;
    }
    return std::nullopt;
}

std::optional<VideoDecoderBackend> cachedHevcBackend() noexcept {
    static const std::optional<VideoDecoderBackend> kHevcBackend =
        probeCodecBackend(CodecKind::Hevc);
    return kHevcBackend;
}

bool cachedHevcMain10Supported() noexcept {
    static const bool kHevcMain10 = tryProbeHevcMain10();
    return kHevcMain10;
}

std::optional<VideoDecoderBackend> cachedAv1Backend() noexcept {
    // Only advertise AV1 when D3D11 hardware AV1 decoding is available so
    // software AV1 never stalls low-latency streaming.
    static const std::optional<VideoDecoderBackend> kAv1Backend =
        []() -> std::optional<VideoDecoderBackend> {
        if (tryProbeCodecStep(CodecKind::Av1, VideoDecoderBackend::MediaFoundationD3D11)) {
            return VideoDecoderBackend::MediaFoundationD3D11;
        }
        return std::nullopt;
    }();
    return kAv1Backend;
}

bool cachedAv1Main10Supported() noexcept {
    static const bool kAv1Main10 = []() noexcept -> bool {
        try {
            const ScopedComMf comMf;
            if (!comMf.ok()) { return false; }
            Microsoft::WRL::ComPtr<ID3D11Device> device;
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
            Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiManager;
            if (!createVideoD3D11Device(device, context, dxgiManager)) { return false; }
            if (!d3d11DeviceSupportsAv1Main10(device.Get())) { return false; }
            OpenedMft opened{};
            if (!openMediaFoundationMft(CodecKind::Av1, dxgiManager.Get(), /*preferP010=*/true,
                                        opened)) {
                return false;
            }
            shutdownMft(opened.mft, opened.activate);
            return true;
        } catch (...) { return false; }
    }();
    return kAv1Main10;
}

// Lock-free async event state shared between Media Foundation callback threads
// and MediaDecode; holds a const shared_ptr to WorkerWake so callbacks never
// acquire any mutex or race against decoder teardown.
struct AsyncEventState {
    explicit AsyncEventState(std::shared_ptr<dish::thread::WorkerWake> w) noexcept
        : wake(std::move(w)) {}

    std::atomic<std::uint32_t> needInput{0U};
    std::atomic<std::uint32_t> haveOutput{0U};
    std::atomic<bool> failed{false};
    std::atomic<bool> stopped{false};
    const std::shared_ptr<dish::thread::WorkerWake> wake;

    void detach() noexcept { stopped.store(true, std::memory_order_seq_cst); }

    void notifyWake() const noexcept {
        if (!stopped.load(std::memory_order_seq_cst) && wake != nullptr) { wake->notify(); }
    }
};

class AsyncEventCallback final : public IMFAsyncCallback {
  public:
    AsyncEventCallback(std::shared_ptr<AsyncEventState> state,
                       Microsoft::WRL::ComPtr<IMFMediaEventGenerator> eventGen) noexcept
        : state_(std::move(state)), eventGenOwner_(std::move(eventGen)),
          eventGenPtr_(eventGenOwner_.Get()) {}

    void stopGenerator() noexcept {
        if (state_ != nullptr) { state_->stopped.store(true, std::memory_order_seq_cst); }
        eventGenPtr_.store(nullptr, std::memory_order_seq_cst);
        while (inFlight_.load(std::memory_order_seq_cst) != 0U) { std::this_thread::yield(); }
        eventGenOwner_.Reset();
    }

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
            ::IsEqualIID(riid, __uuidof(IMFAsyncCallback)) != FALSE) {
            *ppvObject = static_cast<IMFAsyncCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE GetParameters(DWORD* pdwFlags, DWORD* pdwQueue) override {
        if (pdwFlags == nullptr || pdwQueue == nullptr) { return E_POINTER; }
        *pdwFlags = 0UL;
        *pdwQueue = static_cast<DWORD>(MFASYNC_CALLBACK_QUEUE_MULTITHREADED);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult* pAsyncResult) override {
        try {
            if (pAsyncResult == nullptr || !state_) { return S_OK; }
            // Multi-threaded MF queue can overlap callbacks across threads; track active
            // invocations with a seq_cst atomic counter paired against eventGenPtr_ == nullptr
            // in stopGenerator() so eventGenOwner_.Reset() never races a live callback.
            struct InFlightGuard {
                std::atomic<std::uint32_t>& counter;
                explicit InFlightGuard(std::atomic<std::uint32_t>& c) noexcept : counter(c) {
                    counter.fetch_add(1U, std::memory_order_seq_cst);
                }
                ~InFlightGuard() { counter.fetch_sub(1U, std::memory_order_seq_cst); }
                InFlightGuard(const InFlightGuard&) = delete;
                InFlightGuard& operator=(const InFlightGuard&) = delete;
            };
            const InFlightGuard guard(inFlight_);

            IMFMediaEventGenerator* gen = eventGenPtr_.load(std::memory_order_seq_cst);
            if (gen == nullptr || state_->stopped.load(std::memory_order_seq_cst)) { return S_OK; }

            Microsoft::WRL::ComPtr<IMFMediaEvent> event;
            const HRESULT endHr = gen->EndGetEvent(pAsyncResult, &event);
            if (FAILED(endHr) || event == nullptr) {
                if (endHr != MF_E_SHUTDOWN && !state_->stopped.load(std::memory_order_seq_cst)) {
                    state_->failed.store(true, std::memory_order_seq_cst);
                    state_->notifyWake();
                }
                return S_OK;
            }

            MediaEventType evType = MEUnknown;
            HRESULT evStatus = S_OK;
            const HRESULT typeHr = event->GetType(&evType);
            const HRESULT statusHr = event->GetStatus(&evStatus);
            if (FAILED(typeHr) || FAILED(statusHr) || FAILED(evStatus) || evType == MEError) {
                if (!state_->stopped.load(std::memory_order_seq_cst)) {
                    state_->failed.store(true, std::memory_order_seq_cst);
                    state_->notifyWake();
                }
                return S_OK;
            }

            if (evType == METransformNeedInput) {
                state_->needInput.fetch_add(1U, std::memory_order_seq_cst);
                state_->notifyWake();
            } else if (evType == METransformHaveOutput) {
                state_->haveOutput.fetch_add(1U, std::memory_order_seq_cst);
                state_->notifyWake();
            } else if (evType == METransformDrainComplete) {
                state_->notifyWake();
            }

            if (!state_->stopped.load(std::memory_order_seq_cst)) {
                const HRESULT nextHr = gen->BeginGetEvent(this, nullptr);
                if (FAILED(nextHr) && nextHr != MF_E_SHUTDOWN &&
                    !state_->stopped.load(std::memory_order_seq_cst)) {
                    state_->failed.store(true, std::memory_order_seq_cst);
                    state_->notifyWake();
                }
            }
            return S_OK;
        } catch (...) { return E_FAIL; }
    }

  private:
    ~AsyncEventCallback() = default;

    std::atomic<ULONG> refCount_{1UL};
    std::shared_ptr<AsyncEventState> state_;
    std::atomic<std::uint32_t> inFlight_{0U};
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> eventGenOwner_;
    std::atomic<IMFMediaEventGenerator*> eventGenPtr_{nullptr};
};

void closeWin32Handle(void* handle) noexcept {
    if (handle != nullptr) { ::CloseHandle(static_cast<HANDLE>(handle)); }
}

struct SharedRingSlot {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
    std::shared_ptr<const SharedHandleOwner> sharedHandle;
    std::uint64_t surfaceId = 0U;

    ~SharedRingSlot() { reset(); }

    void reset() noexcept {
        sharedHandle.reset();
        keyedMutex.Reset();
        texture.Reset();
        surfaceId = 0U;
    }
};

// Packs a tightly cropped NV12 or P010 Media Foundation CPU buffer into a
// pre-allocated CpuVideoFrame ready for QRhi R8/RG8 or R16/RG16 texture upload.
bool packCpuFromMfBuffer(IMFMediaBuffer* buffer, const OutputFormatInfo& fmt, bool isHdr10,
                         CpuVideoFrame& out) {
    if (buffer == nullptr || fmt.visibleWidth < 2U || fmt.visibleHeight < 2U) { return false; }
    const std::uint32_t visW = fmt.visibleWidth & ~1U;
    const std::uint32_t visH = fmt.visibleHeight & ~1U;
    const std::uint32_t bytesPerSample = fmt.isP010 ? 2U : 1U;
    const std::uint32_t rowBytes = visW * bytesPerSample;
    const std::uint32_t codedH = fmt.codedHeight >= visH ? fmt.codedHeight : visH;

    const BYTE* scanline0 = nullptr;
    LONG pitch = 0L;
    std::size_t totalBytes = 0U;

    enum class LockKind : std::uint8_t { None, TwoD2, TwoD, Linear };
    LockKind lockKind = LockKind::None;
    Microsoft::WRL::ComPtr<IMF2DBuffer2> buf2d2;
    Microsoft::WRL::ComPtr<IMF2DBuffer> buf2d;

    if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&buf2d2))) && buf2d2 != nullptr) {
        BYTE* rawScan0 = nullptr;
        BYTE* rawStart = nullptr;
        DWORD rawLen = 0UL;
        if (SUCCEEDED(buf2d2->Lock2DSize(MF2DBuffer_LockFlags_Read, &rawScan0, &pitch, &rawStart,
                                         &rawLen)) &&
            rawScan0 != nullptr && rawStart != nullptr && pitch > 0L) {
            const auto startOffset =
                rawScan0 >= rawStart ? static_cast<std::size_t>(rawScan0 - rawStart) : 0U;
            if (rawLen > startOffset) {
                scanline0 = rawScan0;
                totalBytes = static_cast<std::size_t>(rawLen) - startOffset;
                lockKind = LockKind::TwoD2;
            } else {
                buf2d2->Unlock2D();
            }
        }
    }

    if (lockKind == LockKind::None && SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&buf2d))) &&
        buf2d != nullptr) {
        BYTE* rawScan0 = nullptr;
        if (SUCCEEDED(buf2d->Lock2D(&rawScan0, &pitch)) && rawScan0 != nullptr && pitch > 0L) {
            DWORD contigLen = 0UL;
            if (FAILED(buf2d->GetContiguousLength(&contigLen))) { contigLen = 0UL; }
            scanline0 = rawScan0;
            const std::size_t minExpected =
                static_cast<std::size_t>(pitch) * (static_cast<std::size_t>(codedH) * 3U / 2U);
            totalBytes = std::max(static_cast<std::size_t>(contigLen), minExpected);
            lockKind = LockKind::TwoD;
        }
    }

    if (lockKind == LockKind::None) {
        BYTE* rawPtr = nullptr;
        DWORD curLen = 0UL;
        if (FAILED(buffer->Lock(&rawPtr, nullptr, &curLen)) || rawPtr == nullptr || curLen == 0UL) {
            return false;
        }
        scanline0 = rawPtr;
        totalBytes = static_cast<std::size_t>(curLen);
        if (fmt.defaultStride > 0) {
            pitch = static_cast<LONG>(fmt.defaultStride);
        } else {
            const std::uint32_t codedW = fmt.codedWidth >= visW ? fmt.codedWidth : visW;
            pitch = static_cast<LONG>(codedW) * static_cast<LONG>(bytesPerSample);
        }
        lockKind = LockKind::Linear;
    }

    struct LockGuard {
        LockKind kind;
        IMF2DBuffer2* b2;
        IMF2DBuffer* b1;
        IMFMediaBuffer* b0;
        ~LockGuard() {
            if (kind == LockKind::TwoD2 && b2 != nullptr) {
                b2->Unlock2D();
            } else if (kind == LockKind::TwoD && b1 != nullptr) {
                b1->Unlock2D();
            } else if (kind == LockKind::Linear && b0 != nullptr) {
                b0->Unlock();
            }
        }
    } const guard{lockKind, buf2d2.Get(), buf2d.Get(), buffer};

    if (scanline0 == nullptr || pitch <= 0L) { return false; }
    const auto stride = static_cast<std::size_t>(pitch);
    const std::size_t cropXBytes = static_cast<std::size_t>(fmt.cropX) * bytesPerSample;
    if (cropXBytes + rowBytes > stride) { return false; }

    const std::size_t uvOffset = static_cast<std::size_t>(codedH) * stride;
    const std::size_t lastYEnd =
        (static_cast<std::size_t>(fmt.cropY) + visH - 1U) * stride + cropXBytes + rowBytes;
    const auto halfH = static_cast<std::size_t>(visH / 2U);
    const auto uvCropRow = static_cast<std::size_t>(fmt.cropY / 2U);
    const std::size_t lastUvEnd =
        uvOffset + ((uvCropRow + halfH - 1U) * stride) + cropXBytes + rowBytes;
    if (lastYEnd > totalBytes || lastUvEnd > totalBytes) { return false; }

    out.width = visW;
    out.height = visH;
    out.isP010 = fmt.isP010;
    out.isHdr10 = isHdr10;
    out.isFullRange = fmt.isFullRange;
    out.yStride = rowBytes;
    out.uvStride = rowBytes;
    const std::size_t ySize = static_cast<std::size_t>(rowBytes) * visH;
    const std::size_t uvSize = static_cast<std::size_t>(rowBytes) * halfH;
    if (out.yPlane.size() != ySize) { out.yPlane.resize(ySize); }
    if (out.uvPlane.size() != uvSize) { out.uvPlane.resize(uvSize); }

    for (std::uint32_t row = 0U; row < visH; ++row) {
        const std::size_t srcOff =
            (static_cast<std::size_t>(fmt.cropY + row) * stride) + cropXBytes;
        std::memcpy(out.yPlane.data() + (static_cast<std::size_t>(row) * rowBytes),
                    scanline0 + srcOff, rowBytes);
    }
    for (std::size_t row = 0U; row < halfH; ++row) {
        const std::size_t srcOff = uvOffset + ((uvCropRow + row) * stride) + cropXBytes;
        std::memcpy(out.uvPlane.data() + (row * rowBytes), scanline0 + srcOff, rowBytes);
    }
    return true;
}
#endif

} // namespace

struct ScreenVideoDecoder::CodecSession {
    VideoDecoderBackend backend = VideoDecoderBackend::MediaFoundationSoftware;
    CodecKind codecKind = CodecKind::Unknown;
    bool isAsync = false;
    bool deviceRemoved = false;
    dish::screen::FrameHdrTracker hdrTracker;
    std::uint32_t lastFedFrameNum = 0U;
    std::uint64_t cpuAllocDrops = 0U;
    dish::screen::DecoderLoad load;

    struct FramePtsEntry {
        std::int64_t pts100ns = -1LL;
        std::uint32_t frameNum = 0U;
    };
    std::array<FramePtsEntry, 64> ptsRing_{};
    std::size_t ptsRingCursor_ = 0U;
    std::int64_t lastSamplePts100ns_ = 0LL;

    std::int64_t recordInputPts(std::uint32_t frameNum, std::uint32_t fps) noexcept {
        const std::int64_t dur = ScreenVideoDecoder::frameDuration100ns(fps);
        const std::int64_t pts = lastSamplePts100ns_ + dur;
        lastSamplePts100ns_ = pts;
        ptsRing_[ptsRingCursor_] = FramePtsEntry{pts, frameNum};
        ptsRingCursor_ = (ptsRingCursor_ + 1U) % ptsRing_.size();
        return pts;
    }

    std::uint32_t lookupFrameForPts(std::int64_t sampleTime,
                                    std::uint32_t fallbackFrame) const noexcept {
        for (const auto& entry : ptsRing_) {
            if (entry.pts100ns == sampleTime) { return entry.frameNum; }
        }
        return fallbackFrame;
    }

    void recordFrameHdr(std::uint32_t frame, bool hdr10) noexcept {
        hdrTracker.recordFrame(frame, hdr10);
    }

    bool resolveFrameHdr(std::uint32_t frame, bool formatReportedHdr10,
                         int hostOverride) const noexcept {
        if (hostOverride >= 0) { return hostOverride != 0; }
        return hdrTracker.resolveFrameHdr(frame, formatReportedHdr10);
    }

    bool preferHdr10(int hostOverride) const noexcept {
        if (hostOverride >= 0) { return hostOverride != 0; }
        return hdrTracker.preferHdr10();
    }

#ifdef _WIN32
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiManager;
    Microsoft::WRL::ComPtr<IMFActivate> mftActivate;
    Microsoft::WRL::ComPtr<IMFTransform> mft;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> eventGen;
    std::shared_ptr<AsyncEventState> asyncState;
    Microsoft::WRL::ComPtr<AsyncEventCallback> asyncCallback;
    DWORD inputStreamId = 0UL;
    DWORD outputStreamId = 0UL;
    OutputFormatInfo outputFormat{};

    struct PooledInputSample {
        Microsoft::WRL::ComPtr<IMFSample> sample;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
        DWORD capacity = 0UL;
    };
    std::array<PooledInputSample, kInputSamplePoolSlots> inputSamplePool{};
    std::size_t inputSampleNext = 0U;

    std::array<Microsoft::WRL::ComPtr<IMFSample>, 2> callerOutputSamples{};
    std::size_t callerSampleIdx = 0U;
    std::uint32_t callerSampleCapacity = 0U;

    std::array<SharedRingSlot, kSharedRingSlots> sharedRing{};
    std::uint32_t ringWidth = 0U;
    std::uint32_t ringHeight = 0U;
    DXGI_FORMAT ringFormat = DXGI_FORMAT_UNKNOWN;
    std::uint64_t ringGeneration = 0U;
    std::size_t ringNext = 0U;
    std::size_t lastPublishedSlot = kNoSlot;

    // 3-slot reusable CPU frame pool: once warmed, MediaDecode reuses idle
    // buffers (use_count() == 1 on single producer) with zero heap churn.
    std::array<std::shared_ptr<CpuVideoFrame>, kCpuFramePoolSlots> cpuFramePool{};

    Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTex;
    std::uint32_t stagingWidth = 0U;
    std::uint32_t stagingHeight = 0U;
    DXGI_FORMAT stagingFormat = DXGI_FORMAT_UNKNOWN;

    std::shared_ptr<CpuVideoFrame> acquirePooledCpuFrame() {
        for (auto& slot : cpuFramePool) {
            if (slot != nullptr && slot.use_count() == 1L) { return slot; }
        }
        auto fresh = std::make_shared<CpuVideoFrame>();
        for (auto& slot : cpuFramePool) {
            if (slot == nullptr) {
                slot = fresh;
                break;
            }
        }
        return fresh;
    }
#endif

    ~CodecSession() { close(); }

    bool hasAsyncError() const noexcept {
#ifdef _WIN32
        return asyncState != nullptr && asyncState->failed.load(std::memory_order_seq_cst);
#else
        return false;
#endif
    }

    bool hasAsyncOutput() const noexcept {
#ifdef _WIN32
        return asyncState != nullptr && asyncState->haveOutput.load(std::memory_order_seq_cst) > 0U;
#else
        return false;
#endif
    }

    bool hasAsyncNeedInput() const noexcept {
#ifdef _WIN32
        return asyncState != nullptr && asyncState->needInput.load(std::memory_order_seq_cst) > 0U;
#else
        return false;
#endif
    }

    bool consumeAsyncNeedInput() noexcept {
#ifdef _WIN32
        if (asyncState == nullptr) { return false; }
        std::uint32_t cur = asyncState->needInput.load(std::memory_order_seq_cst);
        while (cur > 0U) {
            if (asyncState->needInput.compare_exchange_weak(
                    cur, cur - 1U, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                return true;
            }
        }
#endif
        return false;
    }

    bool consumeAsyncHaveOutput() noexcept {
#ifdef _WIN32
        if (asyncState == nullptr) { return false; }
        std::uint32_t cur = asyncState->haveOutput.load(std::memory_order_seq_cst);
        while (cur > 0U) {
            if (asyncState->haveOutput.compare_exchange_weak(
                    cur, cur - 1U, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                return true;
            }
        }
#endif
        return false;
    }

    void close() noexcept {
#ifdef _WIN32
        if (asyncState != nullptr) { asyncState->detach(); }
        if (asyncCallback != nullptr) {
            asyncCallback->stopGenerator();
            asyncCallback.Reset();
        }
        asyncState.reset();
        eventGen.Reset();

        shutdownMft(mft, mftActivate);
        for (auto& entry : inputSamplePool) {
            entry.buffer.Reset();
            entry.sample.Reset();
            entry.capacity = 0UL;
        }
        inputSampleNext = 0U;
        for (auto& sample : callerOutputSamples) { sample.Reset(); }
        callerSampleIdx = 0U;
        callerSampleCapacity = 0U;

        for (auto& slot : sharedRing) { slot.reset(); }
        ringWidth = 0U;
        ringHeight = 0U;
        ringFormat = DXGI_FORMAT_UNKNOWN;
        ringGeneration = 0U;
        ringNext = 0U;
        lastPublishedSlot = kNoSlot;

        for (auto& cpuSlot : cpuFramePool) { cpuSlot.reset(); }

        stagingTex.Reset();
        stagingWidth = 0U;
        stagingHeight = 0U;
        stagingFormat = DXGI_FORMAT_UNKNOWN;

        dxgiManager.Reset();
        d3dContext.Reset();
        d3dDevice.Reset();
        inputStreamId = 0UL;
        outputStreamId = 0UL;
        outputFormat = OutputFormatInfo{};
#endif
        isAsync = false;
        deviceRemoved = false;
        hdrTracker.reset();
        lastFedFrameNum = 0U;
        load.startOver();
    }

#ifdef _WIN32
    bool acquireInputSample(const MfRuntime& rt, DWORD neededBytes,
                            Microsoft::WRL::ComPtr<IMFSample>& sampleOut,
                            Microsoft::WRL::ComPtr<IMFMediaBuffer>& bufOut) noexcept {
        const DWORD allocBytes = std::max(neededBytes, kDefaultInputBufferBytes);
        for (std::size_t attempt = 0U; attempt < kInputSamplePoolSlots; ++attempt) {
            const std::size_t idx = (inputSampleNext + attempt) % kInputSamplePoolSlots;
            auto& slot = inputSamplePool[idx];
            if (slot.sample == nullptr) {
                Microsoft::WRL::ComPtr<IMFSample> sample;
                Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
                if (FAILED(rt.mfCreateSample(&sample)) || sample == nullptr ||
                    FAILED(rt.mfCreateMemoryBuffer(allocBytes, &buf)) || buf == nullptr ||
                    FAILED(sample->AddBuffer(buf.Get()))) {
                    return false;
                }
                slot.sample = sample;
                slot.buffer = buf;
                slot.capacity = allocBytes;
                inputSampleNext = (idx + 1U) % kInputSamplePoolSlots;
                sampleOut = std::move(sample);
                bufOut = std::move(buf);
                return true;
            }
            // Sole-owner COM refcount probe: reuse only once the MFT has released the sample.
            slot.sample->AddRef();
            const ULONG sampleRefs = slot.sample->Release();
            slot.buffer->AddRef();
            const ULONG bufRefs = slot.buffer->Release();
            // Our pool holds 1 ref on sample + 1 ref on buffer; the sample itself holds 1 ref
            // on buffer, so idle counts are sampleRefs == 1 and bufRefs == 2.
            if (sampleRefs == 1UL && bufRefs <= 2UL) {
                if (slot.capacity < neededBytes) {
                    Microsoft::WRL::ComPtr<IMFMediaBuffer> grown;
                    if (FAILED(rt.mfCreateMemoryBuffer(neededBytes, &grown)) || grown == nullptr ||
                        FAILED(slot.sample->RemoveAllBuffers()) ||
                        FAILED(slot.sample->AddBuffer(grown.Get()))) {
                        return false;
                    }
                    slot.buffer = std::move(grown);
                    slot.capacity = neededBytes;
                }
                inputSampleNext = (idx + 1U) % kInputSamplePoolSlots;
                sampleOut = slot.sample;
                bufOut = slot.buffer;
                return true;
            }
        }
        // All pooled slots still held by the MFT: transient one-off fallback.
        return SUCCEEDED(rt.mfCreateSample(&sampleOut)) && sampleOut != nullptr &&
               SUCCEEDED(rt.mfCreateMemoryBuffer(neededBytes, &bufOut)) && bufOut != nullptr &&
               SUCCEEDED(sampleOut->AddBuffer(bufOut.Get()));
    }

    IMFSample* acquireCallerOutputSample() noexcept {
        const MfRuntime& rt = mfRuntime();
        if (!rt.mfAvailable()) { return nullptr; }

        const std::uint32_t bytesPerSample = outputFormat.isP010 ? 2U : 1U;
        const std::uint32_t w = std::max(outputFormat.codedWidth, outputFormat.visibleWidth);
        const std::uint32_t h = std::max(outputFormat.codedHeight, outputFormat.visibleHeight);
        const std::uint64_t planeEstimate =
            (static_cast<std::uint64_t>(w) * h * bytesPerSample * 3ULL) / 2ULL;
        const auto requiredBytes = static_cast<std::uint32_t>(std::max<std::uint64_t>(
            std::max<std::uint64_t>(outputFormat.minSampleBytes, planeEstimate), 4096ULL));

        if (callerSampleCapacity < requiredBytes) {
            for (auto& sample : callerOutputSamples) { sample.Reset(); }
            callerSampleCapacity = requiredBytes;
        }

        const std::size_t idx = callerSampleIdx;
        callerSampleIdx = (callerSampleIdx + 1U) % callerOutputSamples.size();

        auto& slot = callerOutputSamples[idx];
        if (slot == nullptr) {
            Microsoft::WRL::ComPtr<IMFSample> sample;
            Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
            if (FAILED(rt.mfCreateSample(&sample)) || sample == nullptr ||
                FAILED(rt.mfCreateMemoryBuffer(static_cast<DWORD>(requiredBytes), &buf)) ||
                buf == nullptr || FAILED(sample->AddBuffer(buf.Get()))) {
                return nullptr;
            }
            slot = std::move(sample);
        } else {
            Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
            if (SUCCEEDED(slot->GetBufferByIndex(0UL, &buf)) && buf != nullptr) {
                buf->SetCurrentLength(0UL);
            }
        }
        return slot.Get();
    }

    bool ensureSharedRing(std::uint32_t width, std::uint32_t height, DXGI_FORMAT format) noexcept {
        if (d3dDevice == nullptr || width < 2U || height < 2U) { return false; }
        if (ringWidth == width && ringHeight == height && ringFormat == format &&
            sharedRing[0].texture != nullptr) {
            return true;
        }
        for (auto& slot : sharedRing) { slot.reset(); }
        ringWidth = 0U;
        ringHeight = 0U;
        ringFormat = DXGI_FORMAT_UNKNOWN;
        lastPublishedSlot = kNoSlot;

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1U;
        desc.ArraySize = 1U;
        desc.Format = format;
        desc.SampleDesc.Count = 1U;
        desc.SampleDesc.Quality = 0U;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = static_cast<UINT>(D3D11_BIND_SHADER_RESOURCE);
        desc.CPUAccessFlags = 0U;
        desc.MiscFlags = static_cast<UINT>(D3D11_RESOURCE_MISC_SHARED_NTHANDLE) |
                         static_cast<UINT>(D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX);

        const std::uint64_t generation =
            g_nextRingGeneration.fetch_add(1ULL, std::memory_order_relaxed);
        for (auto& slot : sharedRing) {
            HRESULT hr = d3dDevice->CreateTexture2D(&desc, nullptr, &slot.texture);
            if (FAILED(hr) || slot.texture == nullptr) {
                for (auto& s : sharedRing) { s.reset(); }
                return false;
            }
            hr = slot.texture.As(&slot.keyedMutex);
            if (FAILED(hr) || slot.keyedMutex == nullptr) {
                for (auto& s : sharedRing) { s.reset(); }
                return false;
            }
            Microsoft::WRL::ComPtr<IDXGIResource1> dxgiRes;
            hr = slot.texture.As(&dxgiRes);
            if (FAILED(hr) || dxgiRes == nullptr) {
                for (auto& s : sharedRing) { s.reset(); }
                return false;
            }
            HANDLE rawHandle = nullptr;
            hr = dxgiRes->CreateSharedHandle(nullptr, static_cast<DWORD>(DXGI_SHARED_RESOURCE_READ),
                                             nullptr, &rawHandle);
            if (FAILED(hr) || rawHandle == nullptr) {
                for (auto& s : sharedRing) { s.reset(); }
                return false;
            }
            try {
                slot.sharedHandle =
                    std::make_shared<SharedHandleOwner>(rawHandle, &closeWin32Handle);
            } catch (...) {
                ::CloseHandle(rawHandle);
                for (auto& s : sharedRing) { s.reset(); }
                return false;
            }
            slot.surfaceId = g_nextSurfaceId.fetch_add(1ULL, std::memory_order_relaxed);
        }

        ringWidth = width;
        ringHeight = height;
        ringFormat = format;
        ringGeneration = generation;
        ringNext = 0U;
        lastPublishedSlot = kNoSlot;
        return true;
    }

    bool tryAcquireRingSlot(std::size_t& idxOut) noexcept {
        // Pass 1: non-blocking acquire of any slot returned to decoder (key 0).
        for (std::size_t attempt = 0U; attempt < kSharedRingSlots; ++attempt) {
            const std::size_t idx = (ringNext + attempt) % kSharedRingSlots;
            if (sharedRing[idx].keyedMutex->AcquireSync(0ULL, 0UL) == S_OK) {
                idxOut = idx;
                ringNext = (idx + 1U) % kSharedRingSlots;
                return true;
            }
        }
        // Pass 2: non-blocking reclaim of an overwritten/unrendered slot left at
        // key 1 (skipping the most recently published slot so we never race ahead
        // of a frame sitting in ScreenVideoSink). With 4 ring slots, MediaDecode
        // never blocks on AcquireSync.
        for (std::size_t attempt = 0U; attempt < kSharedRingSlots; ++attempt) {
            const std::size_t idx = (ringNext + attempt) % kSharedRingSlots;
            if (idx == lastPublishedSlot) { continue; }
            if (sharedRing[idx].keyedMutex->AcquireSync(1ULL, 0UL) == S_OK) {
                idxOut = idx;
                ringNext = (idx + 1U) % kSharedRingSlots;
                return true;
            }
        }
        return false;
    }

    std::shared_ptr<CpuVideoFrame> copyD3D11ToCpu(ID3D11Texture2D* srcTex, UINT subresource,
                                                  std::uint32_t cropX, std::uint32_t cropY,
                                                  std::uint32_t visW, std::uint32_t visH,
                                                  DXGI_FORMAT format, bool isHdr10,
                                                  bool isFullRange) {
        if (d3dDevice == nullptr || d3dContext == nullptr || srcTex == nullptr) { return nullptr; }
        if (stagingTex == nullptr || stagingWidth != visW || stagingHeight != visH ||
            stagingFormat != format) {
            stagingTex.Reset();
            D3D11_TEXTURE2D_DESC stDesc{};
            stDesc.Width = visW;
            stDesc.Height = visH;
            stDesc.MipLevels = 1U;
            stDesc.ArraySize = 1U;
            stDesc.Format = format;
            stDesc.SampleDesc.Count = 1U;
            stDesc.Usage = D3D11_USAGE_STAGING;
            stDesc.CPUAccessFlags = static_cast<UINT>(D3D11_CPU_ACCESS_READ);
            if (FAILED(d3dDevice->CreateTexture2D(&stDesc, nullptr, &stagingTex)) ||
                stagingTex == nullptr) {
                return nullptr;
            }
            stagingWidth = visW;
            stagingHeight = visH;
            stagingFormat = format;
        }

        D3D11_BOX srcBox{};
        srcBox.left = cropX;
        srcBox.top = cropY;
        srcBox.front = 0U;
        srcBox.right = cropX + visW;
        srcBox.bottom = cropY + visH;
        srcBox.back = 1U;
        d3dContext->CopySubresourceRegion(stagingTex.Get(), 0U, 0U, 0U, 0U, srcTex, subresource,
                                          &srcBox);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(d3dContext->Map(stagingTex.Get(), 0U, D3D11_MAP_READ, 0U, &mapped)) ||
            mapped.pData == nullptr) {
            return nullptr;
        }

        struct UnmapGuard {
            ID3D11DeviceContext* ctx;
            ID3D11Resource* res;
            ~UnmapGuard() { ctx->Unmap(res, 0U); }
        } const unmap{d3dContext.Get(), stagingTex.Get()};

        const bool isP010 = (format == DXGI_FORMAT_P010);
        const std::uint32_t rowBytes = visW * (isP010 ? 2U : 1U);
        if (mapped.RowPitch < rowBytes) { return nullptr; }

        const auto* base = static_cast<const std::uint8_t*>(mapped.pData);
        const auto stride = static_cast<std::size_t>(mapped.RowPitch);
        const auto halfH = static_cast<std::size_t>(visH / 2U);
        const std::size_t uvOffset = static_cast<std::size_t>(visH) * stride;

        auto out = acquirePooledCpuFrame();
        out->width = visW;
        out->height = visH;
        out->isP010 = isP010;
        out->isHdr10 = isHdr10;
        out->isFullRange = isFullRange;
        out->yStride = rowBytes;
        out->uvStride = rowBytes;
        const std::size_t ySize = static_cast<std::size_t>(rowBytes) * visH;
        const std::size_t uvSize = static_cast<std::size_t>(rowBytes) * halfH;
        if (out->yPlane.size() != ySize) { out->yPlane.resize(ySize); }
        if (out->uvPlane.size() != uvSize) { out->uvPlane.resize(uvSize); }
        for (std::uint32_t row = 0U; row < visH; ++row) {
            std::memcpy(out->yPlane.data() + (static_cast<std::size_t>(row) * rowBytes),
                        base + (static_cast<std::size_t>(row) * stride), rowBytes);
        }
        for (std::size_t row = 0U; row < halfH; ++row) {
            std::memcpy(out->uvPlane.data() + (row * rowBytes), base + uvOffset + (row * stride),
                        rowBytes);
        }
        return out;
    }

    bool tryPublishD3D11Frame(IMFMediaBuffer* mediaBuf, std::uint32_t frameNumber,
                              std::uint64_t nowUs, bool isHdr10, ScreenVideoSink& sink) noexcept {
        if (mediaBuf == nullptr || d3dDevice == nullptr || d3dContext == nullptr) { return false; }

        Microsoft::WRL::ComPtr<IMFDXGIBuffer> dxgiBuf;
        if (FAILED(mediaBuf->QueryInterface(IID_PPV_ARGS(&dxgiBuf))) || dxgiBuf == nullptr) {
            return false;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> srcTex;
        UINT subresource = 0U;
        if (FAILED(dxgiBuf->GetResource(IID_PPV_ARGS(&srcTex))) || srcTex == nullptr ||
            FAILED(dxgiBuf->GetSubresourceIndex(&subresource))) {
            return false;
        }

        D3D11_TEXTURE2D_DESC srcDesc{};
        srcTex->GetDesc(&srcDesc);
        if (srcDesc.Format != DXGI_FORMAT_NV12 && srcDesc.Format != DXGI_FORMAT_P010) {
            return false;
        }

        std::uint32_t cropX = outputFormat.cropX & ~1U;
        std::uint32_t cropY = outputFormat.cropY & ~1U;
        std::uint32_t visW =
            (outputFormat.visibleWidth >= 2U ? outputFormat.visibleWidth : srcDesc.Width) & ~1U;
        std::uint32_t visH =
            (outputFormat.visibleHeight >= 2U ? outputFormat.visibleHeight : srcDesc.Height) & ~1U;
        if (cropX + visW > srcDesc.Width) {
            cropX = 0U;
            visW = srcDesc.Width & ~1U;
        }
        if (cropY + visH > srcDesc.Height) {
            cropY = 0U;
            visH = srcDesc.Height & ~1U;
        }
        if (visW < 2U || visH < 2U) { return false; }

        const bool isP010 = (srcDesc.Format == DXGI_FORMAT_P010);
        const bool effectiveHdr10 = isHdr10;

        std::size_t slotIdx = 0U;
        if (sink.sharedD3D11Allowed() && ensureSharedRing(visW, visH, srcDesc.Format) &&
            tryAcquireRingSlot(slotIdx)) {
            SharedRingSlot& slot = sharedRing[slotIdx];
            D3D11_BOX srcBox{};
            srcBox.left = cropX;
            srcBox.top = cropY;
            srcBox.front = 0U;
            srcBox.right = cropX + visW;
            srcBox.bottom = cropY + visH;
            srcBox.back = 1U;

            // GPU-to-GPU copy into our ring so the MFT's internal DPB surface
            // pool is released immediately after this call. IDXGIKeyedMutex::ReleaseSync
            // already issues the required GPU flush/fence across shared devices.
            d3dContext->CopySubresourceRegion(slot.texture.Get(), 0U, 0U, 0U, 0U, srcTex.Get(),
                                              subresource, &srcBox);
            const HRESULT relHr = slot.keyedMutex->ReleaseSync(1ULL);
            const HRESULT devHr = d3dDevice->GetDeviceRemovedReason();
            if (FAILED(relHr) || FAILED(devHr)) {
                deviceRemoved = true;
                return false;
            }
            lastPublishedSlot = slotIdx;

            PresentedVideoFrame presented{};
            presented.kind = PresentedVideoFrame::Kind::SharedD3D11;
            presented.frameNumber = frameNumber;
            presented.presentedUs = nowUs;
            presented.gpu.sharedHandle = slot.sharedHandle;
            presented.gpu.surfaceId = slot.surfaceId;
            presented.gpu.generation = ringGeneration;
            presented.gpu.width = visW;
            presented.gpu.height = visH;
            presented.gpu.isP010 = isP010;
            presented.gpu.isHdr10 = effectiveHdr10;
            presented.gpu.isFullRange = outputFormat.isFullRange;
            static_cast<void>(sink.publish(std::move(presented)));
            return true;
        }

        if (FAILED(d3dDevice->GetDeviceRemovedReason())) {
            deviceRemoved = true;
            return false;
        }

        // Fallback if shared NT handles are unavailable on this driver: copy
        // through a D3D11 staging texture into a pooled CpuVideoFrame.
        try {
            auto cpu = copyD3D11ToCpu(srcTex.Get(), subresource, cropX, cropY, visW, visH,
                                      srcDesc.Format, effectiveHdr10, outputFormat.isFullRange);
            if (!cpu) {
                if (FAILED(d3dDevice->GetDeviceRemovedReason())) {
                    deviceRemoved = true;
                    return false;
                }
                return true;
            }
            PresentedVideoFrame presented{};
            presented.kind = PresentedVideoFrame::Kind::CpuNv12;
            presented.frameNumber = frameNumber;
            presented.presentedUs = nowUs;
            presented.cpu = std::move(cpu);
            sink.publish(std::move(presented));
        } catch (...) { ++cpuAllocDrops; }
        return true;
    }

    void publishDecodedSample(IMFSample* sample, std::uint32_t frameNumber, std::uint64_t nowUs,
                              int hostHdrOverride, ScreenVideoSink& sink) noexcept {
        if (sample == nullptr) { return; }

        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        if (FAILED(sample->GetBufferByIndex(0UL, &buf)) || buf == nullptr) { return; }

        const bool frameHdr10 = resolveFrameHdr(frameNumber, outputFormat.isHdr10, hostHdrOverride);

        if (backend == VideoDecoderBackend::MediaFoundationD3D11) {
            if (tryPublishD3D11Frame(buf.Get(), frameNumber, nowUs, frameHdr10, sink)) { return; }
            if (deviceRemoved) { return; }
        }

        // Software MFT or non-DXGI surface: pack NV12/P010 planes into pooled CpuVideoFrame.
        try {
            Microsoft::WRL::ComPtr<IMFMediaBuffer> cpuBuf = buf;
            DWORD bufCount = 0UL;
            if (SUCCEEDED(sample->GetBufferCount(&bufCount)) && bufCount > 1UL) {
                Microsoft::WRL::ComPtr<IMFMediaBuffer> contig;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&contig)) && contig != nullptr) {
                    cpuBuf = std::move(contig);
                }
            }
            auto cpu = acquirePooledCpuFrame();
            if (!packCpuFromMfBuffer(cpuBuf.Get(), outputFormat, frameHdr10, *cpu)) { return; }
            PresentedVideoFrame presented{};
            presented.kind = PresentedVideoFrame::Kind::CpuNv12;
            presented.frameNumber = frameNumber;
            presented.presentedUs = nowUs;
            presented.cpu = std::move(cpu);
            sink.publish(std::move(presented));
        } catch (...) { ++cpuAllocDrops; }
    }
#endif
};

bool ScreenVideoDecoder::supportsHevc() noexcept {
#ifdef _WIN32
    return cachedHevcBackend().has_value();
#else
    return false;
#endif
}

bool ScreenVideoDecoder::supportsHevcMain10() noexcept {
#ifdef _WIN32
    return cachedHevcMain10Supported();
#else
    return false;
#endif
}

bool ScreenVideoDecoder::supportsAv1() noexcept {
#ifdef _WIN32
    return cachedAv1Backend().has_value();
#else
    return false;
#endif
}

bool ScreenVideoDecoder::supportsAv1Main10() noexcept {
#ifdef _WIN32
    return cachedAv1Main10Supported();
#else
    return false;
#endif
}

bool ScreenVideoDecoder::supportsYuv444() noexcept {
    // ScreenVideoDecoder negotiates NV12/P010 (4:2:0) output surfaces and
    // ScreenVideoItem / screen_nv12.frag only render 4:2:0 planes. Keep 4:4:4
    // disabled until end-to-end 4:4:4 decode and rendering are implemented so
    // neither Satellite nor Moonlight RTSP negotiates an unrenderable bitstream.
    return false;
}

DisplayHdrCapabilities probeDisplayHdr10(void* hwnd) noexcept {
    DisplayHdrCapabilities caps{};
#ifdef _WIN32
    const MfRuntime& rt = mfRuntime();
    if (rt.createDxgiFactory1 == nullptr) { return caps; }

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(rt.createDxgiFactory1(IID_PPV_ARGS(&factory))) || factory == nullptr) {
        return caps;
    }

    HMONITOR targetMon = nullptr;
    if (hwnd != nullptr) {
        targetMon = ::MonitorFromWindow(static_cast<HWND>(hwnd), MONITOR_DEFAULTTONEAREST);
    } else {
        targetMon = ::MonitorFromPoint(POINT{0L, 0L}, MONITOR_DEFAULTTOPRIMARY);
    }

    bool matchedFirst = false;
    for (UINT a = 0U;; ++a) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND || adapter == nullptr) {
            break;
        }
        for (UINT o = 0U;; ++o) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND || output == nullptr) {
                break;
            }
            Microsoft::WRL::ComPtr<IDXGIOutput6> output6;
            if (FAILED(output.As(&output6)) || output6 == nullptr) { continue; }
            DXGI_OUTPUT_DESC1 desc1{};
            if (FAILED(output6->GetDesc1(&desc1))) { continue; }
            const bool isTarget = (targetMon != nullptr && desc1.Monitor == targetMon);
            if (!isTarget && matchedFirst) { continue; }
            matchedFirst = true;
            caps.hdrActive = (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
            if (caps.hdrActive && desc1.MaxLuminance > 0.0F && desc1.MaxLuminance < 100000.0F) {
                caps.maxLuminanceNits = static_cast<int>(std::lround(desc1.MaxLuminance));
            } else {
                caps.maxLuminanceNits = 0;
            }
            if (isTarget) { return caps; }
        }
    }
#else
    static_cast<void>(hwnd);
#endif
    return caps;
}

OpenedVideoDecoders probeVideoDecoders() noexcept {
    OpenedVideoDecoders opened;
#ifdef _WIN32
    opened.av1 = cachedAv1Backend();
    opened.hevc = cachedHevcBackend();
    opened.h264 = probeCodecBackend(CodecKind::H264);
    opened.av1Main10 = cachedAv1Main10Supported();
    opened.hevcMain10 = cachedHevcMain10Supported();
#endif
    return opened;
}

std::vector<models::ViewerVideoDto> viewerVideoCapabilities(const OpenedVideoDecoders& opened) {
    std::vector<models::ViewerVideoDto> out;
    const auto appendIfOpened = [&](const char* name, std::optional<VideoDecoderBackend> found,
                                    bool hdr10Capable) {
        if (!found.has_value()) { return; }
        const bool hw = *found == VideoDecoderBackend::MediaFoundationD3D11;
        models::ViewerVideoDto cap;
        cap.codec = QString::fromLatin1(name);
        cap.maxWidth = hw ? kHwMaxWidth : kSwMaxWidth;
        cap.maxHeight = hw ? kHwMaxHeight : kSwMaxHeight;
        cap.maxFps = hw ? kHwMaxFps : kSwMaxFps;
        cap.hdr10 = hw && hdr10Capable;
        out.push_back(std::move(cap));
    };
    appendIfOpened("av1", opened.av1, opened.av1Main10);
    appendIfOpened("hevc", opened.hevc, opened.hevcMain10);
    appendIfOpened("h264", opened.h264, false);
    return out;
}

ScreenVideoDecoder::ScreenVideoDecoder(std::string codec, dish::screen::DecoderLink& link,
                                       dish::screen::ViewerCounters& counters,
                                       const dish::screen::StreamClock& clock,
                                       ScreenVideoSink& sink, VideoDecoderLadder& ladder,
                                       bool initialHdr10)
    : codec_(std::move(codec)), initialHdr10_(initialHdr10), link_(link), counters_(counters),
      clock_(clock), sink_(sink), ladder_(ladder), session_(std::make_unique<CodecSession>()),
      wake_(std::make_shared<dish::thread::WorkerWake>()) {}

ScreenVideoDecoder::~ScreenVideoDecoder() { stop(); }

void ScreenVideoDecoder::start(void* laneContext, void (*laneHasNews)(void* laneContext)) {
    laneContext_ = laneContext;
    laneHasNews_ = laneHasNews;
    stopping_.store(false, std::memory_order_release);
    thread_ = std::thread([this] { run(); });
}

void ScreenVideoDecoder::stop() {
    stopping_.store(true, std::memory_order_seq_cst);
    wake();
    if (thread_.joinable()) { thread_.join(); }
}

bool ScreenVideoDecoder::hasWork() const noexcept {
    if (stopping_.load(std::memory_order_seq_cst)) { return true; }
    if (running_ && session_->isAsync) {
        if (session_->hasAsyncError() || session_->hasAsyncOutput()) { return true; }
        return !link_.ready.empty() && session_->hasAsyncNeedInput();
    }
    return !link_.ready.empty();
}

std::uint32_t ScreenVideoDecoder::sleepMs() const noexcept {
    const std::uint64_t next =
        running_ ? session_->load.nextUs() : (!isSpent() ? startAtUs_ : UINT64_MAX);
    const std::uint64_t now = clock_.nowUs();
    const std::uint64_t left = next > now ? ((next - now) / kUsPerMs) + 1ULL : 1ULL;
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(left, static_cast<std::uint64_t>(kLongSleepMs)));
}

void ScreenVideoDecoder::run() noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaDecode);
    const ScopedThreadPriority priority(thread::ThreadRole::MediaDecode);
#ifdef _WIN32
    const ScopedComMf comMf;
#endif
    life_ = link_.life.load(std::memory_order_relaxed);
    counters_.decoderSpent.store(isSpent(), std::memory_order_release);

    while (!stopping_.load(std::memory_order_seq_cst)) {
        if (running_ && session_->load.hasStopped(clock_.nowUs())) { endRun(Ending::Stopped); }
        while (!running_ && !isSpent() && clock_.nowUs() >= startAtUs_) {
            bool opened = false;
            try {
                opened = openStep(ladder_.step);
            } catch (...) { opened = false; }
            if (opened) {
                running_ = true;
                startedUs_ = clock_.nowUs();
                counters_.decoderRunning.store(true, std::memory_order_relaxed);
                publishKeyframeReadiness();
            } else {
                closeSession();
                stepDown();
                scheduleRestartPause();
                publishKeyframeReadiness();
            }
        }
        if (!running_) {
            discardAllReady();
        } else {
            if (session_->isAsync) {
                if (session_->hasAsyncError()) {
                    endRun(Ending::Failed);
                } else {
                    drainDecodedFrames();
                    if (running_) { feedReadyFrames(); }
                }
            } else {
                feedReadyFrames();
            }
            if (running_) {
                session_->load.judge(link_.ready.depth(), clock_.nowUs());
                if (publishLoadState() && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
            }
        }
        wake_->sleepUnlessFor([this] { return hasWork(); }, sleepMs());
    }

    closeSession();
    sink_.clear();
}

bool ScreenVideoDecoder::openStep(std::uint32_t step) {
    closeSession();
#ifdef _WIN32
    const CodecKind codecKind = codecKindFromName(codec_);
    if (codecKind == CodecKind::Unknown || !mfRuntime().mfAvailable()) { return false; }

    const VideoDecoderBackend backend = backendForStep(step);
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiManager;
    if (backend == VideoDecoderBackend::MediaFoundationD3D11) {
        if (!createVideoD3D11Device(device, context, dxgiManager)) { return false; }
        if (!d3d11DeviceSupportsCodec(device.Get(), codecKind)) { return false; }
    }

    OpenedMft opened{};
    if (!openMediaFoundationMft(codecKind, dxgiManager.Get(), initialHdr10_, opened)) {
        return false;
    }

    session_->backend = backend;
    session_->codecKind = codecKind;
    session_->hdrTracker.reset(initialHdr10_);
    session_->d3dDevice = std::move(device);
    session_->d3dContext = std::move(context);
    session_->dxgiManager = std::move(dxgiManager);
    session_->mftActivate = std::move(opened.activate);
    session_->mft = std::move(opened.mft);
    session_->eventGen = std::move(opened.eventGen);
    session_->inputStreamId = opened.inputStreamId;
    session_->outputStreamId = opened.outputStreamId;
    session_->outputFormat = opened.outputFormat;
    session_->isAsync = opened.isAsync;

    if (session_->isAsync) {
        auto state = std::make_shared<AsyncEventState>(wake_);
        auto* rawCb = new (std::nothrow) AsyncEventCallback(state, session_->eventGen);
        if (rawCb == nullptr) {
            closeSession();
            return false;
        }
        Microsoft::WRL::ComPtr<AsyncEventCallback> cb;
        cb.Attach(rawCb);
        if (FAILED(session_->eventGen->BeginGetEvent(cb.Get(), nullptr))) {
            cb->stopGenerator();
            closeSession();
            return false;
        }
        session_->asyncState = std::move(state);
        session_->asyncCallback = std::move(cb);
    }

    activeBackend_.store(backend, std::memory_order_release);
    qCInfo(lcScreenDecoder) << "opened" << codec_.c_str() << "decoder on backend"
                            << videoDecoderBackendName(backend)
                            << (session_->isAsync ? "(async MFT)" : "(sync MFT)");
    return true;
#else
    static_cast<void>(step);
    return false;
#endif
}

void ScreenVideoDecoder::closeSession() noexcept {
    session_->close();
    running_ = false;
    counters_.decoderRunning.store(false, std::memory_order_relaxed);
    if (publishLoadState() && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
}

void ScreenVideoDecoder::feedReadyFrames() noexcept {
#ifdef _WIN32
    const MfRuntime& rt = mfRuntime();
    if (!rt.mfAvailable() || session_->mft == nullptr) { return; }

    dish::screen::ReadyFrame ready;
    while (running_) {
        if (session_->isAsync && !session_->hasAsyncNeedInput()) { break; }
        if (!link_.ready.tryPop(ready)) { break; }
        if (ready.life != life_) {
            link_.givenBack.tryPush(ready.slot);
            continue;
        }
        if (session_->isAsync && !session_->consumeAsyncNeedInput()) {
            link_.givenBack.tryPush(ready.slot);
            break;
        }

        Microsoft::WRL::ComPtr<IMFSample> inSample;
        bool builtOk = false;
        static_assert(sizeof(ready.len) <= sizeof(DWORD),
                      "ReadyFrame::len must fit in Media Foundation DWORD length");
        if (ready.bytes != nullptr && ready.len > 0U) {
            const auto cbLen = static_cast<DWORD>(ready.len);
            Microsoft::WRL::ComPtr<IMFMediaBuffer> inBuf;
            if (session_->acquireInputSample(rt, cbLen, inSample, inBuf) && inSample != nullptr &&
                inBuf != nullptr) {
                BYTE* dst = nullptr;
                if (SUCCEEDED(inBuf->Lock(&dst, nullptr, nullptr)) && dst != nullptr) {
                    std::memcpy(dst, ready.bytes, ready.len);
                    inBuf->Unlock();
                    if (SUCCEEDED(inBuf->SetCurrentLength(cbLen))) {
                        const std::uint32_t fps = targetFps_.load(std::memory_order_acquire);
                        const auto dur100ns =
                            static_cast<LONGLONG>(ScreenVideoDecoder::frameDuration100ns(fps));
                        const auto pts100ns =
                            static_cast<LONGLONG>(session_->recordInputPts(ready.frame, fps));
                        inSample->SetSampleTime(pts100ns);
                        inSample->SetSampleDuration(dur100ns);
                        // Use wire-flagged keyframe bit directly in O(1) instead of scanning
                        // every P-frame Annex-B NAL unit on MediaDecode.
                        inSample->SetUINT32(kMfSampleExtensionCleanPoint, ready.keyframe ? 1U : 0U);
                        builtOk = true;
                    }
                }
            }
        }
        link_.givenBack.tryPush(ready.slot);
        isOwed_ = true;
        session_->lastFedFrameNum = ready.frame;
        session_->recordFrameHdr(ready.frame, ready.hdr10);
        session_->load.given(ready.frame, clock_.nowUs());

        if (!builtOk) {
            endRun(Ending::Failed);
            return;
        }

        HRESULT hr = session_->mft->ProcessInput(session_->inputStreamId, inSample.Get(), 0UL);
        if (!session_->isAsync && hr == MF_E_NOTACCEPTING) {
            drainDecodedFrames();
            if (!running_) { return; }
            hr = session_->mft->ProcessInput(session_->inputStreamId, inSample.Get(), 0UL);
        }
        if (FAILED(hr)) {
            const bool tdr = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
                             (session_->d3dDevice != nullptr &&
                              FAILED(session_->d3dDevice->GetDeviceRemovedReason()));
            endRun(tdr ? Ending::DeviceRemoved : Ending::Failed);
            return;
        }

        if (!session_->isAsync) { drainDecodedFrames(); }
    }
#endif
}

void ScreenVideoDecoder::drainDecodedFrames() noexcept {
#ifdef _WIN32
    if (session_->mft == nullptr) { return; }

    bool notifyLane = false;
    bool hasLatest = false;
    std::uint32_t latestFrameNum = 0U;
    std::uint64_t latestNowUs = 0U;
    Microsoft::WRL::ComPtr<IMFSample> latestSample;

    while (running_) {
        if (session_->isAsync && !session_->consumeAsyncHaveOutput()) { break; }

        MFT_OUTPUT_DATA_BUFFER outBuf{};
        outBuf.dwStreamID = session_->outputStreamId;
        const bool mftProvides = session_->outputFormat.mftProvidesSamples;
        if (!mftProvides) {
            outBuf.pSample = session_->acquireCallerOutputSample();
            if (outBuf.pSample == nullptr) {
                latestSample.Reset();
                endRun(Ending::Failed);
                return;
            }
        }

        DWORD status = 0UL;
        const HRESULT hr = session_->mft->ProcessOutput(0UL, 1UL, &outBuf, &status);
        if (outBuf.pEvents != nullptr) {
            outBuf.pEvents->Release();
            outBuf.pEvents = nullptr;
        }

        const bool formatChanged =
            hr == MF_E_TRANSFORM_STREAM_CHANGE ||
            (static_cast<std::uint32_t>(outBuf.dwStatus) &
             static_cast<std::uint32_t>(MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE)) != 0U;

        if (formatChanged) {
            if (mftProvides && outBuf.pSample != nullptr) {
                outBuf.pSample->Release();
                outBuf.pSample = nullptr;
            }
            // Publish and release any pending sample from the prior format
            // before SetOutputType reconfigures the MFT's surface pool.
            if (hasLatest && latestSample != nullptr) {
                session_->publishDecodedSample(latestSample.Get(), latestFrameNum, latestNowUs,
                                               hostHdr10Override_.load(std::memory_order_acquire),
                                               sink_);
                latestSample.Reset();
                hasLatest = false;
                session_->load.left(latestFrameNum);
                session_->load.judge(link_.ready.depth(), latestNowUs);
                notifyLane = notifyLane || publishLoadState() || session_->load.isBehind();
                link_.decoded.tryPush(
                    dish::screen::DecodedFrame{latestFrameNum, latestNowUs, true});
            }
            const bool wantP010 =
                session_->preferHdr10(hostHdr10Override_.load(std::memory_order_acquire));
            if (!negotiateMftOutputType(session_->mft.Get(), session_->outputStreamId, wantP010,
                                        session_->outputFormat)) {
                latestSample.Reset();
                endRun(Ending::Failed);
                return;
            }
            continue;
        }

        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (mftProvides && outBuf.pSample != nullptr) {
                outBuf.pSample->Release();
                outBuf.pSample = nullptr;
            }
            break;
        }

        if (FAILED(hr)) {
            if (mftProvides && outBuf.pSample != nullptr) {
                outBuf.pSample->Release();
                outBuf.pSample = nullptr;
            }
            latestSample.Reset();
            const bool tdr = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
                             (session_->d3dDevice != nullptr &&
                              FAILED(session_->d3dDevice->GetDeviceRemovedReason()));
            endRun(tdr ? Ending::DeviceRemoved : Ending::Failed);
            return;
        }

        Microsoft::WRL::ComPtr<IMFSample> currentSample;
        if (mftProvides) {
            currentSample.Attach(outBuf.pSample);
        } else {
            currentSample = outBuf.pSample;
        }
        if (currentSample == nullptr) { continue; }

        const std::uint64_t nowUs = clock_.nowUs();
        LONGLONG sampleTime = -1LL;
        std::uint32_t frameNum = session_->lastFedFrameNum;
        if (SUCCEEDED(currentSample->GetSampleTime(&sampleTime)) && sampleTime >= 0LL) {
            frameNum = session_->lookupFrameForPts(static_cast<std::int64_t>(sampleTime), frameNum);
        }

        if (hasLatest) {
            // A newer picture already emerged from the decoder; retire the
            // earlier one unshown and release its MFT surface immediately.
            latestSample.Reset();
            session_->load.left(latestFrameNum);
            link_.decoded.tryPush(dish::screen::DecodedFrame{latestFrameNum, latestNowUs, false});
        }
        latestSample = std::move(currentSample);
        hasLatest = true;
        latestFrameNum = frameNum;
        latestNowUs = nowUs;
    }

    if (hasLatest && latestSample != nullptr) {
        session_->publishDecodedSample(latestSample.Get(), latestFrameNum, latestNowUs,
                                       hostHdr10Override_.load(std::memory_order_acquire), sink_);
        // Release MFT output sample immediately after GPU-to-GPU copy or CPU
        // pack so the decoder's DPB pool is never held across frames.
        latestSample.Reset();
        if (session_->deviceRemoved) {
            endRun(Ending::DeviceRemoved);
            return;
        }

        session_->load.left(latestFrameNum);
        session_->load.judge(link_.ready.depth(), latestNowUs);
        notifyLane = notifyLane || publishLoadState() || session_->load.isBehind();
        link_.decoded.tryPush(dish::screen::DecodedFrame{latestFrameNum, latestNowUs, true});
    }

    if (notifyLane && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
#endif
}

void ScreenVideoDecoder::discardAllReady() noexcept {
    dish::screen::ReadyFrame ready;
    while (link_.ready.tryPop(ready)) {
        if (ready.life == life_) { isOwed_ = true; }
        link_.givenBack.tryPush(ready.slot);
    }
    if (isOwed_) { raiseLife(); }
}

void ScreenVideoDecoder::endRun(Ending ending) noexcept {
    const bool showed = session_->load.returnsPictures();
    const bool wasShort = (clock_.nowUs() - startedUs_) < kShortRunUs;
    closeSession();
    if (showed && !wasShort) {
        tdrRecoveryAttempts_ = 0U;
        pauseUs_ = 0U;
    }
    if (ending == Ending::DeviceRemoved && ladder_.step == 0U &&
        tdrRecoveryAttempts_ < kMaxTdrRecoveries) {
        // Recreate ID3D11Device + IMFDXGIDeviceManager + shared ring after a
        // GPU driver TDR before stepping down to MediaFoundationSoftware.
        ++tdrRecoveryAttempts_;
        ladder_.shortRuns = 0U;
        pauseUs_ = kFirstPauseUs;
        scheduleRestartPause();
        publishKeyframeReadiness();
        raiseLife();
        return;
    }
    ladder_.shortRuns = wasShort ? (ladder_.shortRuns + 1U) : 0U;
    if (ending == Ending::Stopped || ending == Ending::DeviceRemoved || !showed ||
        ladder_.shortRuns >= kMostShortRuns) {
        stepDown();
    }
    scheduleRestartPause();
    publishKeyframeReadiness();
    raiseLife();
}

void ScreenVideoDecoder::stepDown() noexcept {
    ++ladder_.step;
    ladder_.shortRuns = 0U;
    counters_.decoderSpent.store(isSpent(), std::memory_order_release);
}

void ScreenVideoDecoder::scheduleRestartPause() noexcept {
    startAtUs_ = clock_.nowUs() + pauseUs_;
    pauseUs_ =
        pauseUs_ == 0U ? kFirstPauseUs : std::min(pauseUs_ * std::uint64_t{2}, kLongestPauseUs);
}

void ScreenVideoDecoder::raiseLife() noexcept {
    isOwed_ = false;
    ++life_;
    link_.life.store(life_, std::memory_order_release);
    if (laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
}

void ScreenVideoDecoder::publishKeyframeReadiness() noexcept {
    const bool helps = !isSpent() && (running_ || startAtUs_ <= clock_.nowUs());
    if (helps == link_.takesKeyframe.load(std::memory_order_relaxed)) { return; }
    link_.takesKeyframe.store(helps, std::memory_order_release);
    if (helps && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
}

bool ScreenVideoDecoder::publishLoadState() noexcept {
    const bool behind = session_->load.isBehind();
    const std::uint16_t decode10us = session_->load.decode10us(clock_.nowUs());
    link_.decode10us.store(decode10us, std::memory_order_relaxed);
    if (behind == link_.behind.load(std::memory_order_relaxed)) { return false; }
    link_.behind.store(behind, std::memory_order_release);
    return true;
}

} // namespace dish::source::screen
