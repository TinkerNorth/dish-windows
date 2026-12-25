// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenVideoDecoder.h"

#include "core/screen/DecoderLoad.h"
#include "core/thread/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#ifdef _WIN32
#include <libavutil/hwcontext_d3d11va.h>
#endif
#include <libavutil/pixfmt.h>
}

namespace dish::source::screen {

namespace {

Q_LOGGING_CATEGORY(lcScreenDecoder, "dish.screen.decoder")

constexpr std::uint64_t kUsPerMs = 1000ULL;
constexpr std::uint64_t kFirstPauseUs = 50'000ULL;
constexpr std::uint64_t kLongestPauseUs = 2'000'000ULL;
constexpr std::uint64_t kShortRunUs = 2'000'000ULL;
constexpr std::uint32_t kMostShortRuns = 3U;
constexpr std::uint32_t kLongSleepMs = 1000U;
constexpr std::size_t kSharedRingSlots = 3U;
constexpr std::uint32_t kKeyedMutexAcquireMs = 2U;

constexpr int kHwMaxWidth = 3840;
constexpr int kHwMaxHeight = 2160;
constexpr int kHwMaxFps = 120;
constexpr int kSwMaxWidth = 1920;
constexpr int kSwMaxHeight = 1080;
constexpr int kSwMaxFps = 60;

AVCodecID codecIdFromName(const std::string& codec) noexcept {
    if (codec == "hevc") { return AV_CODEC_ID_HEVC; }
    if (codec == "h264") { return AV_CODEC_ID_H264; }
    return AV_CODEC_ID_NONE;
}

VideoDecoderBackend backendForStep(std::uint32_t step) noexcept {
    switch (step) {
    case 0U:
        return VideoDecoderBackend::D3D11VA;
    case 1U:
        return VideoDecoderBackend::D3D12VA;
    case 2U:
        return VideoDecoderBackend::DXVA2;
    default:
        return VideoDecoderBackend::Software;
    }
}

AVHWDeviceType hwDeviceTypeFor(VideoDecoderBackend backend) noexcept {
    switch (backend) {
    case VideoDecoderBackend::D3D11VA:
        return AV_HWDEVICE_TYPE_D3D11VA;
    case VideoDecoderBackend::D3D12VA:
        return AV_HWDEVICE_TYPE_D3D12VA;
    case VideoDecoderBackend::DXVA2:
        return AV_HWDEVICE_TYPE_DXVA2;
    case VideoDecoderBackend::Software:
        return AV_HWDEVICE_TYPE_NONE;
    }
    return AV_HWDEVICE_TYPE_NONE;
}

AVPixelFormat hwPixelFormatFor(VideoDecoderBackend backend) noexcept {
    switch (backend) {
    case VideoDecoderBackend::D3D11VA:
        return AV_PIX_FMT_D3D11;
    case VideoDecoderBackend::D3D12VA:
        return AV_PIX_FMT_D3D12;
    case VideoDecoderBackend::DXVA2:
        return AV_PIX_FMT_DXVA2_VLD;
    case VideoDecoderBackend::Software:
        return AV_PIX_FMT_NONE;
    }
    return AV_PIX_FMT_NONE;
}

struct HwFormatChoice {
    AVPixelFormat wanted = AV_PIX_FMT_NONE;
};

AVPixelFormat chooseHwPixelFormat(AVCodecContext* ctx, const AVPixelFormat* pixFmts) noexcept {
    const auto* choice = static_cast<const HwFormatChoice*>(ctx->opaque);
    if (choice != nullptr && choice->wanted != AV_PIX_FMT_NONE) {
        for (const AVPixelFormat* p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
            if (*p == choice->wanted) { return *p; }
        }
    }
    return pixFmts[0];
}

bool decoderSupportsHwType(const AVCodec* codec, AVHWDeviceType type) noexcept {
    if (type == AV_HWDEVICE_TYPE_NONE) { return true; }
    for (int i = 0;; ++i) {
        const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
        if (cfg == nullptr) { return false; }
        const bool usesDeviceCtx =
            (static_cast<unsigned int>(cfg->methods) &
             static_cast<unsigned int>(AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) != 0U;
        if (usesDeviceCtx && cfg->device_type == type) { return true; }
    }
}

std::atomic<std::uint64_t> g_nextSurfaceId{1ULL};
std::atomic<std::uint64_t> g_nextRingGeneration{1ULL};

#ifdef _WIN32
// Standard DXVA/D3D11VA decoder profile GUIDs defined inline so no extra
// dxguid.lib link dependency is required.
constexpr GUID kProfileH264VldNoFgt = {
    0x1b81be68UL, 0xa0c7U, 0x11d3U, {0xb9U, 0x84U, 0x00U, 0xc0U, 0x4fU, 0x2eU, 0x73U, 0xc5U}};
constexpr GUID kProfileHevcVldMain = {
    0x5b11d51bUL, 0x2f4cU, 0x4452U, {0xbcU, 0xc3U, 0x09U, 0xf2U, 0xa1U, 0x16U, 0x0cU, 0xc0U}};
constexpr GUID kProfileHevcVldMain10 = {
    0x107af0e0UL, 0xef1aU, 0x4d19U, {0xabU, 0xa8U, 0x67U, 0xa1U, 0x63U, 0x07U, 0x3dU, 0x13U}};

bool d3d11DeviceSupportsCodec(AVBufferRef* hwDeviceCtx, AVCodecID codecId) noexcept {
    if (hwDeviceCtx == nullptr) { return false; }
    auto* const hwDev = reinterpret_cast<AVHWDeviceContext*>(hwDeviceCtx->data);
    auto* const d3dCtx = static_cast<AVD3D11VADeviceContext*>(hwDev->hwctx);
    if (d3dCtx == nullptr || d3dCtx->device == nullptr) { return false; }

    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    if (FAILED(d3dCtx->device->QueryInterface(IID_PPV_ARGS(&videoDevice))) ||
        videoDevice == nullptr) {
        return false;
    }

    const UINT count = videoDevice->GetVideoDecoderProfileCount();
    for (UINT i = 0U; i < count; ++i) {
        GUID profile{};
        if (FAILED(videoDevice->GetVideoDecoderProfile(i, &profile))) { continue; }
        if (codecId == AV_CODEC_ID_H264 && ::IsEqualGUID(profile, kProfileH264VldNoFgt) != FALSE) {
            return true;
        }
        if (codecId == AV_CODEC_ID_HEVC &&
            (::IsEqualGUID(profile, kProfileHevcVldMain) != FALSE ||
             ::IsEqualGUID(profile, kProfileHevcVldMain10) != FALSE)) {
            return true;
        }
    }
    return false;
}

struct SharedRingSlot {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
    HANDLE sharedNtHandle = nullptr;
    std::uint64_t surfaceId = 0U;

    ~SharedRingSlot() { reset(); }

    void reset() noexcept {
        if (sharedNtHandle != nullptr) {
            ::CloseHandle(sharedNtHandle);
            sharedNtHandle = nullptr;
        }
        keyedMutex.Reset();
        texture.Reset();
        surfaceId = 0U;
    }
};
#endif

// Tightly packs an AVFrame in NV12, P010LE, YUV420P, YUVJ420P, or YUV420P10LE
// into a CpuVideoFrame ready for QRhi R8/RG8 or R16/RG16 upload.
std::shared_ptr<CpuVideoFrame> packCpuFrame(const AVFrame* frame) {
    if (frame == nullptr || frame->width < 2 || frame->height < 2) { return nullptr; }
    const auto w = static_cast<std::uint32_t>(frame->width) & ~1U;
    const auto h = static_cast<std::uint32_t>(frame->height) & ~1U;
    if (w == 0U || h == 0U) { return nullptr; }

    auto out = std::make_shared<CpuVideoFrame>();
    out->width = w;
    out->height = h;

    const auto fmt = static_cast<AVPixelFormat>(frame->format);
    if (fmt == AV_PIX_FMT_NV12) {
        out->isP010 = false;
        out->yStride = w;
        out->uvStride = w;
        out->yPlane.resize(static_cast<std::size_t>(w) * h);
        out->uvPlane.resize(static_cast<std::size_t>(w) * (h / 2U));
        for (std::uint32_t row = 0U; row < h; ++row) {
            std::memcpy(out->yPlane.data() + (static_cast<std::size_t>(row) * w),
                        frame->data[0] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[0]),
                        w);
        }
        for (std::uint32_t row = 0U; row < h / 2U; ++row) {
            std::memcpy(out->uvPlane.data() + (static_cast<std::size_t>(row) * w),
                        frame->data[1] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[1]),
                        w);
        }
        return out;
    }

