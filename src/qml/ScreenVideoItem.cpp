// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ScreenVideoItem.h"

#include "core/screen/AspectFit.h"
#include "UI/DishTokens.h"

#include <QColor>
#include <QMatrix4x4>
#include <QMetaObject>
#include <QPointer>
#include <QQuickWindow>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGNode>
#include <QSGRendererInterface>
#include <QSGSimpleRectNode>
#include <QSGTexture>
#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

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

namespace dish::qml {

namespace {

constexpr int kUniformBufferBytes = 80;
constexpr int kOpacityOffset = 64;
constexpr int kIsP010Offset = 68;
constexpr int kPadOffset = 72;
constexpr std::size_t kMaxCachedSharedSlots = 4U;

QColor pictureGroundColor() {
    const auto rgb = dish::tokens::dark().pictureGround;
    return QColor::fromRgb(static_cast<QRgb>(rgb));
}

class Nv12Material final : public QSGMaterial {
  public:
    Nv12Material() { setFlag(Blending, false); }

    QSGMaterialType* type() const override {
        static QSGMaterialType kType;
        return &kType;
    }

    QSGMaterialShader* createShader(QSGRendererInterface::RenderMode renderMode) const override;

    int compare(const QSGMaterial* other) const override {
        const auto* o = static_cast<const Nv12Material*>(other);
        if (yTex_ != o->yTex_) { return yTex_ < o->yTex_ ? -1 : 1; }
        if (uvTex_ != o->uvTex_) { return uvTex_ < o->uvTex_ ? -1 : 1; }
        if (isP010_ != o->isP010_) { return isP010_ ? 1 : -1; }
        return 0;
    }

    void setTextures(QSGTexture* yTex, QSGTexture* uvTex, bool isP010,
                     std::shared_ptr<const source::screen::CpuVideoFrame> pendingCpu) {
        yTex_ = yTex;
        uvTex_ = uvTex;
        isP010_ = isP010;
        pendingCpu_ = std::move(pendingCpu);
        yUploadPending_ = pendingCpu_ != nullptr;
        uvUploadPending_ = pendingCpu_ != nullptr;
    }

    QSGTexture* yTexture() const noexcept { return yTex_; }
    QSGTexture* uvTexture() const noexcept { return uvTex_; }
    bool isP010() const noexcept { return isP010_; }

    std::shared_ptr<const source::screen::CpuVideoFrame> takeCpuForY() noexcept {
        if (!yUploadPending_) { return nullptr; }
        yUploadPending_ = false;
        return pendingCpu_;
    }

    std::shared_ptr<const source::screen::CpuVideoFrame> takeCpuForUv() noexcept {
        if (!uvUploadPending_) { return nullptr; }
        uvUploadPending_ = false;
        auto frame = pendingCpu_;
        if (!yUploadPending_) { pendingCpu_.reset(); }
        return frame;
    }

  private:
    QSGTexture* yTex_ = nullptr;
    QSGTexture* uvTex_ = nullptr;
    bool isP010_ = false;
    bool yUploadPending_ = false;
    bool uvUploadPending_ = false;
    std::shared_ptr<const source::screen::CpuVideoFrame> pendingCpu_;
};

class Nv12MaterialShader final : public QSGMaterialShader {
  public:
    Nv12MaterialShader() {
        setShaderFileName(VertexStage, QStringLiteral(":/shaders/screen_nv12.vert.qsb"));
        setShaderFileName(FragmentStage, QStringLiteral(":/shaders/screen_nv12.frag.qsb"));
    }

    bool updateUniformData(RenderState& state, QSGMaterial* newMaterial,
                           QSGMaterial* oldMaterial) override {
        bool changed = false;
        QByteArray* buf = state.uniformData();
        if (buf == nullptr || buf->size() < kUniformBufferBytes) { return false; }

        if (state.isMatrixDirty()) {
            const QMatrix4x4 matrix = state.combinedMatrix();
            std::memcpy(buf->data(), matrix.constData(), 64U);
            changed = true;
        }
        if (state.isOpacityDirty()) {
            const float opacity = state.opacity();
            std::memcpy(buf->data() + kOpacityOffset, &opacity, sizeof(opacity));
            changed = true;
        }

        const auto* mat = static_cast<const Nv12Material*>(newMaterial);
        const auto* prev = static_cast<const Nv12Material*>(oldMaterial);
        if (prev == nullptr || prev->isP010() != mat->isP010()) {
            const float isP010 = mat->isP010() ? 1.0F : 0.0F;
            const std::array<float, 2> pad{0.0F, 0.0F};
            std::memcpy(buf->data() + kIsP010Offset, &isP010, sizeof(isP010));
            std::memcpy(buf->data() + kPadOffset, pad.data(), sizeof(pad));
            changed = true;
        }
        return changed;
    }

