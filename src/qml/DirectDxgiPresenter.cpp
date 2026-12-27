// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/DirectDxgiPresenter.h"

#include "core/screen/AspectFit.h"
#include "core/thread/WorkerWake.h"
#include "source/system/ThreadPriority.h"

#include <QQuickWindow>
#include <QSGRendererInterface>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>
#endif

namespace dish::qml {

namespace {

#ifdef _WIN32
using D3D11CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                             const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                             D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
using CreateDxgiFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);

template <typename Fn> Fn loadProc(HMODULE mod, const char* name) noexcept {
    if (mod == nullptr || name == nullptr) { return nullptr; }
    const FARPROC raw = ::GetProcAddress(mod, name);
    if (raw == nullptr) { return nullptr; }
    Fn fn = nullptr;
    std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
    return fn;
}

struct DxgiRuntime {
    HMODULE d3d11Mod = nullptr;
    HMODULE dxgiMod = nullptr;
    D3D11CreateDeviceFn createDevice = nullptr;
    CreateDxgiFactory2Fn createFactory2 = nullptr;

    DxgiRuntime() noexcept {
        d3d11Mod = ::LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (d3d11Mod != nullptr) {
            createDevice = loadProc<D3D11CreateDeviceFn>(d3d11Mod, "D3D11CreateDevice");
        }
        dxgiMod = ::LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dxgiMod != nullptr) {
            createFactory2 = loadProc<CreateDxgiFactory2Fn>(dxgiMod, "CreateDXGIFactory2");
        }
    }

    bool ok() const noexcept { return createDevice != nullptr && createFactory2 != nullptr; }
};

const DxgiRuntime& dxgiRuntime() noexcept {
    static const DxgiRuntime kRuntime;
    return kRuntime;
}

constexpr wchar_t kChildClassName[] = L"DishDirectDxgiHostClass";

LRESULT CALLBACK childWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) { return 1; }
    if (msg == WM_NCHITTEST) { return HTTRANSPARENT; }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

bool ensureChildWindowClass() noexcept {
    static const bool kRegistered = []() noexcept {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = &childWndProc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kChildClassName;
        return ::RegisterClassExW(&wc) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    return kRegistered;
}

bool isDeviceLostHr(HRESULT hr) noexcept {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
}
#endif

} // namespace

bool configureQtD3D11LowLatency(QQuickWindow* window) noexcept {
#ifdef _WIN32
    if (window == nullptr) { return false; }
    QSGRendererInterface* rif = window->rendererInterface();
    if (rif == nullptr || rif->graphicsApi() != QSGRendererInterface::Direct3D11) { return false; }
    auto* device =
        static_cast<ID3D11Device*>(rif->getResource(window, QSGRendererInterface::DeviceResource));
    if (device == nullptr) { return false; }

    Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDev;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDev))) && dxgiDev != nullptr) {
        return SUCCEEDED(dxgiDev->SetMaximumFrameLatency(1U));
    }
    return false;
#else
    static_cast<void>(window);
    return false;
#endif
}

struct DirectDxgiPresenter::Impl {
    // Shared lock-free handoff state between GUI/MediaDecode and presentThread_.
    dish::thread::WorkerWake wake;
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> inConsumerSection{false};
    std::atomic<source::screen::ScreenVideoSink*> sink{nullptr};
    std::atomic<int> boundsW{0};
    std::atomic<int> boundsH{0};

    // Single-slot lock-free fallback frame handoff (written on presentThread_
    // before active_ = false & fallbackPending_ = true, read on QRhi thread).
    source::screen::PresentedVideoFrame fallbackFrame{};
    std::uint64_t fallbackSerial = 0U;
    std::atomic<bool> fallbackPending{false};

    MetadataCallback onMetadata;
    FallbackCallback onFallback;
    std::atomic<std::uint64_t> callbackErrors{0ULL};

    // Metadata deduplication owned exclusively by presentThread_.
    bool metaNotified = false;
    bool metaHasFrame = false;
    int metaWidth = 0;
    int metaHeight = 0;
    bool metaHdr10 = false;

    std::thread presentThread;

#ifdef _WIN32
    struct CachedSurface {
        std::uint64_t surfaceId = 0U;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
        Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> inputView;
        std::uint32_t width = 0U;
        std::uint32_t height = 0U;
        bool isP010 = false;
    };