    if (fmt == AV_PIX_FMT_P010LE) {
        out->isP010 = true;
        out->yStride = w * 2U;
        out->uvStride = w * 2U;
        out->yPlane.resize(static_cast<std::size_t>(out->yStride) * h);
        out->uvPlane.resize(static_cast<std::size_t>(out->uvStride) * (h / 2U));
        for (std::uint32_t row = 0U; row < h; ++row) {
            std::memcpy(out->yPlane.data() + (static_cast<std::size_t>(row) * out->yStride),
                        frame->data[0] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[0]),
                        out->yStride);
        }
        for (std::uint32_t row = 0U; row < h / 2U; ++row) {
            std::memcpy(out->uvPlane.data() + (static_cast<std::size_t>(row) * out->uvStride),
                        frame->data[1] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[1]),
                        out->uvStride);
        }
        return out;
    }

    if (fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P) {
        out->isP010 = false;
        out->yStride = w;
        out->uvStride = w;
        out->yPlane.resize(static_cast<std::size_t>(w) * h);
        out->uvPlane.resize(static_cast<std::size_t>(w) * (h / 2U));
        for (std::uint32_t row = 0U; row < h; ++row) {
            std::memcpy(out->yPlane.data() + (static_cast<std::size_t>(row) * w),
                        frame->data[0] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[0]),
                        w);
        }
        const std::uint32_t halfW = w / 2U;
        const std::uint32_t halfH = h / 2U;
        for (std::uint32_t row = 0U; row < halfH; ++row) {
            const std::uint8_t* uRow =
                frame->data[1] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[1]);
            const std::uint8_t* vRow =
                frame->data[2] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[2]);
            std::uint8_t* dst = out->uvPlane.data() + (static_cast<std::size_t>(row) * w);
            for (std::uint32_t col = 0U; col < halfW; ++col) {
                dst[static_cast<std::size_t>(col) * 2U] = uRow[col];
                dst[(static_cast<std::size_t>(col) * 2U) + 1U] = vRow[col];
            }
        }
        return out;
    }

    if (fmt == AV_PIX_FMT_YUV420P10LE) {
        out->isP010 = true;
        out->yStride = w * 2U;
        out->uvStride = w * 2U;
        out->yPlane.resize(static_cast<std::size_t>(out->yStride) * h);
        out->uvPlane.resize(static_cast<std::size_t>(out->uvStride) * (h / 2U));
        for (std::uint32_t row = 0U; row < h; ++row) {
            const auto* srcY = reinterpret_cast<const std::uint16_t*>(
                frame->data[0] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[0]));
            auto* dstY = reinterpret_cast<std::uint16_t*>(
                out->yPlane.data() + (static_cast<std::size_t>(row) * out->yStride));
            for (std::uint32_t col = 0U; col < w; ++col) {
                dstY[col] = static_cast<std::uint16_t>(static_cast<unsigned int>(srcY[col]) << 6U);
            }
        }
        const std::uint32_t halfW = w / 2U;
        const std::uint32_t halfH = h / 2U;
        for (std::uint32_t row = 0U; row < halfH; ++row) {
            const auto* srcU = reinterpret_cast<const std::uint16_t*>(
                frame->data[1] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[1]));
            const auto* srcV = reinterpret_cast<const std::uint16_t*>(
                frame->data[2] + (static_cast<std::ptrdiff_t>(row) * frame->linesize[2]));
            auto* dstUv = reinterpret_cast<std::uint16_t*>(
                out->uvPlane.data() + (static_cast<std::size_t>(row) * out->uvStride));
            for (std::uint32_t col = 0U; col < halfW; ++col) {
                dstUv[static_cast<std::size_t>(col) * 2U] =
                    static_cast<std::uint16_t>(static_cast<unsigned int>(srcU[col]) << 6U);
                dstUv[(static_cast<std::size_t>(col) * 2U) + 1U] =
                    static_cast<std::uint16_t>(static_cast<unsigned int>(srcV[col]) << 6U);
            }
        }
        return out;
    }

    return nullptr;
}