    void updateSampledImage(RenderState& state, int binding, QSGTexture** texture,
                            QSGMaterial* newMaterial, QSGMaterial* /*oldMaterial*/) override {
        auto* mat = static_cast<Nv12Material*>(newMaterial);
        if (mat == nullptr || texture == nullptr) { return; }

        if (binding == 1) {
            QSGTexture* tex = mat->yTexture();
            if (auto cpu = mat->takeCpuForY(); cpu != nullptr && tex != nullptr) {
                if (QRhiTexture* rhiTex = tex->rhiTexture(); rhiTex != nullptr) {
                    if (QRhiResourceUpdateBatch* batch = state.resourceUpdateBatch();
                        batch != nullptr) {
                        QRhiTextureSubresourceUploadDescription subres(
                            cpu->yPlane.data(), static_cast<quint32>(cpu->yPlane.size()));
                        subres.setDataStride(cpu->yStride);
                        const QRhiTextureUploadDescription upload(
                            QRhiTextureUploadEntry(0, 0, subres));
                        batch->uploadTexture(rhiTex, upload);
                    }
                }
            }
            *texture = tex;
            return;
        }

        if (binding == 2) {
            QSGTexture* tex = mat->uvTexture();
            if (auto cpu = mat->takeCpuForUv(); cpu != nullptr && tex != nullptr) {
                if (QRhiTexture* rhiTex = tex->rhiTexture(); rhiTex != nullptr) {
                    if (QRhiResourceUpdateBatch* batch = state.resourceUpdateBatch();
                        batch != nullptr) {
                        QRhiTextureSubresourceUploadDescription subres(
                            cpu->uvPlane.data(), static_cast<quint32>(cpu->uvPlane.size()));
                        subres.setDataStride(cpu->uvStride);
                        const QRhiTextureUploadDescription upload(
                            QRhiTextureUploadEntry(0, 0, subres));
                        batch->uploadTexture(rhiTex, upload);
                    }
                }
            }
            *texture = tex;
        }
    }
};

QSGMaterialShader* Nv12Material::createShader(QSGRendererInterface::RenderMode) const {
    return new Nv12MaterialShader();
}

// Root scene-graph node for ScreenVideoItem:
//   child 0: solid pictureGround (#000000) letterbox background
//   child 1: centered aspect-fit NV12/P010 video quad
class ScreenVideoNode final : public QSGNode {
  public:
    explicit ScreenVideoNode(QQuickWindow* window)
        : window_(window), background_(new QSGSimpleRectNode(QRectF(), pictureGroundColor())),
          videoNode_(std::make_unique<QSGGeometryNode>()),
          videoGeometry_(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4),
          videoMaterial_(new Nv12Material()) {
        videoGeometry_.setDrawingMode(QSGGeometry::DrawTriangleStrip);
        videoNode_->setFlag(QSGNode::OwnedByParent, false);
        videoNode_->setGeometry(&videoGeometry_);
        videoNode_->setMaterial(videoMaterial_);
        videoNode_->setFlag(QSGNode::OwnsMaterial, true);

        appendChildNode(background_);

        if (window_ != nullptr) {
            afterRenderingConn_ = QObject::connect(
                window_, &QQuickWindow::afterRendering, window_,
                [this] { releaseActiveKeyedMutex(); }, Qt::DirectConnection);
        }
    }

    ~ScreenVideoNode() override {
        QObject::disconnect(afterRenderingConn_);
        setVideoAttached(false);
        videoNode_.reset();
        releaseActiveKeyedMutex();
        clearGpuCache();
        cpuYTex_.reset();
        cpuUvTex_.reset();
    }

    void updateBounds(const QRectF& bounds) {
        if (bounds_ == bounds) { return; }
        bounds_ = bounds;
        background_->setRect(bounds_);
        updateVideoGeometry();
    }