    struct CachedOutputView {
        ID3D11Texture2D* backBuffer = nullptr;
        Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> view;
    };

    static constexpr std::size_t kMaxCachedSurfaces = 16U;
    static constexpr std::size_t kMaxCachedOutputViews = 4U;

    HWND parentHwnd = nullptr;
    HWND childHwnd = nullptr;
    std::atomic<bool> childVisible{false};

    // ALL D3D11/DXGI COM resources below are created, used, and destroyed
    // strictly on presentThread_ (single-thread ownership).
    Microsoft::WRL::ComPtr<IDXGIFactory5> factory;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11Device1> device1;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> videoContext;
    Microsoft::WRL::ComPtr<ID3D11VideoContext1> videoContext1;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> vpEnum;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> vp;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain;
    Microsoft::WRL::ComPtr<IDXGISwapChain4> swapChain4;
    HANDLE frameWaitable = nullptr;

    std::uint32_t swapW = 0U;
    std::uint32_t swapH = 0U;
    bool swapHdr10 = false;
    bool swapTearing = false;
    std::uint64_t lastHdrMetaEpoch = 0ULL;
    bool hasLastHdrMetaEpoch = false;
    bool lastHdrMetaApplied = false;
    std::uint32_t vpSrcW = 0U;
    std::uint32_t vpSrcH = 0U;
    std::uint32_t vpDstW = 0U;
    std::uint32_t vpDstH = 0U;
    std::uint64_t cachedGeneration = 0U;
    std::array<CachedSurface, kMaxCachedSurfaces> surfaceCache{};
    std::size_t surfaceCount = 0U;
    std::array<CachedOutputView, kMaxCachedOutputViews> outputViewCache{};
    std::size_t outputViewCount = 0U;

    void clearSurfaceCache() noexcept {
        for (std::size_t i = 0U; i < surfaceCount; ++i) { surfaceCache[i] = CachedSurface{}; }
        surfaceCount = 0U;
    }

    void clearOutputViewCache() noexcept {
        for (std::size_t i = 0U; i < outputViewCount; ++i) {
            outputViewCache[i] = CachedOutputView{};
        }
        outputViewCount = 0U;
    }

    void resetVideoProcessor() noexcept {
        clearSurfaceCache();
        clearOutputViewCache();
        vp.Reset();
        vpEnum.Reset();
        vpSrcW = 0U;
        vpSrcH = 0U;
        vpDstW = 0U;
        vpDstH = 0U;
    }

    void resetSwapChain() noexcept {
        clearOutputViewCache();
        if (frameWaitable != nullptr) {
            ::CloseHandle(frameWaitable);
            frameWaitable = nullptr;
        }
        swapChain4.Reset();
        swapChain.Reset();
        swapW = 0U;
        swapH = 0U;
        swapHdr10 = false;
        lastHdrMetaEpoch = 0ULL;
        hasLastHdrMetaEpoch = false;
        lastHdrMetaApplied = false;
    }

    void resetAllD3D11() noexcept {
        resetVideoProcessor();
        resetSwapChain();
        videoContext1.Reset();
        videoContext.Reset();
        videoDevice.Reset();
        device1.Reset();
        context.Reset();
        device.Reset();
        factory.Reset();
    }