bool tryProbeCodecStep(AVCodecID codecId, VideoDecoderBackend backend) noexcept {
    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (codec == nullptr) { return false; }

    const AVHWDeviceType hwType = hwDeviceTypeFor(backend);
    if (!decoderSupportsHwType(codec, hwType)) { return false; }

    AVBufferRef* hwDeviceCtx = nullptr;
    if (hwType != AV_HWDEVICE_TYPE_NONE) {
        if (av_hwdevice_ctx_create(&hwDeviceCtx, hwType, nullptr, nullptr, 0) < 0) { return false; }
#ifdef _WIN32
        if (backend == VideoDecoderBackend::D3D11VA &&
            !d3d11DeviceSupportsCodec(hwDeviceCtx, codecId)) {
            av_buffer_unref(&hwDeviceCtx);
            return false;
        }
#endif
    }

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (ctx == nullptr) {
        if (hwDeviceCtx != nullptr) { av_buffer_unref(&hwDeviceCtx); }
        return false;
    }
    ctx->flags = static_cast<int>(static_cast<unsigned int>(ctx->flags) |
                                  static_cast<unsigned int>(AV_CODEC_FLAG_LOW_DELAY));
    if (hwDeviceCtx != nullptr) {
        ctx->hw_device_ctx = av_buffer_ref(hwDeviceCtx);
    } else {
        ctx->thread_type = FF_THREAD_SLICE;
        ctx->thread_count = 2;
    }

    const bool opened = avcodec_open2(ctx, codec, nullptr) == 0;
    avcodec_free_context(&ctx);
    if (hwDeviceCtx != nullptr) { av_buffer_unref(&hwDeviceCtx); }
    return opened;
}

} // namespace