    bool applyFrame(const source::screen::PresentedVideoFrame& frame, bool& hasPictureOut,
                    int& widthOut, int& heightOut, bool& zeroCopyOut) {
        releaseActiveKeyedMutex();

        if (frame.kind == source::screen::PresentedVideoFrame::Kind::Empty) {
            hasPicture_ = false;
            videoWidth_ = 0;
            videoHeight_ = 0;
            zeroCopy_ = false;
            setVideoAttached(false);
            videoMaterial_->setTextures(nullptr, nullptr, false, nullptr);
            updateVideoGeometry();
            hasPictureOut = false;
            widthOut = 0;
            heightOut = 0;
            zeroCopyOut = false;
            return true;
        }

        if (frame.kind == source::screen::PresentedVideoFrame::Kind::SharedD3D11 &&
            applySharedD3D11(frame.gpu)) {
            hasPicture_ = true;
            videoWidth_ = static_cast<int>(frame.gpu.width);
            videoHeight_ = static_cast<int>(frame.gpu.height);
            zeroCopy_ = true;
            setVideoAttached(true);
            updateVideoGeometry();
            videoNode_->markDirty(QSGNode::DirtyMaterial);
            hasPictureOut = true;
            widthOut = videoWidth_;
            heightOut = videoHeight_;
            zeroCopyOut = true;
            return true;
        }

        if (frame.kind == source::screen::PresentedVideoFrame::Kind::CpuNv12 &&
            frame.cpu != nullptr && applyCpuFrame(frame.cpu)) {
            hasPicture_ = true;
            videoWidth_ = static_cast<int>(frame.cpu->width);
            videoHeight_ = static_cast<int>(frame.cpu->height);
            zeroCopy_ = false;
            setVideoAttached(true);
            updateVideoGeometry();
            videoNode_->markDirty(QSGNode::DirtyMaterial);
            hasPictureOut = true;
            widthOut = videoWidth_;
            heightOut = videoHeight_;
            zeroCopyOut = false;
            return true;
        }

        hasPictureOut = hasPicture_;
        widthOut = videoWidth_;
        heightOut = videoHeight_;
        zeroCopyOut = zeroCopy_;
        return false;
    }

  private:
    void setVideoAttached(bool attached) {
        if (videoAttached_ == attached || !videoNode_) { return; }
        if (attached) {
            appendChildNode(videoNode_.get());
        } else {
            removeChildNode(videoNode_.get());
        }
        videoAttached_ = attached;
    }

    void updateVideoGeometry() {
        const QRectF target =
            hasPicture_
                ? ScreenVideoItem::computeAspectFitRect(bounds_.size(), videoWidth_, videoHeight_)
                : QRectF(0.0, 0.0, 0.0, 0.0);
        QSGGeometry::updateTexturedRectGeometry(&videoGeometry_, target,
                                                QRectF(0.0, 0.0, 1.0, 1.0));
        videoNode_->markDirty(QSGNode::DirtyGeometry);
    }

    void releaseActiveKeyedMutex() noexcept {
#ifdef _WIN32
        if (activeKeyedMutex_ != nullptr) {
            activeKeyedMutex_->ReleaseSync(0ULL);
            activeKeyedMutex_.Reset();
        }
#endif
    }

    void clearGpuCache() {
#ifdef _WIN32
        sharedCache_.clear();
        cachedGeneration_ = 0U;
#endif
    }