    bool initDeviceOnThread(std::atomic<bool>& tearingSupportedOut) noexcept {
        if (device != nullptr) {
            tearingSupportedOut.store(swapTearing, std::memory_order_release);
            return true;
        }
        const DxgiRuntime& rt = dxgiRuntime();
        if (!rt.ok()) { return false; }

        if (FAILED(rt.createFactory2(0U, IID_PPV_ARGS(&factory))) || factory == nullptr) {
            return false;
        }
        BOOL allowTearing = FALSE;
        if (SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                   &allowTearing, sizeof(allowTearing)))) {
            swapTearing = (allowTearing == TRUE);
        }
        tearingSupportedOut.store(swapTearing, std::memory_order_release);

        constexpr std::array<D3D_FEATURE_LEVEL, 2> kLevels{D3D_FEATURE_LEVEL_11_1,
                                                           D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(rt.createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   static_cast<UINT>(D3D11_CREATE_DEVICE_BGRA_SUPPORT) |
                                       static_cast<UINT>(D3D11_CREATE_DEVICE_VIDEO_SUPPORT),
                                   kLevels.data(), static_cast<UINT>(kLevels.size()),
                                   D3D11_SDK_VERSION, &device, &chosen, &context)) ||
            device == nullptr || context == nullptr) {
            resetAllD3D11();
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D10Multithread> multithread;
        if (SUCCEEDED(device.As(&multithread)) && multithread != nullptr) {
            multithread->SetMultithreadProtected(TRUE);
        }
        if (FAILED(device.As(&device1)) || FAILED(device.As(&videoDevice)) ||
            FAILED(context.As(&videoContext))) {
            resetAllD3D11();
            return false;
        }
        // Optional ID3D11VideoContext1 (Windows 10+) for explicit HDR10/SDR color spaces.
        static_cast<void>(context.As(&videoContext1));

        Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDev;
        if (SUCCEEDED(device.As(&dxgiDev)) && dxgiDev != nullptr) {
            dxgiDev->SetMaximumFrameLatency(1U);
        }
        return true;
    }

    bool ensureSwapChainOnThread(std::uint32_t width, std::uint32_t height, bool hdr10) noexcept {
        if (childHwnd == nullptr || device == nullptr || factory == nullptr || width < 2U ||
            height < 2U) {
            return false;
        }
        const DXGI_FORMAT fmt = hdr10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        const UINT flags =
            static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) |
            (swapTearing ? static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0U);

        if (swapChain != nullptr && swapHdr10 == hdr10) {
            if (swapW == width && swapH == height) { return true; }
            clearOutputViewCache();
            const HRESULT resizeHr = swapChain->ResizeBuffers(2U, width, height, fmt, flags);
            if (SUCCEEDED(resizeHr)) {
                swapW = width;
                swapH = height;
                return true;
            }
            if (isDeviceLostHr(resizeHr)) {
                resetAllD3D11();
                return false;
            }
            resetSwapChain();
        } else if (swapChain != nullptr) {
            resetSwapChain();
        }

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = fmt;
        desc.SampleDesc.Count = 1U;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2U;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = flags;

        Microsoft::WRL::ComPtr<IDXGISwapChain1> sc1;
        const HRESULT scHr =
            factory->CreateSwapChainForHwnd(device.Get(), childHwnd, &desc, nullptr, nullptr, &sc1);
        if (FAILED(scHr) || sc1 == nullptr) {
            if (isDeviceLostHr(scHr)) { resetAllD3D11(); }
            return false;
        }
        factory->MakeWindowAssociation(childHwnd, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(sc1.As(&swapChain)) || swapChain == nullptr) { return false; }
        static_cast<void>(swapChain.As(&swapChain4));

        swapChain->SetMaximumFrameLatency(1U);
        frameWaitable = swapChain->GetFrameLatencyWaitableObject();
        swapChain->SetColorSpace1(hdr10 ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
                                        : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        if (!hdr10 && swapChain4 != nullptr) {
            swapChain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_NONE, 0U, nullptr);
        }
        swapW = width;
        swapH = height;
        swapHdr10 = hdr10;
        lastHdrMetaEpoch = 0ULL;
        hasLastHdrMetaEpoch = false;
        lastHdrMetaApplied = false;
        return true;
    }

    void syncHdrMetadataOnThread(const source::screen::ScreenVideoSink* videoSink,
                                 bool useHdr10) noexcept {
        if (swapChain4 == nullptr) { return; }
        if (!useHdr10) {
            if (lastHdrMetaApplied) {
                swapChain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_NONE, 0U, nullptr);
                lastHdrMetaApplied = false;
                lastHdrMetaEpoch = 0ULL;
                hasLastHdrMetaEpoch = false;
            }
            return;
        }
        if (videoSink == nullptr) { return; }
        const std::uint64_t currentEpoch =
            static_cast<std::uint64_t>(videoSink->hdrMetadataEpoch());
        if (hasLastHdrMetaEpoch && currentEpoch == lastHdrMetaEpoch) { return; }

        dish::screen::Hdr10MasteringMetadata meta{};
        std::uint64_t readEpoch = 0ULL;
        if (!videoSink->tryReadHdrMetadata(meta, readEpoch)) {
            // Writer contended the seqlock: do not advance lastHdrMetaEpoch so
            // the next frame retries cleanly with an atomic snapshot.
            return;
        }
        if (hasLastHdrMetaEpoch && readEpoch == lastHdrMetaEpoch) { return; }
        if (meta.valid) {
            DXGI_HDR_METADATA_HDR10 dxgiMeta{};
            dxgiMeta.RedPrimary[0] = meta.redPrimaryX;
            dxgiMeta.RedPrimary[1] = meta.redPrimaryY;
            dxgiMeta.GreenPrimary[0] = meta.greenPrimaryX;
            dxgiMeta.GreenPrimary[1] = meta.greenPrimaryY;
            dxgiMeta.BluePrimary[0] = meta.bluePrimaryX;
            dxgiMeta.BluePrimary[1] = meta.bluePrimaryY;
            dxgiMeta.WhitePoint[0] = meta.whitePointX;
            dxgiMeta.WhitePoint[1] = meta.whitePointY;
            dxgiMeta.MaxMasteringLuminance = static_cast<UINT>(meta.maxDisplayLuminance);
            dxgiMeta.MinMasteringLuminance = static_cast<UINT>(meta.minDisplayLuminance);
            dxgiMeta.MaxContentLightLevel = meta.maxContentLightLevel;
            dxgiMeta.MaxFrameAverageLightLevel = meta.maxFrameAverageLightLevel;
            swapChain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(dxgiMeta), &dxgiMeta);
            lastHdrMetaApplied = true;
        } else if (lastHdrMetaApplied) {
            swapChain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_NONE, 0U, nullptr);
            lastHdrMetaApplied = false;
        }
        lastHdrMetaEpoch = readEpoch;
        hasLastHdrMetaEpoch = true;
    }

    bool ensureVideoProcessorOnThread(std::uint32_t srcW, std::uint32_t srcH, std::uint32_t dstW,
                                      std::uint32_t dstH) noexcept {
        if (vp != nullptr && vpSrcW == srcW && vpSrcH == srcH && vpDstW == dstW && vpDstH == dstH) {
            return true;
        }
        resetVideoProcessor();
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        desc.InputWidth = srcW;
        desc.InputHeight = srcH;
        desc.OutputWidth = dstW;
        desc.OutputHeight = dstH;
        desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (FAILED(videoDevice->CreateVideoProcessorEnumerator(&desc, &vpEnum)) ||
            vpEnum == nullptr) {
            return false;
        }
        if (FAILED(videoDevice->CreateVideoProcessor(vpEnum.Get(), 0U, &vp)) || vp == nullptr) {
            vpEnum.Reset();
            return false;
        }
        vpSrcW = srcW;
        vpSrcH = srcH;
        vpDstW = dstW;
        vpDstH = dstH;
        return true;
    }

    CachedSurface* openSurfaceOnThread(const source::screen::SharedVideoSurface& surface) noexcept {
        if (surface.sharedNtHandle() == nullptr || device1 == nullptr || vpEnum == nullptr) {
            return nullptr;
        }
        if (surface.generation != cachedGeneration) {
            clearSurfaceCache();
            cachedGeneration = surface.generation;
        }
        for (std::size_t i = 0U; i < surfaceCount; ++i) {
            if (surfaceCache[i].surfaceId == surface.surfaceId) { return &surfaceCache[i]; }
        }

        CachedSurface entry{};
        entry.surfaceId = surface.surfaceId;
        entry.width = surface.width;
        entry.height = surface.height;
        entry.isP010 = surface.isP010;
        const HRESULT openHr = device1->OpenSharedResource1(
            static_cast<HANDLE>(surface.sharedNtHandle()), IID_PPV_ARGS(&entry.texture));
        if (FAILED(openHr) || entry.texture == nullptr) {
            if (isDeviceLostHr(openHr)) { resetAllD3D11(); }
            return nullptr;
        }
        if (FAILED(entry.texture.As(&entry.keyedMutex)) || entry.keyedMutex == nullptr) {
            return nullptr;
        }
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inDesc{};
        inDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inDesc.Texture2D.MipSlice = 0U;
        if (FAILED(videoDevice->CreateVideoProcessorInputView(entry.texture.Get(), vpEnum.Get(),
                                                              &inDesc, &entry.inputView)) ||
            entry.inputView == nullptr) {
            return nullptr;
        }
        const std::size_t slot =
            (surfaceCount < kMaxCachedSurfaces)
                ? surfaceCount++
                : (static_cast<std::size_t>(surface.surfaceId) % kMaxCachedSurfaces);
        surfaceCache[slot] = std::move(entry);
        return &surfaceCache[slot];
    }

    ID3D11VideoProcessorOutputView*
    getOrCreateOutputViewOnThread(ID3D11Texture2D* backBuffer) noexcept {
        if (backBuffer == nullptr || videoDevice == nullptr || vpEnum == nullptr) {
            return nullptr;
        }
        for (std::size_t i = 0U; i < outputViewCount; ++i) {
            if (outputViewCache[i].backBuffer == backBuffer && outputViewCache[i].view != nullptr) {
                return outputViewCache[i].view.Get();
            }
        }
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outDesc{};
        outDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        outDesc.Texture2D.MipSlice = 0U;
        Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> outView;
        if (FAILED(videoDevice->CreateVideoProcessorOutputView(backBuffer, vpEnum.Get(), &outDesc,
                                                               &outView)) ||
            outView == nullptr) {
            return nullptr;
        }
        const std::size_t slot = outputViewCount < kMaxCachedOutputViews ? outputViewCount++ : 0U;
        outputViewCache[slot].backBuffer = backBuffer;
        outputViewCache[slot].view = std::move(outView);
        return outputViewCache[slot].view.Get();
    }

    bool presentSharedOnThread(const source::screen::SharedVideoSurface& surface,
                               const source::screen::ScreenVideoSink* videoSink,
                               bool displayHdrActive, FramePacingMode mode,
                               std::atomic<bool>& tearingSupportedOut) noexcept {
        const int w = boundsW.load(std::memory_order_acquire);
        const int h = boundsH.load(std::memory_order_acquire);
        if (childHwnd == nullptr || w < 2 || h < 2 || surface.width < 2U || surface.height < 2U) {
            return false;
        }
        if (!initDeviceOnThread(tearingSupportedOut)) { return false; }

        const auto dstW = static_cast<std::uint32_t>(w);
        const auto dstH = static_cast<std::uint32_t>(h);
        const bool useHdr10 = surface.isHdr10 && displayHdrActive;
        if (!ensureSwapChainOnThread(dstW, dstH, useHdr10) ||
            !ensureVideoProcessorOnThread(surface.width, surface.height, dstW, dstH)) {
            return false;
        }
        syncHdrMetadataOnThread(videoSink, useHdr10);
        CachedSurface* cached = openSurfaceOnThread(surface);
        if (cached == nullptr) { return false; }

        if (cached->keyedMutex->AcquireSync(1ULL, 0UL) != S_OK) { return false; }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
        const HRESULT bbHr = swapChain->GetBuffer(0U, IID_PPV_ARGS(&backBuffer));
        if (FAILED(bbHr) || backBuffer == nullptr) {
            cached->keyedMutex->ReleaseSync(0ULL);
            if (isDeviceLostHr(bbHr)) { resetAllD3D11(); }
            return false;
        }

        ID3D11VideoProcessorOutputView* outView = getOrCreateOutputViewOnThread(backBuffer.Get());
        if (outView == nullptr) {
            cached->keyedMutex->ReleaseSync(0ULL);
            return false;
        }

        const auto fit = dish::screen::computeAspectFit(
            static_cast<double>(dstW), static_cast<double>(dstH), static_cast<int>(surface.width),
            static_cast<int>(surface.height));
        RECT srcRect{0, 0, static_cast<LONG>(surface.width), static_cast<LONG>(surface.height)};
        RECT dstRect{static_cast<LONG>(std::lround(fit.x)), static_cast<LONG>(std::lround(fit.y)),
                     static_cast<LONG>(std::lround(fit.x + fit.width)),
                     static_cast<LONG>(std::lround(fit.y + fit.height))};
        RECT targetRect{0, 0, static_cast<LONG>(dstW), static_cast<LONG>(dstH)};

        D3D11_VIDEO_COLOR bg{};
        bg.RGBA = {0.0F, 0.0F, 0.0F, 1.0F};
        videoContext->VideoProcessorSetOutputBackgroundColor(vp.Get(), FALSE, &bg);
        videoContext->VideoProcessorSetOutputTargetRect(vp.Get(), TRUE, &targetRect);
        videoContext->VideoProcessorSetStreamSourceRect(vp.Get(), 0U, TRUE, &srcRect);
        videoContext->VideoProcessorSetStreamDestRect(vp.Get(), 0U, TRUE, &dstRect);

        if (videoContext1 != nullptr) {
            const DXGI_COLOR_SPACE_TYPE streamSpace =
                surface.isHdr10 ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020
                                : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
            const DXGI_COLOR_SPACE_TYPE outputSpace =
                useHdr10 ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
                         : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            videoContext1->VideoProcessorSetStreamColorSpace1(vp.Get(), 0U, streamSpace);
            videoContext1->VideoProcessorSetOutputColorSpace1(vp.Get(), outputSpace);
        }

        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = cached->inputView.Get();

        const HRESULT bltHr = videoContext->VideoProcessorBlt(vp.Get(), outView, 0U, 1U, &stream);
        cached->keyedMutex->ReleaseSync(0ULL);
        if (FAILED(bltHr)) {
            if (isDeviceLostHr(bltHr)) { resetAllD3D11(); }
            return false;
        }

        // Wait on the swapchain latency waitable ONLY after VideoProcessorBlt
        // succeeds and immediately before Present(), so a failed Blt can never
        // consume a frame latency token without a matching Present().
        if (frameWaitable != nullptr) { ::WaitForSingleObjectEx(frameWaitable, 8UL, FALSE); }

        const bool allowTearing = swapTearing && (mode == FramePacingMode::LowestLatency ||
                                                  mode == FramePacingMode::Auto);
        const UINT syncInterval = allowTearing ? 0U : 1U;
        const UINT presentFlags = allowTearing ? static_cast<UINT>(DXGI_PRESENT_ALLOW_TEARING) : 0U;
        const HRESULT presentHr = swapChain->Present(syncInterval, presentFlags);
        if (FAILED(presentHr)) {
            if (isDeviceLostHr(presentHr)) { resetAllD3D11(); }
            return false;
        }
        return true;
    }

    void hideChildAsync() noexcept {
        if (childHwnd != nullptr && childVisible.exchange(false, std::memory_order_acq_rel)) {
            ::ShowWindowAsync(childHwnd, SW_HIDE);
        }
    }

    void showChildAsync(const std::atomic<bool>& activeFlag) noexcept {
        if (childHwnd != nullptr && activeFlag.load(std::memory_order_acquire) &&
            !childVisible.exchange(true, std::memory_order_acq_rel)) {
            ::ShowWindowAsync(childHwnd, SW_SHOWNA);
        }
    }

    void notifyMetadataIfChanged(bool hasFrame, int width, int height, bool hdr10) noexcept {
        if (metaNotified && metaHasFrame == hasFrame && metaWidth == width &&
            metaHeight == height && metaHdr10 == hdr10) {
            return;
        }
        metaNotified = true;
        metaHasFrame = hasFrame;
        metaWidth = width;
        metaHeight = height;
        metaHdr10 = hdr10;
        if (onMetadata) {
            try {
                onMetadata(hasFrame, width, height, hasFrame, hdr10);
            } catch (...) { callbackErrors.fetch_add(1ULL, std::memory_order_relaxed); }
        }
    }

    void triggerFallbackToQrhi(source::screen::PresentedVideoFrame&& frame, std::uint64_t serial,
                               std::atomic<bool>& activeFlag) noexcept {
        hideChildAsync();
        fallbackFrame = std::move(frame);
        fallbackSerial = serial;
        activeFlag.store(false, std::memory_order_release);
        fallbackPending.store(true, std::memory_order_release);
        inConsumerSection.store(false, std::memory_order_release);
        if (onFallback) {
            try {
                onFallback();
            } catch (...) { callbackErrors.fetch_add(1ULL, std::memory_order_relaxed); }
        }
    }

    void presentLoop(std::atomic<bool>& activeFlag, std::atomic<bool>& tearingSupportedOut,
                     std::atomic<bool>& displayHdrFlag, std::atomic<FramePacingMode>& pacingFlag) {
        dish::thread::setThreadRole(dish::thread::ThreadRole::MediaDecode);
        const source::ScopedThreadPriority priority(dish::thread::ThreadRole::MediaDecode);

        while (!stopRequested.load(std::memory_order_acquire)) {
            wake.sleepUnless([&] {
                if (stopRequested.load(std::memory_order_acquire)) { return true; }
                if (!activeFlag.load(std::memory_order_acquire)) { return false; }
                auto* s = sink.load(std::memory_order_acquire);
                return s != nullptr && s->hasPending();
            });
            if (stopRequested.load(std::memory_order_acquire)) { break; }
            if (!activeFlag.load(std::memory_order_acquire)) {
                hideChildAsync();
                continue;
            }

            // Dekker handshake with setActive(false): declare consumer entry
            // before re-checking activeFlag so QRhi never races takePending().
            inConsumerSection.store(true, std::memory_order_seq_cst);
            if (!activeFlag.load(std::memory_order_seq_cst) ||
                stopRequested.load(std::memory_order_seq_cst)) {
                inConsumerSection.store(false, std::memory_order_release);
                hideChildAsync();
                continue;
            }

            auto* s = sink.load(std::memory_order_acquire);
            if (s == nullptr) {
                inConsumerSection.store(false, std::memory_order_release);
                hideChildAsync();
                continue;
            }

            source::screen::PresentedVideoFrame frame{};
            std::uint64_t serial = 0U;
            if (!s->takePending(frame, serial)) {
                inConsumerSection.store(false, std::memory_order_release);
                continue;
            }

            if (frame.kind == source::screen::PresentedVideoFrame::Kind::Empty) {
                hideChildAsync();
                notifyMetadataIfChanged(false, 0, 0, false);
                inConsumerSection.store(false, std::memory_order_release);
                continue;
            }

            if (frame.kind == source::screen::PresentedVideoFrame::Kind::SharedD3D11) {
                const bool presented = presentSharedOnThread(
                    frame.gpu, s, displayHdrFlag.load(std::memory_order_acquire),
                    pacingFlag.load(std::memory_order_acquire), tearingSupportedOut);
                if (presented) {
                    showChildAsync(activeFlag);
                    notifyMetadataIfChanged(true, static_cast<int>(frame.gpu.width),
                                            static_cast<int>(frame.gpu.height), frame.gpu.isHdr10);
                    inConsumerSection.store(false, std::memory_order_release);
                    continue;
                }
            }

            // CpuNv12 fallback or SharedD3D11 present failure: immediately hide
            // childHwnd so QRhi is never occluded, and hand off the exact frame.
            triggerFallbackToQrhi(std::move(frame), serial, activeFlag);
        }

        // Release ALL D3D11/DXGI COM resources strictly on the owning thread.
        hideChildAsync();
        resetAllD3D11();
    }