struct ScreenVideoDecoder::CodecSession {
    VideoDecoderBackend backend = VideoDecoderBackend::Software;
    HwFormatChoice formatChoice{};
    AVBufferRef* hwDeviceCtx = nullptr;
    AVCodecContext* codecCtx = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frameCurrent = nullptr;
    AVFrame* framePrevious = nullptr;
    AVFrame* swTransferFrame = nullptr;
    std::vector<std::uint8_t> packetBuf;
    std::uint64_t cpuAllocDrops = 0U;
    dish::screen::DecoderLoad load;

#ifdef _WIN32
    std::array<SharedRingSlot, kSharedRingSlots> sharedRing{};
    std::uint32_t ringWidth = 0U;
    std::uint32_t ringHeight = 0U;
    DXGI_FORMAT ringFormat = DXGI_FORMAT_UNKNOWN;
    std::uint64_t ringGeneration = 0U;
    std::size_t ringNext = 0U;
#endif

    ~CodecSession() { close(); }

    void close() noexcept {
#ifdef _WIN32
        for (auto& slot : sharedRing) { slot.reset(); }
        ringWidth = 0U;
        ringHeight = 0U;
        ringFormat = DXGI_FORMAT_UNKNOWN;
        ringGeneration = 0U;
        ringNext = 0U;
#endif
        if (swTransferFrame != nullptr) { av_frame_free(&swTransferFrame); }
        if (framePrevious != nullptr) { av_frame_free(&framePrevious); }
        if (frameCurrent != nullptr) { av_frame_free(&frameCurrent); }
        if (packet != nullptr) { av_packet_free(&packet); }
        if (codecCtx != nullptr) { avcodec_free_context(&codecCtx); }
        if (hwDeviceCtx != nullptr) { av_buffer_unref(&hwDeviceCtx); }
        load.startOver();
    }

#ifdef _WIN32
    bool ensureSharedRing(ID3D11Device* device, std::uint32_t width, std::uint32_t height,
                          DXGI_FORMAT format) noexcept {
        if (device == nullptr || width == 0U || height == 0U) { return false; }
        if (ringWidth == width && ringHeight == height && ringFormat == format &&
            sharedRing[0].texture != nullptr) {
            return true;
        }
        for (auto& slot : sharedRing) { slot.reset(); }
        ringWidth = 0U;
        ringHeight = 0U;
        ringFormat = DXGI_FORMAT_UNKNOWN;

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
            HRESULT hr = device->CreateTexture2D(&desc, nullptr, &slot.texture);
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
            hr = dxgiRes->CreateSharedHandle(nullptr, static_cast<DWORD>(DXGI_SHARED_RESOURCE_READ),
                                             nullptr, &slot.sharedNtHandle);
            if (FAILED(hr) || slot.sharedNtHandle == nullptr) {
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
        return true;
    }

    bool tryPublishD3D11ZeroCopy(const AVFrame* decoded, std::uint32_t frameNumber,
                                 std::uint64_t nowUs, ScreenVideoSink& sink) noexcept {
        if (decoded == nullptr || decoded->format != AV_PIX_FMT_D3D11 || hwDeviceCtx == nullptr) {
            return false;
        }
        auto* const srcTex = reinterpret_cast<ID3D11Texture2D*>(decoded->data[0]);
        if (srcTex == nullptr) { return false; }
        const auto arraySlice =
            static_cast<UINT>(reinterpret_cast<std::uintptr_t>(decoded->data[1]));

        D3D11_TEXTURE2D_DESC srcDesc{};
        srcTex->GetDesc(&srcDesc);
        if (srcDesc.Format != DXGI_FORMAT_NV12 && srcDesc.Format != DXGI_FORMAT_P010) {
            return false;
        }
        const auto visW = static_cast<std::uint32_t>(decoded->width) & ~1U;
        const auto visH = static_cast<std::uint32_t>(decoded->height) & ~1U;
        if (visW == 0U || visH == 0U || visW > srcDesc.Width || visH > srcDesc.Height) {
            return false;
        }

        auto* const hwDev = reinterpret_cast<AVHWDeviceContext*>(hwDeviceCtx->data);
        auto* const d3dCtx = static_cast<AVD3D11VADeviceContext*>(hwDev->hwctx);
        if (d3dCtx == nullptr || d3dCtx->device == nullptr || d3dCtx->device_context == nullptr) {
            return false;
        }

        if (!ensureSharedRing(d3dCtx->device, visW, visH, srcDesc.Format)) { return false; }

        SharedRingSlot* acquiredSlot = nullptr;
        for (std::size_t attempt = 0U; attempt < kSharedRingSlots; ++attempt) {
            const std::size_t idx = (ringNext + attempt) % kSharedRingSlots;
            SharedRingSlot& candidate = sharedRing[idx];
            if (candidate.keyedMutex->AcquireSync(0ULL, kKeyedMutexAcquireMs) == S_OK) {
                ringNext = (idx + 1U) % kSharedRingSlots;
                acquiredSlot = &candidate;
                break;
            }
        }
        if (acquiredSlot == nullptr) { return false; }

        if (d3dCtx->lock != nullptr) { d3dCtx->lock(d3dCtx->lock_ctx); }
        D3D11_BOX srcBox{};
        srcBox.left = 0U;
        srcBox.top = 0U;
        srcBox.front = 0U;
        srcBox.right = visW;
        srcBox.bottom = visH;
        srcBox.back = 1U;
        d3dCtx->device_context->CopySubresourceRegion(acquiredSlot->texture.Get(), 0U, 0U, 0U, 0U,
                                                      srcTex, arraySlice, &srcBox);
        d3dCtx->device_context->Flush();
        if (d3dCtx->unlock != nullptr) { d3dCtx->unlock(d3dCtx->lock_ctx); }

        acquiredSlot->keyedMutex->ReleaseSync(1ULL);

        PresentedVideoFrame presented{};
        presented.kind = PresentedVideoFrame::Kind::SharedD3D11;
        presented.frameNumber = frameNumber;
        presented.presentedUs = nowUs;
        presented.gpu.sharedNtHandle = acquiredSlot->sharedNtHandle;
        presented.gpu.surfaceId = acquiredSlot->surfaceId;
        presented.gpu.generation = ringGeneration;
        presented.gpu.width = visW;
        presented.gpu.height = visH;
        presented.gpu.isP010 = (srcDesc.Format == DXGI_FORMAT_P010);
        sink.publish(std::move(presented));
        return true;
    }
#endif

    void publishDecodedFrame(const AVFrame* decoded, std::uint32_t frameNumber, std::uint64_t nowUs,
                             ScreenVideoSink& sink) noexcept {
#ifdef _WIN32
        if (backend == VideoDecoderBackend::D3D11VA &&
            tryPublishD3D11ZeroCopy(decoded, frameNumber, nowUs, sink)) {
            return;
        }
#endif
        const AVFrame* cpuSource = decoded;
        if (decoded->hw_frames_ctx != nullptr) {
            av_frame_unref(swTransferFrame);
            if (av_hwframe_transfer_data(swTransferFrame, decoded, 0) < 0) { return; }
            swTransferFrame->width = decoded->width;
            swTransferFrame->height = decoded->height;
            cpuSource = swTransferFrame;
        }
        try {
            auto cpu = packCpuFrame(cpuSource);
            if (!cpu) { return; }
            PresentedVideoFrame presented{};
            presented.kind = PresentedVideoFrame::Kind::CpuNv12;
            presented.frameNumber = frameNumber;
            presented.presentedUs = nowUs;
            presented.cpu = std::move(cpu);
            sink.publish(std::move(presented));
        } catch (...) { ++cpuAllocDrops; }
    }
};

std::vector<models::ViewerVideoDto> probeViewerVideoCapabilities() {
    std::vector<models::ViewerVideoDto> out;
    struct Candidate {
        const char* name;
        AVCodecID id;
    };
    constexpr std::array<Candidate, 2> kCodecs{{
        {"hevc", AV_CODEC_ID_HEVC},
        {"h264", AV_CODEC_ID_H264},
    }};

    for (const Candidate& candidate : kCodecs) {
        bool hwOpened = false;
        bool swOpened = false;
        for (std::uint32_t step = 0U; step < kVideoDecoderLadderSteps; ++step) {
            const VideoDecoderBackend backend = backendForStep(step);
            if (!tryProbeCodecStep(candidate.id, backend)) { continue; }
            if (backend == VideoDecoderBackend::Software) {
                swOpened = true;
            } else {
                hwOpened = true;
            }
            break;
        }
        if (!hwOpened && !swOpened) { continue; }

        models::ViewerVideoDto cap;
        cap.codec = QString::fromLatin1(candidate.name);
        cap.maxWidth = hwOpened ? kHwMaxWidth : kSwMaxWidth;
        cap.maxHeight = hwOpened ? kHwMaxHeight : kSwMaxHeight;
        cap.maxFps = hwOpened ? kHwMaxFps : kSwMaxFps;
        out.push_back(std::move(cap));
    }
    return out;
}

ScreenVideoDecoder::ScreenVideoDecoder(std::string codec, dish::screen::DecoderLink& link,
                                       dish::screen::ViewerCounters& counters,
                                       const dish::screen::StreamClock& clock,
                                       ScreenVideoSink& sink, VideoDecoderLadder& ladder)
    : codec_(std::move(codec)), link_(link), counters_(counters), clock_(clock), sink_(sink),
      ladder_(ladder), session_(std::make_unique<CodecSession>()) {}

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
    return stopping_.load(std::memory_order_seq_cst) || !link_.ready.empty();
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
            feedReadyFrames();
            if (running_) {
                session_->load.judge(link_.ready.depth(), clock_.nowUs());
                if (publishLoadState() && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
            }
        }
        wake_.sleepUnlessFor([this] { return hasWork(); }, sleepMs());
    }

    closeSession();
    sink_.clear();
}