    bool applySharedD3D11(const source::screen::SharedVideoSurface& surface) {
#ifdef _WIN32
        if (window_ == nullptr || surface.sharedNtHandle == nullptr || surface.width < 2U ||
            surface.height < 2U) {
            return false;
        }
        QSGRendererInterface* rif = window_->rendererInterface();
        if (rif == nullptr || rif->graphicsApi() != QSGRendererInterface::Direct3D11) {
            return false;
        }
        QRhi* rhi = window_->rhi();
        if (rhi == nullptr) { return false; }

        auto* rawDevice = static_cast<ID3D11Device*>(
            rif->getResource(window_, QSGRendererInterface::DeviceResource));
        if (rawDevice == nullptr) { return false; }

        Microsoft::WRL::ComPtr<ID3D11Device1> device1;
        if (FAILED(rawDevice->QueryInterface(IID_PPV_ARGS(&device1))) || device1 == nullptr) {
            return false;
        }

        if (surface.generation != cachedGeneration_) {
            sharedCache_.clear();
            cachedGeneration_ = surface.generation;
        }

        SharedSlot* slot = nullptr;
        for (auto& existing : sharedCache_) {
            if (existing.surfaceId == surface.surfaceId) {
                slot = &existing;
                break;
            }
        }

        if (slot == nullptr) {
            if (sharedCache_.size() >= kMaxCachedSharedSlots) { sharedCache_.clear(); }
            SharedSlot entry{};
            entry.surfaceId = surface.surfaceId;
            if (FAILED(device1->OpenSharedResource1(static_cast<HANDLE>(surface.sharedNtHandle),
                                                    IID_PPV_ARGS(&entry.d3dTex))) ||
                entry.d3dTex == nullptr) {
                return false;
            }
            if (FAILED(entry.d3dTex.As(&entry.keyedMutex)) || entry.keyedMutex == nullptr) {
                return false;
            }

            const QRhiTexture::Format yFmt = surface.isP010 ? QRhiTexture::R16 : QRhiTexture::R8;
            const QRhiTexture::Format uvFmt = surface.isP010 ? QRhiTexture::RG16 : QRhiTexture::RG8;
            const QSize ySize(static_cast<int>(surface.width), static_cast<int>(surface.height));
            const QSize uvSize(static_cast<int>(surface.width / 2U),
                               static_cast<int>(surface.height / 2U));

            QRhiTexture* yRhi = rhi->newTexture(yFmt, ySize, 1, {});
            QRhiTexture* uvRhi = rhi->newTexture(uvFmt, uvSize, 1, {});
            const QRhiTexture::NativeTexture native{
                static_cast<quint64>(reinterpret_cast<std::uintptr_t>(entry.d3dTex.Get())), 0};
            if (yRhi == nullptr || uvRhi == nullptr || !yRhi->createFrom(native) ||
                !uvRhi->createFrom(native)) {
                delete yRhi;
                delete uvRhi;
                return false;
            }

            entry.yTex.reset(window_->createTextureFromRhiTexture(yRhi));
            entry.uvTex.reset(window_->createTextureFromRhiTexture(uvRhi));
            if (!entry.yTex || !entry.uvTex) { return false; }

            entry.yTex->setFiltering(QSGTexture::Linear);
            entry.yTex->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            entry.yTex->setVerticalWrapMode(QSGTexture::ClampToEdge);
            entry.uvTex->setFiltering(QSGTexture::Linear);
            entry.uvTex->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            entry.uvTex->setVerticalWrapMode(QSGTexture::ClampToEdge);

            sharedCache_.push_back(std::move(entry));
            slot = &sharedCache_.back();
        }

        // Non-blocking acquire: never stall Qt's render thread.
        if (slot->keyedMutex->AcquireSync(1ULL, 0UL) != S_OK) { return false; }

        activeKeyedMutex_ = slot->keyedMutex;
        videoMaterial_->setTextures(slot->yTex.get(), slot->uvTex.get(), surface.isP010, nullptr);
        return true;
#else
        static_cast<void>(surface);
        return false;
#endif
    }

    bool applyCpuFrame(const std::shared_ptr<const source::screen::CpuVideoFrame>& cpu) {
        if (window_ == nullptr || cpu == nullptr || cpu->width < 2U || cpu->height < 2U) {
            return false;
        }
        QRhi* rhi = window_->rhi();
        if (rhi == nullptr) { return false; }

        if (!cpuYTex_ || !cpuUvTex_ || cpuWidth_ != cpu->width || cpuHeight_ != cpu->height ||
            cpuIsP010_ != cpu->isP010) {
            cpuYTex_.reset();
            cpuUvTex_.reset();

            const QRhiTexture::Format yFmt = cpu->isP010 ? QRhiTexture::R16 : QRhiTexture::R8;
            const QRhiTexture::Format uvFmt = cpu->isP010 ? QRhiTexture::RG16 : QRhiTexture::RG8;
            const QSize ySize(static_cast<int>(cpu->width), static_cast<int>(cpu->height));
            const QSize uvSize(static_cast<int>(cpu->width / 2U),
                               static_cast<int>(cpu->height / 2U));

            QRhiTexture* yRhi = rhi->newTexture(yFmt, ySize, 1, {});
            QRhiTexture* uvRhi = rhi->newTexture(uvFmt, uvSize, 1, {});
            if (yRhi == nullptr || uvRhi == nullptr || !yRhi->create() || !uvRhi->create()) {
                delete yRhi;
                delete uvRhi;
                return false;
            }
            cpuYTex_.reset(window_->createTextureFromRhiTexture(yRhi));
            cpuUvTex_.reset(window_->createTextureFromRhiTexture(uvRhi));
            if (!cpuYTex_ || !cpuUvTex_) {
                cpuYTex_.reset();
                cpuUvTex_.reset();
                return false;
            }
            cpuYTex_->setFiltering(QSGTexture::Linear);
            cpuYTex_->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            cpuYTex_->setVerticalWrapMode(QSGTexture::ClampToEdge);
            cpuUvTex_->setFiltering(QSGTexture::Linear);
            cpuUvTex_->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            cpuUvTex_->setVerticalWrapMode(QSGTexture::ClampToEdge);

            cpuWidth_ = cpu->width;
            cpuHeight_ = cpu->height;
            cpuIsP010_ = cpu->isP010;
        }

        videoMaterial_->setTextures(cpuYTex_.get(), cpuUvTex_.get(), cpu->isP010, cpu);
        return true;
    }

#ifdef _WIN32
    struct SharedSlot {
        std::uint64_t surfaceId = 0U;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> d3dTex;
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
        std::unique_ptr<QSGTexture> yTex;
        std::unique_ptr<QSGTexture> uvTex;
    };
#endif