#endif
};

DirectDxgiPresenter::DirectDxgiPresenter() : impl_(std::make_unique<Impl>()) {}

DirectDxgiPresenter::~DirectDxgiPresenter() {
    try {
        detach();
    } catch (...) { active_.store(false, std::memory_order_release); }
}

void DirectDxgiPresenter::setCallbacks(MetadataCallback onMetadata, FallbackCallback onFallback) {
    if (!impl_) { return; }
    impl_->onMetadata = std::move(onMetadata);
    impl_->onFallback = std::move(onFallback);
}

void DirectDxgiPresenter::setSink(source::screen::ScreenVideoSink* sink) noexcept {
    setActive(false);
    if (!impl_) { return; }
    impl_->fallbackPending.store(false, std::memory_order_release);
    impl_->fallbackFrame = source::screen::PresentedVideoFrame{};
    impl_->fallbackSerial = 0U;
    impl_->metaNotified = false;
    impl_->sink.store(sink, std::memory_order_release);
}

bool DirectDxgiPresenter::attach(void* parentHwnd) {
#ifdef _WIN32
    auto* hwnd = static_cast<HWND>(parentHwnd);
    if (hwnd == nullptr) {
        detach();
        return false;
    }
    if (impl_->parentHwnd == hwnd && impl_->childHwnd != nullptr &&
        impl_->presentThread.joinable()) {
        return true;
    }
    detach();
    if (!ensureChildWindowClass() || !dxgiRuntime().ok()) { return false; }

    impl_->parentHwnd = hwnd;
    // Child HWND starts hidden (no WS_VISIBLE) and is only revealed after
    // presentSharedOnThread() succeeds on a SharedD3D11 frame.
    impl_->childHwnd = ::CreateWindowExW(
        static_cast<DWORD>(WS_EX_NOPARENTNOTIFY) | static_cast<DWORD>(WS_EX_TRANSPARENT),
        kChildClassName, L"", static_cast<DWORD>(WS_CHILD) | static_cast<DWORD>(WS_DISABLED), 0, 0,
        1, 1, hwnd, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (impl_->childHwnd == nullptr) {
        impl_->parentHwnd = nullptr;
        return false;
    }
    impl_->childVisible.store(false, std::memory_order_release);
    impl_->stopRequested.store(false, std::memory_order_release);
    impl_->presentThread = std::thread(
        [this] { impl_->presentLoop(active_, tearingSupported_, displayHdrActive_, pacingMode_); });
    return true;
#else
    static_cast<void>(parentHwnd);
    return false;
#endif
}

void DirectDxgiPresenter::detach() {
    active_.store(false, std::memory_order_seq_cst);
    if (!impl_) { return; }
#ifdef _WIN32
    if (impl_->childHwnd != nullptr) {
        impl_->childVisible.store(false, std::memory_order_release);
        ::ShowWindow(impl_->childHwnd, SW_HIDE);
    }
#endif
    impl_->stopRequested.store(true, std::memory_order_seq_cst);
    impl_->wake.notify();
    if (impl_->presentThread.joinable()) { impl_->presentThread.join(); }
    impl_->inConsumerSection.store(false, std::memory_order_release);
    impl_->fallbackPending.store(false, std::memory_order_release);
    impl_->fallbackFrame = source::screen::PresentedVideoFrame{};
#ifdef _WIN32
    if (impl_->childHwnd != nullptr) {
        ::DestroyWindow(impl_->childHwnd);
        impl_->childHwnd = nullptr;
    }
    impl_->parentHwnd = nullptr;
#endif
}

void DirectDxgiPresenter::setActive(bool active) noexcept {
    if (!impl_) {
        active_.store(false, std::memory_order_release);
        return;
    }
    if (!active) {
        active_.store(false, std::memory_order_seq_cst);
#ifdef _WIN32
        if (impl_->childHwnd != nullptr) {
            impl_->childVisible.store(false, std::memory_order_release);
            ::ShowWindow(impl_->childHwnd, SW_HIDE);
        }
#endif
        impl_->wake.notify();
        // Wait for any in-flight present tick to exit so ScreenVideoSink keeps
        // strict single-consumer ownership before QRhi resumes takePending().
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (impl_->inConsumerSection.load(std::memory_order_seq_cst) &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        return;
    }

    impl_->fallbackPending.store(false, std::memory_order_release);
    active_.store(true, std::memory_order_seq_cst);
    impl_->wake.notify();
}

void DirectDxgiPresenter::setBounds(int x, int y, int width, int height) noexcept {
#ifdef _WIN32
    if (!impl_) { return; }
    const int w = std::max(width, 0);
    const int h = std::max(height, 0);
    impl_->boundsW.store(w, std::memory_order_release);
    impl_->boundsH.store(h, std::memory_order_release);
    if (impl_->childHwnd != nullptr && w > 0 && h > 0) {
        ::SetWindowPos(impl_->childHwnd, HWND_TOP, x, y, w, h,
                       static_cast<UINT>(SWP_NOACTIVATE) | static_cast<UINT>(SWP_NOZORDER));
    }
    impl_->wake.notify();
#else
    static_cast<void>(x);
    static_cast<void>(y);
    static_cast<void>(width);
    static_cast<void>(height);
#endif
}

void DirectDxgiPresenter::notifyFrameAvailable() noexcept {
    if (impl_) { impl_->wake.notify(); }
}

bool DirectDxgiPresenter::takeFallbackFrame(source::screen::PresentedVideoFrame& out,
                                            std::uint64_t& serialOut) noexcept {
    if (!impl_ || !impl_->fallbackPending.load(std::memory_order_acquire)) { return false; }
    out = std::move(impl_->fallbackFrame);
    serialOut = impl_->fallbackSerial;
    impl_->fallbackPending.store(false, std::memory_order_release);
    return true;
}

} // namespace dish::qml