bool ScreenVideoDecoder::openStep(std::uint32_t step) {
    closeSession();
    const AVCodecID codecId = codecIdFromName(codec_);
    if (codecId == AV_CODEC_ID_NONE) { return false; }

    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (codec == nullptr) { return false; }

    const VideoDecoderBackend backend = backendForStep(step);
    const AVHWDeviceType hwType = hwDeviceTypeFor(backend);
    if (!decoderSupportsHwType(codec, hwType)) { return false; }

    if (hwType != AV_HWDEVICE_TYPE_NONE) {
        if (av_hwdevice_ctx_create(&session_->hwDeviceCtx, hwType, nullptr, nullptr, 0) < 0) {
            closeSession();
            return false;
        }
#ifdef _WIN32
        if (backend == VideoDecoderBackend::D3D11VA && session_->hwDeviceCtx != nullptr) {
            if (!d3d11DeviceSupportsCodec(session_->hwDeviceCtx, codecId)) {
                closeSession();
                return false;
            }
            auto* const hwDev = reinterpret_cast<AVHWDeviceContext*>(session_->hwDeviceCtx->data);
            auto* const d3dCtx = static_cast<AVD3D11VADeviceContext*>(hwDev->hwctx);
            if (d3dCtx != nullptr && d3dCtx->device_context != nullptr) {
                Microsoft::WRL::ComPtr<ID3D10Multithread> mt;
                if (SUCCEEDED(d3dCtx->device_context->QueryInterface(IID_PPV_ARGS(&mt))) &&
                    mt != nullptr) {
                    mt->SetMultithreadProtected(TRUE);
                }
            }
        }
#endif
    }

    session_->codecCtx = avcodec_alloc_context3(codec);
    session_->packet = av_packet_alloc();
    session_->frameCurrent = av_frame_alloc();
    session_->framePrevious = av_frame_alloc();
    session_->swTransferFrame = av_frame_alloc();
    if (session_->codecCtx == nullptr || session_->packet == nullptr ||
        session_->frameCurrent == nullptr || session_->framePrevious == nullptr ||
        session_->swTransferFrame == nullptr) {
        closeSession();
        return false;
    }

    session_->codecCtx->flags =
        static_cast<int>(static_cast<unsigned int>(session_->codecCtx->flags) |
                         static_cast<unsigned int>(AV_CODEC_FLAG_LOW_DELAY));
    session_->codecCtx->flags2 =
        static_cast<int>(static_cast<unsigned int>(session_->codecCtx->flags2) |
                         static_cast<unsigned int>(AV_CODEC_FLAG2_FAST));
    session_->backend = backend;

    if (session_->hwDeviceCtx != nullptr) {
        session_->codecCtx->hw_device_ctx = av_buffer_ref(session_->hwDeviceCtx);
        session_->formatChoice.wanted = hwPixelFormatFor(backend);
        session_->codecCtx->opaque = &session_->formatChoice;
        session_->codecCtx->get_format = chooseHwPixelFormat;
    } else {
        session_->codecCtx->thread_type = FF_THREAD_SLICE;
        const unsigned int hwThreads = std::thread::hardware_concurrency();
        const unsigned int sliceThreads = std::clamp(hwThreads / 2U, 1U, 8U);
        session_->codecCtx->thread_count = static_cast<int>(sliceThreads);
    }

    if (avcodec_open2(session_->codecCtx, codec, nullptr) != 0) {
        closeSession();
        return false;
    }

    activeBackend_.store(backend, std::memory_order_release);
    qCInfo(lcScreenDecoder) << "opened" << codec_.c_str() << "decoder on backend"
                            << videoDecoderBackendName(backend);
    return true;
}

