// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/DirectDxgiPresenter.h"

#include "core/screen/AspectFit.h"

#include <QQuickWindow>
#include <QSGRendererInterface>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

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

    static constexpr std::size_t kMaxCachedSurfaces = 16U;

    HWND parentHwnd = nullptr;
    HWND childHwnd = nullptr;
    std::atomic<int> boundsW{0};
    std::atomic<int> boundsH{0};

    Microsoft::WRL::ComPtr<IDXGIFactory5> factory;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11Device1> device1;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> videoContext;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> vpEnum;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> vp;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain;
    HANDLE frameWaitable = nullptr;

    std::uint32_t swapW = 0U;
    std::uint32_t swapH = 0U;
    bool swapHdr10 = false;
    bool swapTearing = false;
    std::uint32_t vpSrcW = 0U;
    std::uint32_t vpSrcH = 0U;
    std::uint32_t vpDstW = 0U;
    std::uint32_t vpDstH = 0U;
    std::uint64_t cachedGeneration = 0U;
    std::array<CachedSurface, kMaxCachedSurfaces> surfaceCache{};
    std::size_t surfaceCount = 0U;

    void clearSurfaceCache() noexcept {
        for (std::size_t i = 0U; i < surfaceCount; ++i) { surfaceCache[i] = CachedSurface{}; }
        surfaceCount = 0U;
    }

    void resetVideoProcessor() noexcept {
        clearSurfaceCache();
        vp.Reset();
        vpEnum.Reset();
        vpSrcW = 0U;
        vpSrcH = 0U;
        vpDstW = 0U;
        vpDstH = 0U;
    }

    void resetSwapChain() noexcept {
        if (frameWaitable != nullptr) {
            ::CloseHandle(frameWaitable);
            frameWaitable = nullptr;
        }
        swapChain.Reset();
        swapW = 0U;
        swapH = 0U;
        swapHdr10 = false;
    }

    bool initDevice(bool& tearingSupportedOut) noexcept {
        if (device != nullptr) {
            tearingSupportedOut = swapTearing;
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
        tearingSupportedOut = swapTearing;

        constexpr std::array<D3D_FEATURE_LEVEL, 2> kLevels{D3D_FEATURE_LEVEL_11_1,
                                                           D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(rt.createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   static_cast<UINT>(D3D11_CREATE_DEVICE_BGRA_SUPPORT) |
                                       static_cast<UINT>(D3D11_CREATE_DEVICE_VIDEO_SUPPORT),
                                   kLevels.data(), static_cast<UINT>(kLevels.size()),
                                   D3D11_SDK_VERSION, &device, &chosen, &context)) ||
            device == nullptr || context == nullptr) {
            return false;
        }
        if (FAILED(device.As(&device1)) || FAILED(device.As(&videoDevice)) ||
            FAILED(context.As(&videoContext))) {
            device.Reset();
            context.Reset();
            return false;
        }
        Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDev;
        if (SUCCEEDED(device.As(&dxgiDev)) && dxgiDev != nullptr) {
            dxgiDev->SetMaximumFrameLatency(1U);
        }
        return true;
    }

    bool ensureSwapChain(std::uint32_t width, std::uint32_t height, bool hdr10) noexcept {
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
            if (SUCCEEDED(swapChain->ResizeBuffers(2U, width, height, fmt, flags))) {
                swapW = width;
                swapH = height;
                return true;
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
        if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), childHwnd, &desc, nullptr, nullptr,
                                                   &sc1)) ||
            sc1 == nullptr) {
            return false;
        }
        factory->MakeWindowAssociation(childHwnd, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(sc1.As(&swapChain)) || swapChain == nullptr) { return false; }

        swapChain->SetMaximumFrameLatency(1U);
        frameWaitable = swapChain->GetFrameLatencyWaitableObject();
        swapChain->SetColorSpace1(hdr10 ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
                                        : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        swapW = width;
        swapH = height;
        swapHdr10 = hdr10;
        return true;
    }

    bool ensureVideoProcessor(std::uint32_t srcW, std::uint32_t srcH, std::uint32_t dstW,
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

    CachedSurface* openSurface(const source::screen::SharedVideoSurface& surface) noexcept {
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
        if (FAILED(device1->OpenSharedResource1(static_cast<HANDLE>(surface.sharedNtHandle()),
                                                IID_PPV_ARGS(&entry.texture))) ||
            entry.texture == nullptr) {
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
#endif
};

DirectDxgiPresenter::DirectDxgiPresenter() : impl_(std::make_unique<Impl>()) {}

DirectDxgiPresenter::~DirectDxgiPresenter() { detach(); }

bool DirectDxgiPresenter::attach(void* parentHwnd) {
#ifdef _WIN32
    auto* hwnd = static_cast<HWND>(parentHwnd);
    if (hwnd == nullptr) {
        detach();
        return false;
    }
    if (impl_->parentHwnd == hwnd && impl_->childHwnd != nullptr) { return true; }
    detach();
    bool tearing = false;
    if (!ensureChildWindowClass() || !impl_->initDevice(tearing)) { return false; }
    tearingSupported_.store(tearing, std::memory_order_release);

    impl_->parentHwnd = hwnd;
    impl_->childHwnd = ::CreateWindowExW(
        static_cast<DWORD>(WS_EX_NOPARENTNOTIFY) | static_cast<DWORD>(WS_EX_TRANSPARENT),
        kChildClassName, L"", static_cast<DWORD>(WS_CHILD) | static_cast<DWORD>(WS_DISABLED), 0, 0,
        1, 1, hwnd, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    return impl_->childHwnd != nullptr;
#else
    static_cast<void>(parentHwnd);
    return false;
#endif
}

void DirectDxgiPresenter::detach() noexcept {
#ifdef _WIN32
    active_.store(false, std::memory_order_release);
    if (!impl_) { return; }
    impl_->resetVideoProcessor();
    impl_->resetSwapChain();
    if (impl_->childHwnd != nullptr) {
        ::DestroyWindow(impl_->childHwnd);
        impl_->childHwnd = nullptr;
    }
    impl_->parentHwnd = nullptr;
#else
    active_.store(false, std::memory_order_release);
#endif
}

void DirectDxgiPresenter::setActive(bool active) noexcept {
    active_.store(active, std::memory_order_release);
#ifdef _WIN32
    if (impl_ && impl_->childHwnd != nullptr) {
        ::ShowWindow(impl_->childHwnd, active ? SW_SHOWNA : SW_HIDE);
    }
#endif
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
#else
    static_cast<void>(x);
    static_cast<void>(y);
    static_cast<void>(width);
    static_cast<void>(height);
#endif
}

bool DirectDxgiPresenter::presentSharedFrame(const source::screen::SharedVideoSurface& surface,
                                             bool displayHdrActive) noexcept {
#ifdef _WIN32
    const int w = impl_ ? impl_->boundsW.load(std::memory_order_acquire) : 0;
    const int h = impl_ ? impl_->boundsH.load(std::memory_order_acquire) : 0;
    if (!active_.load(std::memory_order_acquire) || !impl_ || impl_->childHwnd == nullptr ||
        w < 2 || h < 2 || surface.width < 2U || surface.height < 2U) {
        return false;
    }
    const auto dstW = static_cast<std::uint32_t>(w);
    const auto dstH = static_cast<std::uint32_t>(h);
    const bool useHdr10 = surface.isHdr10 && displayHdrActive;
    if (!impl_->ensureSwapChain(dstW, dstH, useHdr10) ||
        !impl_->ensureVideoProcessor(surface.width, surface.height, dstW, dstH)) {
        return false;
    }
    Impl::CachedSurface* cached = impl_->openSurface(surface);
    if (cached == nullptr) { return false; }

    if (cached->keyedMutex->AcquireSync(1ULL, 0UL) != S_OK) { return false; }

    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    const HRESULT bbHr = impl_->swapChain->GetBuffer(0U, IID_PPV_ARGS(&backBuffer));
    if (FAILED(bbHr) || backBuffer == nullptr) {
        cached->keyedMutex->ReleaseSync(0ULL);
        return false;
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outDesc{};
    outDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    outDesc.Texture2D.MipSlice = 0U;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> outView;
    if (FAILED(impl_->videoDevice->CreateVideoProcessorOutputView(
            backBuffer.Get(), impl_->vpEnum.Get(), &outDesc, &outView)) ||
        outView == nullptr) {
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
    impl_->videoContext->VideoProcessorSetOutputBackgroundColor(impl_->vp.Get(), FALSE, &bg);
    impl_->videoContext->VideoProcessorSetOutputTargetRect(impl_->vp.Get(), TRUE, &targetRect);
    impl_->videoContext->VideoProcessorSetStreamSourceRect(impl_->vp.Get(), 0U, TRUE, &srcRect);
    impl_->videoContext->VideoProcessorSetStreamDestRect(impl_->vp.Get(), 0U, TRUE, &dstRect);

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = cached->inputView.Get();

    if (impl_->frameWaitable != nullptr) {
        ::WaitForSingleObjectEx(impl_->frameWaitable, 8UL, FALSE);
    }

    const HRESULT bltHr =
        impl_->videoContext->VideoProcessorBlt(impl_->vp.Get(), outView.Get(), 0U, 1U, &stream);
    cached->keyedMutex->ReleaseSync(0ULL);
    if (FAILED(bltHr)) { return false; }

    const FramePacingMode mode = pacingMode_.load(std::memory_order_acquire);
    const bool allowTearing =
        tearingSupported_.load(std::memory_order_acquire) &&
        (mode == FramePacingMode::LowestLatency || mode == FramePacingMode::Auto);
    const UINT syncInterval = allowTearing ? 0U : 1U;
    const UINT presentFlags = allowTearing ? static_cast<UINT>(DXGI_PRESENT_ALLOW_TEARING) : 0U;
    const HRESULT presentHr = impl_->swapChain->Present(syncInterval, presentFlags);
    return SUCCEEDED(presentHr);
#else
    static_cast<void>(surface);
    static_cast<void>(displayHdrActive);
    return false;
#endif
}

} // namespace dish::qml
