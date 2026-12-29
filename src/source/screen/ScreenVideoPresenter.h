// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure, testable GPU/CPU texture cache and DXGI keyed-mutex ownership state
// machine used by ScreenVideoItem's scene-graph node. Guarantees:
//   - Bound material textures are never destroyed before switching or detaching.
//   - Key 1 on the currently displayed DXGI shared slot stays held across UI
//     repaints/still frames until a newer slot is acquired, CPU/Empty replaces
//     it, or clear() runs.
//   - Non-D3D11 backends or shared-handle open failures notify the sink to fall
//     back to CPU frames without leaving dangling pointers.

#pragma once

#include "source/screen/ScreenVideoFrame.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace dish::source::screen {

template <typename Backend> class ScreenVideoPresenter {
  public:
    static constexpr std::size_t kMaxCachedSharedSlots = 4U;

    using TexturePtr = typename Backend::TexturePtr;
    using TextureRaw = typename Backend::TextureRaw;
    using SharedSlot = typename Backend::SharedSlot;
    using KeyedMutexHandle = typename Backend::KeyedMutexHandle;

    explicit ScreenVideoPresenter(Backend& backend) noexcept : backend_(backend) {}

    ~ScreenVideoPresenter() { clear(); }

    ScreenVideoPresenter(const ScreenVideoPresenter&) = delete;
    ScreenVideoPresenter& operator=(const ScreenVideoPresenter&) = delete;

    bool hasPicture() const noexcept { return hasPicture_; }
    int videoWidth() const noexcept { return videoWidth_; }
    int videoHeight() const noexcept { return videoHeight_; }
    bool zeroCopy() const noexcept { return zeroCopy_; }
    bool isHdr10() const noexcept { return isHdr10_; }
    bool isFullRange() const noexcept { return isFullRange_; }
    std::uint64_t activeSurfaceId() const noexcept { return activeSurfaceId_; }
    std::size_t cachedSharedCount() const noexcept { return sharedCache_.size(); }

    bool hasResourcesOrPicture() const noexcept {
        return hasPicture_ || !sharedCache_.empty() || backend_.hasKeyedMutex(activeKeyedMutex_) ||
               cpuYTex_ != nullptr || cpuUvTex_ != nullptr;
    }

    void clear() {
        backend_.setVideoAttached(false);
        backend_.bindMaterial(nullptr, nullptr, false, false, false, nullptr);
        releaseActiveKeyedMutex();
        clearGpuCache();
        cpuYTex_.reset();
        cpuUvTex_.reset();
        cpuWidth_ = 0U;
        cpuHeight_ = 0U;
        cpuIsP010_ = false;
        hasPicture_ = false;
        videoWidth_ = 0;
        videoHeight_ = 0;
        zeroCopy_ = false;
        isHdr10_ = false;
        isFullRange_ = false;
    }

    bool applyFrame(const PresentedVideoFrame& frame) {
        if (frame.kind == PresentedVideoFrame::Kind::Empty) {
            clear();
            return true;
        }

        if (frame.kind == PresentedVideoFrame::Kind::SharedD3D11) {
            if (!applySharedD3D11(frame.gpu)) { return false; }
            hasPicture_ = true;
            videoWidth_ = static_cast<int>(frame.gpu.width);
            videoHeight_ = static_cast<int>(frame.gpu.height);
            zeroCopy_ = true;
            isHdr10_ = frame.gpu.isHdr10;
            isFullRange_ = frame.gpu.isFullRange;
            backend_.setVideoAttached(true);
            backend_.markMaterialDirty();
            return true;
        }

        if (frame.kind == PresentedVideoFrame::Kind::CpuNv12 && frame.cpu != nullptr) {
            if (!applyCpuFrame(frame.cpu)) { return false; }
            hasPicture_ = true;
            videoWidth_ = static_cast<int>(frame.cpu->width);
            videoHeight_ = static_cast<int>(frame.cpu->height);
            zeroCopy_ = false;
            isHdr10_ = frame.cpu->isHdr10;
            isFullRange_ = frame.cpu->isFullRange;
            backend_.setVideoAttached(true);
            backend_.markMaterialDirty();
            return true;
        }

        return false;
    }

  private:
    void releaseActiveKeyedMutex() noexcept {
        if (backend_.hasKeyedMutex(activeKeyedMutex_)) {
            backend_.releaseKeyedMutex(activeKeyedMutex_);
            backend_.resetKeyedMutex(activeKeyedMutex_);
        }
        activeSurfaceId_ = 0U;
    }

    void clearGpuCache() {
        sharedCache_.clear();
        cachedGeneration_ = 0U;
    }

    bool applySharedD3D11(const SharedVideoSurface& surface) {
        if (surface.sharedNtHandle() == nullptr || surface.width < 2U || surface.height < 2U) {
            return false;
        }
        if (!backend_.isSharedD3D11Supported()) {
            backend_.onSharedD3D11Unsupported();
            return false;
        }

        SharedSlot* cached = nullptr;
        if (surface.generation == cachedGeneration_) {
            for (auto& existing : sharedCache_) {
                if (existing.surfaceId == surface.surfaceId) {
                    cached = &existing;
                    break;
                }
            }
        }

        if (cached != nullptr) {
            const bool alreadyHeld = (cached->surfaceId == activeSurfaceId_) &&
                                     backend_.hasKeyedMutex(activeKeyedMutex_);
            if (!alreadyHeld) {
                if (!backend_.acquireKeyedMutex(cached->keyedMutex)) { return false; }
                backend_.bindMaterial(cached->yTex.get(), cached->uvTex.get(), surface.isP010,
                                      surface.isHdr10, surface.isFullRange, nullptr);
                releaseActiveKeyedMutex();
                activeKeyedMutex_ = cached->keyedMutex;
                activeSurfaceId_ = cached->surfaceId;
            } else {
                backend_.bindMaterial(cached->yTex.get(), cached->uvTex.get(), surface.isP010,
                                      surface.isHdr10, surface.isFullRange, nullptr);
            }
            return true;
        }

        // Open and acquire the new shared slot into a local before modifying
        // sharedCache_, videoMaterial_, or activeKeyedMutex_, so any failure
        // leaves previously bound textures and mutex ownership intact.
        SharedSlot candidate{};
        candidate.surfaceId = surface.surfaceId;
        if (!backend_.openSharedSlot(surface, candidate)) {
            backend_.onSharedD3D11Unsupported();
            return false;
        }
        if (!backend_.acquireKeyedMutex(candidate.keyedMutex)) { return false; }

        backend_.bindMaterial(candidate.yTex.get(), candidate.uvTex.get(), surface.isP010,
                              surface.isHdr10, surface.isFullRange, nullptr);
        releaseActiveKeyedMutex();
        activeKeyedMutex_ = candidate.keyedMutex;
        activeSurfaceId_ = candidate.surfaceId;

        if (surface.generation != cachedGeneration_ ||
            sharedCache_.size() >= kMaxCachedSharedSlots) {
            sharedCache_.clear();
            cachedGeneration_ = surface.generation;
        }
        sharedCache_.push_back(std::move(candidate));
        return true;
    }

    bool applyCpuFrame(const std::shared_ptr<const CpuVideoFrame>& cpu) {
        if (cpu == nullptr || cpu->width < 2U || cpu->height < 2U) { return false; }

        const bool needRebuild = !cpuYTex_ || !cpuUvTex_ || cpuWidth_ != cpu->width ||
                                 cpuHeight_ != cpu->height || cpuIsP010_ != cpu->isP010;
        if (needRebuild) {
            TexturePtr newY{};
            TexturePtr newUv{};
            if (!backend_.createCpuTextures(cpu->width, cpu->height, cpu->isP010, newY, newUv)) {
                return false;
            }
            // Bind replacement textures BEFORE releasing the old ones or GPU
            // cache so the material never holds dangling pointers.
            backend_.bindMaterial(newY.get(), newUv.get(), cpu->isP010, cpu->isHdr10,
                                  cpu->isFullRange, cpu);
            cpuYTex_ = std::move(newY);
            cpuUvTex_ = std::move(newUv);
            cpuWidth_ = cpu->width;
            cpuHeight_ = cpu->height;
            cpuIsP010_ = cpu->isP010;
        } else {
            backend_.bindMaterial(cpuYTex_.get(), cpuUvTex_.get(), cpu->isP010, cpu->isHdr10,
                                  cpu->isFullRange, cpu);
        }

        releaseActiveKeyedMutex();
        clearGpuCache();
        return true;
    }

    Backend& backend_;
    bool hasPicture_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    bool zeroCopy_ = false;
    bool isHdr10_ = false;
    bool isFullRange_ = false;

    std::vector<SharedSlot> sharedCache_;
    std::uint64_t cachedGeneration_ = 0U;
    KeyedMutexHandle activeKeyedMutex_{};
    std::uint64_t activeSurfaceId_ = 0U;

    TexturePtr cpuYTex_{};
    TexturePtr cpuUvTex_{};
    std::uint32_t cpuWidth_ = 0U;
    std::uint32_t cpuHeight_ = 0U;
    bool cpuIsP010_ = false;
};

} // namespace dish::source::screen