void ScreenVideoDecoder::closeSession() noexcept {
    session_->close();
    running_ = false;
    counters_.decoderRunning.store(false, std::memory_order_relaxed);
    if (publishLoadState() && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
}

void ScreenVideoDecoder::feedReadyFrames() noexcept {
    dish::screen::ReadyFrame ready;
    while (running_ && link_.ready.tryPop(ready)) {
        if (ready.life != life_) {
            link_.givenBack.tryPush(ready.slot);
            continue;
        }
        const std::size_t needed =
            ready.length + static_cast<std::size_t>(AV_INPUT_BUFFER_PADDING_SIZE);
        bool sentOk = false;
        try {
            if (session_->packetBuf.size() < needed) { session_->packetBuf.resize(needed); }
            std::memcpy(session_->packetBuf.data(), ready.bytes, ready.length);
            std::memset(session_->packetBuf.data() + ready.length, 0,
                        static_cast<std::size_t>(AV_INPUT_BUFFER_PADDING_SIZE));

            av_packet_unref(session_->packet);
            session_->packet->data = session_->packetBuf.data();
            session_->packet->size = static_cast<int>(ready.length);
            session_->packet->pts = static_cast<std::int64_t>(ready.frame);
            session_->packet->dts = static_cast<std::int64_t>(ready.frame);

            const int sendRc = avcodec_send_packet(session_->codecCtx, session_->packet);
            sentOk = (sendRc == 0 || sendRc == AVERROR(EAGAIN));
        } catch (...) { sentOk = false; }
        link_.givenBack.tryPush(ready.slot);
        isOwed_ = true;
        session_->load.given(ready.frame, clock_.nowUs());

        if (!sentOk) {
            endRun(Ending::Failed);
            return;
        }
        drainDecodedFrames();
    }
}

void ScreenVideoDecoder::drainDecodedFrames() noexcept {
    bool notifyLane = false;
    bool hasLatest = false;
    std::uint32_t latestFrameNum = 0U;
    std::uint64_t latestNowUs = 0U;

    while (running_) {
        av_frame_unref(session_->frameCurrent);
        const int rc = avcodec_receive_frame(session_->codecCtx, session_->frameCurrent);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) { break; }
        if (rc < 0) {
            av_frame_unref(session_->framePrevious);
            endRun(Ending::Failed);
            return;
        }

        const std::uint64_t nowUs = clock_.nowUs();
        const auto frameNum = session_->frameCurrent->pts >= 0
                                  ? static_cast<std::uint32_t>(session_->frameCurrent->pts)
                                  : 0U;

        if (hasLatest) {
            // An even newer picture already emerged from the decoder; retire
            // the earlier one unshown so latency never queues up.
            session_->load.left(latestFrameNum, latestNowUs);
            link_.decoded.tryPush(dish::screen::DecodedFrame{latestFrameNum, false, latestNowUs});
        }
        std::swap(session_->frameCurrent, session_->framePrevious);
        hasLatest = true;
        latestFrameNum = frameNum;
        latestNowUs = nowUs;
    }

    if (hasLatest) {
        session_->publishDecodedFrame(session_->framePrevious, latestFrameNum, latestNowUs, sink_);
        av_frame_unref(session_->framePrevious);

        session_->load.left(latestFrameNum, latestNowUs);
        session_->load.judge(link_.ready.depth(), latestNowUs);
        notifyLane = publishLoadState() || session_->load.isBehind();
        link_.decoded.tryPush(dish::screen::DecodedFrame{latestFrameNum, true, latestNowUs});
    }

    if (notifyLane && laneHasNews_ != nullptr) { laneHasNews_(laneContext_); }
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
    ladder_.shortRuns = wasShort ? (ladder_.shortRuns + 1U) : 0U;
    if (ending == Ending::Stopped || !showed || ladder_.shortRuns >= kMostShortRuns) { stepDown(); }
    if (showed && !wasShort) { pauseUs_ = 0U; }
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
    pauseUs_ = pauseUs_ == 0U ? kFirstPauseUs : std::min(pauseUs_ * 2ULL, kLongestPauseUs);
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
    const std::uint16_t decode10us = session_->load.decode10us();
    link_.decode10us.store(decode10us, std::memory_order_relaxed);
    if (behind == link_.behind.load(std::memory_order_relaxed)) { return false; }
    link_.behind.store(behind, std::memory_order_release);
    return true;
}

} // namespace dish::source::screen