    QPointer<QQuickWindow> window_;
    QMetaObject::Connection afterRenderingConn_;
    QSGSimpleRectNode* background_ = nullptr;
    std::unique_ptr<QSGGeometryNode> videoNode_;
    QSGGeometry videoGeometry_;
    Nv12Material* videoMaterial_ = nullptr;
    bool videoAttached_ = false;

    QRectF bounds_;
    bool hasPicture_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    bool zeroCopy_ = false;

#ifdef _WIN32
    std::vector<SharedSlot> sharedCache_;
    std::uint64_t cachedGeneration_ = 0U;
    Microsoft::WRL::ComPtr<IDXGIKeyedMutex> activeKeyedMutex_;
#endif

    std::unique_ptr<QSGTexture> cpuYTex_;
    std::unique_ptr<QSGTexture> cpuUvTex_;
    std::uint32_t cpuWidth_ = 0U;
    std::uint32_t cpuHeight_ = 0U;
    bool cpuIsP010_ = false;
};

} // namespace

ScreenVideoItem::ScreenVideoItem(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

ScreenVideoItem::~ScreenVideoItem() { setSink(nullptr); }

void ScreenVideoItem::setSink(source::screen::ScreenVideoSink* sink) {
    if (sink_ == sink) { return; }
    if (sink_ != nullptr) { sink_->setFrameReadyCallback({}); }
    sink_ = sink;
    lastSerial_ = 0U;
    if (sink_ != nullptr) {
        QPointer<ScreenVideoItem> self(this);
        sink_->setFrameReadyCallback([self] {
            if (self != nullptr) { self->requestFrameRepaint(); }
        });
    } else {
        updateMetadata(false, 0, 0, false);
    }
    update();
}

QRectF ScreenVideoItem::computeAspectFitRect(const QSizeF& bounds, int videoWidth,
                                             int videoHeight) {
    const auto fit =
        dish::screen::computeAspectFit(bounds.width(), bounds.height(), videoWidth, videoHeight);
    return {fit.x, fit.y, fit.width, fit.height};
}

void ScreenVideoItem::requestFrameRepaint() {
    QMetaObject::invokeMethod(this, &QQuickItem::update, Qt::QueuedConnection);
}

void ScreenVideoItem::updateMetadata(bool hasFrame, int width, int height, bool zeroCopy) {
    if (hasFrame_ == hasFrame && videoWidth_ == width && videoHeight_ == height &&
        zeroCopyActive_ == zeroCopy) {
        return;
    }
    hasFrame_ = hasFrame;
    videoWidth_ = width;
    videoHeight_ = height;
    zeroCopyActive_ = zeroCopy;
    emit frameMetadataChanged();
}

QSGNode* ScreenVideoItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    auto* node = static_cast<ScreenVideoNode*>(oldNode);
    if (node == nullptr) { node = new ScreenVideoNode(window()); }

    node->updateBounds(boundingRect());

    if (sink_ != nullptr) {
        source::screen::PresentedVideoFrame frame;
        std::uint64_t serial = 0U;
        if (sink_->takePending(frame, serial) && serial != lastSerial_) {
            lastSerial_ = serial;
            bool hasPic = false;
            int w = 0;
            int h = 0;
            bool zeroCopy = false;
            if (node->applyFrame(frame, hasPic, w, h, zeroCopy)) {
                QPointer<ScreenVideoItem> self(this);
                QMetaObject::invokeMethod(
                    this,
                    [self, hasPic, w, h, zeroCopy] {
                        if (self != nullptr) { self->updateMetadata(hasPic, w, h, zeroCopy); }
                    },
                    Qt::QueuedConnection);
            }
        }
    }
    return node;
}

void ScreenVideoItem::releaseResources() { lastSerial_ = 0U; }

} // namespace dish::qml
