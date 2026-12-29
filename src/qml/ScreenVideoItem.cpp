// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ScreenVideoItem.h"

#include "UI/DishTokens.h"
#include "core/screen/AspectFit.h"
#include "core/screen/HdrColorMath.h"
#include "qml/DirectDxgiPresenter.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/ScreenVideoPresenter.h"

#include <QColor>
#include <QCoreApplication>
#include <QMatrix4x4>
#include <QMetaObject>
#include <QPointer>
#include <QQuickWindow>
#include <QScreen>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGNode>
#include <QSGRendererInterface>
#include <QSGSimpleRectNode>
#include <QSGTexture>
#include <rhi/qrhi.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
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

namespace dish::qml {

namespace {

constexpr int kUniformBufferBytes = 80;
constexpr int kOpacityOffset = 64;
constexpr int kIsP010Offset = 68;
constexpr int kRenderModeOffset = 72;
constexpr int kFullRangeOffset = 76;

QColor pictureGroundColor() { return QColor::fromRgb(DishTokens::kDark.pictureGround); }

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
        if (isFullRange_ != o->isFullRange_) { return isFullRange_ ? 1 : -1; }
        if (renderMode_ != o->renderMode_) { return renderMode_ < o->renderMode_ ? -1 : 1; }
        return 0;
    }

    void setTextures(QSGTexture* yTex, QSGTexture* uvTex, bool isP010, bool isFullRange,
                     dish::screen::DisplayRenderMode renderMode,
                     std::shared_ptr<const source::screen::CpuVideoFrame> pendingCpu) {
        yTex_ = yTex;
        uvTex_ = uvTex;
        isP010_ = isP010;
        isFullRange_ = isFullRange;
        renderMode_ = renderMode;
        pendingCpu_ = std::move(pendingCpu);
        yUploadPending_ = pendingCpu_ != nullptr;
        uvUploadPending_ = pendingCpu_ != nullptr;
    }

    QSGTexture* yTexture() const noexcept { return yTex_; }
    QSGTexture* uvTexture() const noexcept { return uvTex_; }
    bool isP010() const noexcept { return isP010_; }
    bool isFullRange() const noexcept { return isFullRange_; }
    dish::screen::DisplayRenderMode renderMode() const noexcept { return renderMode_; }
    void setRenderMode(dish::screen::DisplayRenderMode mode) noexcept { renderMode_ = mode; }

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
    bool isFullRange_ = false;
    dish::screen::DisplayRenderMode renderMode_ = dish::screen::DisplayRenderMode::SdrDirect;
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
        if (prev == nullptr || prev->isP010() != mat->isP010() ||
            prev->isFullRange() != mat->isFullRange() || prev->renderMode() != mat->renderMode()) {
            const float isP010 = mat->isP010() ? 1.0F : 0.0F;
            const auto renderMode =
                static_cast<float>(static_cast<std::uint8_t>(mat->renderMode()));
            const float isFullRange = mat->isFullRange() ? 1.0F : 0.0F;
            std::memcpy(buf->data() + kIsP010Offset, &isP010, sizeof(isP010));
            std::memcpy(buf->data() + kRenderModeOffset, &renderMode, sizeof(renderMode));
            std::memcpy(buf->data() + kFullRangeOffset, &isFullRange, sizeof(isFullRange));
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
    using TexturePtr = std::unique_ptr<QSGTexture>;
    using TextureRaw = QSGTexture*;
#ifdef _WIN32
    using KeyedMutexHandle = Microsoft::WRL::ComPtr<IDXGIKeyedMutex>;
    struct SharedSlot {
        std::uint64_t surfaceId = 0U;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> d3dTex;
        KeyedMutexHandle keyedMutex;
        TexturePtr yTex;
        TexturePtr uvTex;
    };
#else
    using KeyedMutexHandle = void*;
    struct SharedSlot {
        std::uint64_t surfaceId = 0U;
        KeyedMutexHandle keyedMutex = nullptr;
        TexturePtr yTex;
        TexturePtr uvTex;
    };
#endif

    explicit ScreenVideoNode(QQuickWindow* window)
        : window_(window), background_(new QSGSimpleRectNode(QRectF(), pictureGroundColor())),
          videoNode_(std::make_unique<QSGGeometryNode>()),
          videoGeometry_(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4),
          videoMaterial_(new Nv12Material()), presenter_(*this) {
        videoGeometry_.setDrawingMode(QSGGeometry::DrawTriangleStrip);
        videoNode_->setFlag(QSGNode::OwnedByParent, false);
        videoNode_->setGeometry(&videoGeometry_);
        videoNode_->setMaterial(videoMaterial_);
        videoNode_->setFlag(QSGNode::OwnsMaterial, true);

        appendChildNode(background_);
    }

    ~ScreenVideoNode() override {
        presenter_.clear();
        videoNode_.reset();
    }

    void updateBounds(const QRectF& bounds) {
        if (bounds_ == bounds) { return; }
        bounds_ = bounds;
        background_->setRect(bounds_);
        updateVideoGeometry();
    }

    // Receives GUI-thread-probed display HDR10 status lock-free on each sync;
    // updates the shader render mode immediately even on a paused/still frame.
    void setDisplayHdrActive(bool active) {
        if (displayHdrActive_ == active) { return; }
        displayHdrActive_ = active;
        if (!presenter_.hasPicture()) { return; }
        const auto mode = computeRenderMode(presenter_.isHdr10());
        if (videoMaterial_->renderMode() != mode) {
            videoMaterial_->setRenderMode(mode);
            markMaterialDirty();
        }
    }

    bool hasResourcesOrPicture() const noexcept { return presenter_.hasResourcesOrPicture(); }

    void clearDisplayedFrame() {
        presenter_.clear();
        metadataNotified_ = false;
        updateVideoGeometry();
    }

    bool applyFrame(const source::screen::PresentedVideoFrame& frame, bool& hasPictureOut,
                    int& widthOut, int& heightOut, bool& zeroCopyOut, bool& hdr10Out,
                    bool& disableSharedOut) {
        sharedUnsupportedFlag_ = false;
        const bool ok = presenter_.applyFrame(frame);
        disableSharedOut = sharedUnsupportedFlag_;
        if (ok) { updateVideoGeometry(); }
        hasPictureOut = presenter_.hasPicture();
        widthOut = presenter_.videoWidth();
        heightOut = presenter_.videoHeight();
        zeroCopyOut = presenter_.zeroCopy();
        hdr10Out = presenter_.isHdr10();
        return ok;
    }

    // Tracks last GUI-thread metadata snapshot notified from this render node
    // so steady-state frames post zero QMetaCallEvent allocations.
    bool consumeMetadataChange(bool hasPic, int width, int height, bool zeroCopy,
                               bool hdr10) noexcept {
        if (metadataNotified_ && lastNotifiedHasPic_ == hasPic && lastNotifiedWidth_ == width &&
            lastNotifiedHeight_ == height && lastNotifiedZeroCopy_ == zeroCopy &&
            lastNotifiedHdr10_ == hdr10) {
            return false;
        }
        metadataNotified_ = true;
        lastNotifiedHasPic_ = hasPic;
        lastNotifiedWidth_ = width;
        lastNotifiedHeight_ = height;
        lastNotifiedZeroCopy_ = zeroCopy;
        lastNotifiedHdr10_ = hdr10;
        return true;
    }

    // ── ScreenVideoPresenter Backend contract ────────────────────────────────

    bool isSharedD3D11Supported() const noexcept {
#ifdef _WIN32
        if (window_ == nullptr) { return false; }
        const QSGRendererInterface* rif = window_->rendererInterface();
        return rif != nullptr && rif->graphicsApi() == QSGRendererInterface::Direct3D11;
#else
        return false;
#endif
    }

    bool openSharedSlot(const source::screen::SharedVideoSurface& surface, SharedSlot& slotOut) {
#ifdef _WIN32
        if (window_ == nullptr || surface.sharedNtHandle() == nullptr) { return false; }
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

        SharedSlot entry{};
        entry.surfaceId = surface.surfaceId;
        if (FAILED(device1->OpenSharedResource1(static_cast<HANDLE>(surface.sharedNtHandle()),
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

        configureTexture(entry.yTex.get());
        configureTexture(entry.uvTex.get());
        slotOut = std::move(entry);
        return true;
#else
        static_cast<void>(surface);
        static_cast<void>(slotOut);
        return false;
#endif
    }

    bool acquireKeyedMutex(KeyedMutexHandle& mutex) const noexcept {
#ifdef _WIN32
        // Non-blocking acquire: never stall Qt's render thread. Key 1 stays held
        // across repaints until a newer slot is acquired, CPU/Empty replaces it,
        // or the node is cleared/destroyed.
        return mutex != nullptr && mutex->AcquireSync(1ULL, 0UL) == S_OK;
#else
        static_cast<void>(mutex);
        return false;
#endif
    }

    void releaseKeyedMutex(KeyedMutexHandle& mutex) const noexcept {
#ifdef _WIN32
        if (mutex != nullptr) { mutex->ReleaseSync(0ULL); }
#else
        static_cast<void>(mutex);
#endif
    }

    bool hasKeyedMutex(const KeyedMutexHandle& mutex) const noexcept { return mutex != nullptr; }

    void resetKeyedMutex(KeyedMutexHandle& mutex) const noexcept {
#ifdef _WIN32
        mutex.Reset();
#else
        mutex = nullptr;
#endif
    }

    bool createCpuTextures(std::uint32_t width, std::uint32_t height, bool isP010, TexturePtr& yOut,
                           TexturePtr& uvOut) {
        if (window_ == nullptr) { return false; }
        QRhi* rhi = window_->rhi();
        if (rhi == nullptr) { return false; }

        const QRhiTexture::Format yFmt = isP010 ? QRhiTexture::R16 : QRhiTexture::R8;
        const QRhiTexture::Format uvFmt = isP010 ? QRhiTexture::RG16 : QRhiTexture::RG8;
        const QSize ySize(static_cast<int>(width), static_cast<int>(height));
        const QSize uvSize(static_cast<int>(width / 2U), static_cast<int>(height / 2U));

        QRhiTexture* yRhi = rhi->newTexture(yFmt, ySize, 1, {});
        QRhiTexture* uvRhi = rhi->newTexture(uvFmt, uvSize, 1, {});
        if (yRhi == nullptr || uvRhi == nullptr || !yRhi->create() || !uvRhi->create()) {
            delete yRhi;
            delete uvRhi;
            return false;
        }
        TexturePtr newY(window_->createTextureFromRhiTexture(yRhi));
        TexturePtr newUv(window_->createTextureFromRhiTexture(uvRhi));
        if (!newY || !newUv) { return false; }

        configureTexture(newY.get());
        configureTexture(newUv.get());
        yOut = std::move(newY);
        uvOut = std::move(newUv);
        return true;
    }

    void bindMaterial(TextureRaw yTex, TextureRaw uvTex, bool isP010, bool isHdr10,
                      bool isFullRange,
                      std::shared_ptr<const source::screen::CpuVideoFrame> pendingCpu) {
        const auto mode = computeRenderMode(isHdr10);
        videoMaterial_->setTextures(yTex, uvTex, isP010, isFullRange, mode, std::move(pendingCpu));
    }

    void setVideoAttached(bool attached) {
        if (videoAttached_ == attached || !videoNode_) { return; }
        if (attached) {
            appendChildNode(videoNode_.get());
        } else {
            removeChildNode(videoNode_.get());
        }
        videoAttached_ = attached;
    }

    void markMaterialDirty() {
        if (videoNode_) { videoNode_->markDirty(QSGNode::DirtyMaterial); }
    }

    void onSharedD3D11Unsupported() noexcept { sharedUnsupportedFlag_ = true; }

  private:
    static void configureTexture(QSGTexture* tex) {
        tex->setFiltering(QSGTexture::Linear);
        tex->setHorizontalWrapMode(QSGTexture::ClampToEdge);
        tex->setVerticalWrapMode(QSGTexture::ClampToEdge);
    }

    dish::screen::SwapChainColorSpace detectSwapChainColorSpace() const noexcept {
        if (window_ == nullptr) { return dish::screen::SwapChainColorSpace::Sdr; }
        const QSGRendererInterface* rif = window_->rendererInterface();
        if (rif == nullptr) { return dish::screen::SwapChainColorSpace::Sdr; }
        auto* swapChain = static_cast<QRhiSwapChain*>(
            rif->getResource(window_, QSGRendererInterface::RhiSwapchainResource));
        if (swapChain == nullptr) { return dish::screen::SwapChainColorSpace::Sdr; }
        switch (swapChain->format()) {
        case QRhiSwapChain::HDR10:
            return dish::screen::SwapChainColorSpace::Hdr10PqBt2020;
        case QRhiSwapChain::HDRExtendedSrgbLinear:
            return dish::screen::SwapChainColorSpace::ScRgbLinear;
        case QRhiSwapChain::SDR:
        default:
            return dish::screen::SwapChainColorSpace::Sdr;
        }
    }

    dish::screen::DisplayRenderMode computeRenderMode(bool isHdr10) const noexcept {
        const auto swapSpace = detectSwapChainColorSpace();
        const bool effectiveDisplayHdr =
            displayHdrActive_ || swapSpace != dish::screen::SwapChainColorSpace::Sdr;
        const auto contentSpace = isHdr10 ? dish::screen::VideoColorSpace::Bt2020PqHdr10
                                          : dish::screen::VideoColorSpace::Bt709Sdr;
        return dish::screen::selectDisplayRenderMode(contentSpace, swapSpace, effectiveDisplayHdr);
    }

    void updateVideoGeometry() {
        const QRectF target =
            presenter_.hasPicture()
                ? ScreenVideoItem::computeAspectFitRect(bounds_.size(), presenter_.videoWidth(),
                                                        presenter_.videoHeight())
                : QRectF(0.0, 0.0, 0.0, 0.0);
        QSGGeometry::updateTexturedRectGeometry(&videoGeometry_, target,
                                                QRectF(0.0, 0.0, 1.0, 1.0));
        if (videoNode_) { videoNode_->markDirty(QSGNode::DirtyGeometry); }
    }

    QPointer<QQuickWindow> window_;
    QSGSimpleRectNode* background_ = nullptr;
    std::unique_ptr<QSGGeometryNode> videoNode_;
    QSGGeometry videoGeometry_;
    Nv12Material* videoMaterial_ = nullptr;
    bool videoAttached_ = false;
    QRectF bounds_;
    bool sharedUnsupportedFlag_ = false;
    bool displayHdrActive_ = false;
    bool metadataNotified_ = false;
    bool lastNotifiedHasPic_ = false;
    int lastNotifiedWidth_ = 0;
    int lastNotifiedHeight_ = 0;
    bool lastNotifiedZeroCopy_ = false;
    bool lastNotifiedHdr10_ = false;
    // Declared last so ~ScreenVideoPresenter() runs clear() while videoNode_
    // and videoMaterial_ are still alive.
    source::screen::ScreenVideoPresenter<ScreenVideoNode> presenter_;
};

// GUI-thread Win32 WM_DISPLAYCHANGE filter so runtime Windows HDR toggles
// refresh displayHdrState_ without touching DXGI on Qt's render thread.
class DisplayChangeEventFilter final : public QAbstractNativeEventFilter {
  public:
    explicit DisplayChangeEventFilter(ScreenVideoItem* owner) noexcept : owner_(owner) {}

    bool nativeEventFilter(const QByteArray& eventType, void* message,
                           qintptr* /*result*/) override {
#ifdef _WIN32
        if (owner_ == nullptr || message == nullptr) { return false; }
        if (eventType != QByteArrayLiteral("windows_generic_MSG") &&
            eventType != QByteArrayLiteral("windows_dispatcher_MSG")) {
            return false;
        }
        const auto* msg = static_cast<const MSG*>(message);
        if (msg->message == WM_DISPLAYCHANGE || msg->message == WM_DPICHANGED ||
            (msg->message == WM_ACTIVATE && LOWORD(msg->wParam) != WA_INACTIVE)) {
            owner_->handleDisplayOrDpiEvent();
        }
#else
        static_cast<void>(eventType);
        static_cast<void>(message);
#endif
        return false;
    }

  private:
    ScreenVideoItem* owner_ = nullptr;
};

} // namespace

ScreenVideoItem::ScreenVideoItem(QQuickItem* parent)
    : QQuickItem(parent), directPresenter_(std::make_unique<DirectDxgiPresenter>()) {
    setFlag(ItemHasContents, true);
    QPointer<ScreenVideoItem> self(this);
    directPresenter_->setCallbacks(
        [self](bool hasPic, int w, int h, bool zeroCopy, bool hdr10) {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self, hasPic, w, h, zeroCopy, hdr10] {
                    if (self != nullptr) {
                        if (hasPic && zeroCopy) { self->fallbackBudget_.recordSuccess(); }
                        self->updateMetadata(hasPic, w, h, zeroCopy, hdr10);
                    }
                },
                Qt::QueuedConnection);
        },
        [self] {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(self, &ScreenVideoItem::onDirectFallback,
                                      Qt::QueuedConnection);
        },
        [self] {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(self, &ScreenVideoItem::syncCursorFromSink,
                                      Qt::QueuedConnection);
        });
    displayChangeFilter_ = std::make_unique<DisplayChangeEventFilter>(this);
    if (auto* app = QCoreApplication::instance(); app != nullptr) {
        app->installNativeEventFilter(displayChangeFilter_.get());
    }
    directRetryTimer_.setSingleShot(true);
    directRetryTimer_.setTimerType(Qt::PreciseTimer);
    directRetryTimer_.setInterval(
        static_cast<int>(dish::screen::FallbackRecoveryBudget::kBackoffMs));
    QObject::connect(&directRetryTimer_, &QTimer::timeout, this, [this] {
        const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count();
        if (fallbackBudget_.canRetry(nowMs)) {
            syncDirectPresenter();
        } else if (fallbackBudget_.shouldAutoRetry()) {
            const std::int64_t rem =
                std::max<std::int64_t>(1, fallbackBudget_.remainingBackoffMs(nowMs));
            directRetryTimer_.start(static_cast<int>(rem));
        }
    });
    refreshDisplayHdr();
}

ScreenVideoItem::~ScreenVideoItem() {
    if (directPresenter_ != nullptr) { directPresenter_->detach(); }
    if (displayChangeFilter_ != nullptr) {
        if (auto* app = QCoreApplication::instance(); app != nullptr) {
            app->removeNativeEventFilter(displayChangeFilter_.get());
        }
        displayChangeFilter_.reset();
    }
    QObject::disconnect(frameSwappedConn_);
    QObject::disconnect(windowVisibleConn_);
    QObject::disconnect(windowScreenConn_);
    setSink(nullptr);
}

void ScreenVideoItem::setSink(source::screen::ScreenVideoSink* sink) {
    if (sink_ == sink) { return; }
    if (sink_ != nullptr) { sink_->setFrameReadyCallback({}); }
    directWanted_.store(false, std::memory_order_release);
    directPresentAllowed_.store(false, std::memory_order_release);
    directRetryTimer_.stop();
    fallbackBudget_.resetForDisplayEvent();
    if (directPresenter_ != nullptr) { directPresenter_->setSink(sink); }
    sink_ = sink;
    sinkChanged_ = true;
    lastSerial_ = 0U;
    wakeGate_.resetArmed(true);
    if (sink_ != nullptr) {
        QPointer<ScreenVideoItem> self(this);
        sink_->setFrameReadyCallback([self] {
            if (self != nullptr) { self->requestFrameRepaint(); }
        });
        syncDirectPresenter();
        kickIfStreamingVisible();
    } else {
        updateMetadata(false, 0, 0, false, false);
    }
    update();
}

void ScreenVideoItem::refreshDisplayHdr() {
    QQuickWindow* win = window();
    void* hwnd = (win != nullptr && win->handle() != nullptr)
                     ? reinterpret_cast<void*>(win->winId())
                     : nullptr;
    const bool active = source::screen::probeDisplayHdr10(hwnd).hdrActive;
    if (directPresenter_ != nullptr) {
        directPresenter_->setDisplayHdrActive(active);
        if (win != nullptr && win->screen() != nullptr) {
            directPresenter_->setDisplayRefreshHz(win->screen()->refreshRate());
        }
    }
    if (displayHdrState_.update(active) && isStreamingVisible()) { update(); }
}

void ScreenVideoItem::handleDisplayOrDpiEvent() {
    directRetryTimer_.stop();
    fallbackBudget_.resetForDisplayEvent();
    refreshDisplayHdr();
    syncDirectPresenter();
}

QRectF ScreenVideoItem::computeAspectFitRect(const QSizeF& bounds, int videoWidth,
                                             int videoHeight) {
    const auto fit =
        dish::screen::computeAspectFit(bounds.width(), bounds.height(), videoWidth, videoHeight);
    return {fit.x, fit.y, fit.width, fit.height};
}

bool ScreenVideoItem::isStreamingVisible() const noexcept {
    QQuickWindow* win = window();
    return sink_ != nullptr && isVisible() && win != nullptr && win->isVisible();
}

void ScreenVideoItem::reconnectWindowSignals(QQuickWindow* win) {
    QObject::disconnect(frameSwappedConn_);
    QObject::disconnect(windowVisibleConn_);
    QObject::disconnect(windowScreenConn_);
    if (win == nullptr) {
        directWanted_.store(false, std::memory_order_release);
        directPresentAllowed_.store(false, std::memory_order_release);
        if (directPresenter_ != nullptr) { directPresenter_->detach(); }
        wakeGate_.resetArmed(true);
        return;
    }
    frameSwappedConn_ = QObject::connect(win, &QQuickWindow::frameSwapped, this,
                                         &ScreenVideoItem::onFrameSwapped, Qt::QueuedConnection);
    windowVisibleConn_ = QObject::connect(win, &QWindow::visibleChanged, this, [this](bool vis) {
        if (vis) {
            directRetryTimer_.stop();
            fallbackBudget_.resetForDisplayEvent();
            refreshDisplayHdr();
            syncDirectPresenter();
            kickIfStreamingVisible();
        } else {
            directWanted_.store(false, std::memory_order_release);
            directPresentAllowed_.store(false, std::memory_order_release);
            if (directPresenter_ != nullptr) { directPresenter_->setActive(false); }
            wakeGate_.resetArmed(true);
        }
    });
    windowScreenConn_ = QObject::connect(win, &QWindow::screenChanged, this, [this] {
        refreshDisplayHdr();
        syncDirectPresenter();
    });
    refreshDisplayHdr();
    syncDirectPresenter();
    kickIfStreamingVisible();
}

void ScreenVideoItem::kickIfStreamingVisible() {
    if (!isStreamingVisible()) {
        wakeGate_.resetArmed(true);
        return;
    }
    if (sink_->hasPending() || sink_->hasFrame()) {
        wakeGate_.resetArmed(false);
        update();
    } else {
        wakeGate_.resetArmed(true);
    }
}

void ScreenVideoItem::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        reconnectWindowSignals(value.window);
    } else if (change == ItemVisibleHasChanged) {
        if (value.boolValue) {
            refreshDisplayHdr();
            syncDirectPresenter();
            kickIfStreamingVisible();
        } else {
            directWanted_.store(false, std::memory_order_release);
            directPresentAllowed_.store(false, std::memory_order_release);
            if (directPresenter_ != nullptr) { directPresenter_->setActive(false); }
            wakeGate_.resetArmed(true);
        }
    }
}

void ScreenVideoItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (fallbackBudget_.isFallbackActive() &&
        (oldGeometry.width() < 2.0 || oldGeometry.height() < 2.0) && newGeometry.width() >= 2.0 &&
        newGeometry.height() >= 2.0) {
        directRetryTimer_.stop();
        fallbackBudget_.resetForDisplayEvent();
    }
    refreshVideoRect();
    syncDirectPresenter();
}

void ScreenVideoItem::syncDirectPresenter() {
    if (directPresenter_ == nullptr) { return; }
    QQuickWindow* win = window();
    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    const bool fallbackBlocked =
        fallbackBudget_.isFallbackActive() && !fallbackBudget_.canRetry(nowMs);
    const bool allowDirect = isStreamingVisible() && !overlayActive_ && !fallbackBlocked &&
                             win != nullptr && win->handle() != nullptr &&
                             (framePacingMode_ == QLatin1String("lowest_latency") ||
                              framePacingMode_ == QLatin1String("auto") ||
                              framePacingMode_ == QLatin1String("balanced") ||
                              framePacingMode_ == QLatin1String("smooth"));
    if (!allowDirect) {
        directWanted_.store(false, std::memory_order_release);
        directPresentAllowed_.store(false, std::memory_order_release);
        directPresenter_->setActive(false);
        return;
    }
    FramePacingMode mode = FramePacingMode::Auto;
    if (framePacingMode_ == QLatin1String("lowest_latency")) {
        mode = FramePacingMode::LowestLatency;
    } else if (framePacingMode_ == QLatin1String("balanced")) {
        mode = FramePacingMode::Balanced;
    } else if (framePacingMode_ == QLatin1String("smooth")) {
        mode = FramePacingMode::Smooth;
    }
    directPresenter_->setFramePacing(mode);
    directPresenter_->setDisplayHdrActive(displayHdrState_.isActive());
    if (win->screen() != nullptr) {
        directPresenter_->setDisplayRefreshHz(win->screen()->refreshRate());
    }
    if (!directPresenter_->attach(reinterpret_cast<void*>(win->winId()))) {
        directWanted_.store(false, std::memory_order_release);
        directPresentAllowed_.store(false, std::memory_order_release);
        return;
    }
    const qreal dpr = win->effectiveDevicePixelRatio();
    const QPointF origin = mapToScene(QPointF(0.0, 0.0));
    directPresenter_->setBounds(static_cast<int>(std::lround(origin.x() * dpr)),
                                static_cast<int>(std::lround(origin.y() * dpr)),
                                static_cast<int>(std::lround(width() * dpr)),
                                static_cast<int>(std::lround(height() * dpr)));
    // Defer engaging the direct consumer until updatePaintNode() releases any
    // held QRhi IDXGIKeyedMutex slot (key 1) so no ring slot is leaked.
    directWanted_.store(true, std::memory_order_release);
    update();
}

void ScreenVideoItem::onDirectFallback() {
    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    fallbackBudget_.recordFailure(nowMs);
    directWanted_.store(false, std::memory_order_release);
    directPresentAllowed_.store(false, std::memory_order_release);
    if (directPresenter_ != nullptr) { directPresenter_->setActive(false); }
    if (!fallbackBudget_.isExhausted() && !directRetryTimer_.isActive()) {
        directRetryTimer_.start();
    }
    wakeGate_.resetArmed(false);
    update();
}

void ScreenVideoItem::requestFrameRepaint() {
    // Fast path: when unobstructed direct DXGI presentation is active, wake the
    // dedicated MMCSS present thread directly via WorkerWake — completely off
    // Qt's GUI/render threads and bypassing Qt VSync.
    if (directPresentAllowed_.load(std::memory_order_acquire) && directPresenter_ != nullptr) {
        directPresenter_->notifyFrameAvailable();
        return;
    }
    // QRhi fallback / overlay path: only post to the GUI thread when the vsync
    // loop is idle/armed. During continuous streaming, onFrameSwapped drives
    // update() directly so MediaDecode performs zero postEvent locks/allocs.
    if (wakeGate_.consumeWakeOnProduce()) {
        wakePostCount_.fetch_add(1U, std::memory_order_relaxed);
        QMetaObject::invokeMethod(this, &ScreenVideoItem::onScheduledUpdate, Qt::QueuedConnection);
    }
}

void ScreenVideoItem::setOverlayActive(bool active) {
    if (overlayActive_ == active) { return; }
    overlayActive_ = active;
    if (!active) {
        directRetryTimer_.stop();
        fallbackBudget_.resetForDisplayEvent();
    }
    syncDirectPresenter();
    emit overlayActiveChanged();
    update();
}

void ScreenVideoItem::setFramePacingMode(const QString& mode) {
    if (framePacingMode_ == mode) { return; }
    framePacingMode_ = mode;
    directRetryTimer_.stop();
    fallbackBudget_.resetForDisplayEvent();
    syncDirectPresenter();
    emit framePacingModeChanged();
    update();
}

void ScreenVideoItem::syncCursorFromSink() {
    if (sink_ == nullptr) { return; }
    const std::uint32_t epoch = sink_->cursorEpoch();
    if (epoch == lastCursorEpoch_) { return; }
    lastCursorEpoch_ = epoch;
    const auto snap = sink_->cursorSnapshot();
    const int shape = snap.isStandardShape ? static_cast<int>(snap.standardShapeId) : 0;
    if (cursorVisible_ == snap.visible && cursorX_ == snap.x && cursorY_ == snap.y &&
        cursorStandardShape_ == shape) {
        return;
    }
    cursorVisible_ = snap.visible;
    cursorX_ = snap.x;
    cursorY_ = snap.y;
    cursorStandardShape_ = shape;
    if (directPresenter_ != nullptr) {
        directPresenter_->setCursorShape(cursorVisible_, cursorStandardShape_);
    }
    emit cursorChanged();
}

void ScreenVideoItem::onScheduledUpdate() {
    if (!isStreamingVisible()) {
        wakeGate_.resetArmed(true);
        return;
    }
    syncCursorFromSink();
    update();
}

void ScreenVideoItem::onFrameSwapped() {
    syncCursorFromSink();
    if (directPresentAllowed_.load(std::memory_order_acquire)) {
        // Direct DXGI present thread owns VSync-free pacing; do not spin Qt Quick.
        wakeGate_.resetArmed(true);
        return;
    }
    if (wakeGate_.onVsyncTick(isStreamingVisible(),
                              [this] { return sink_ != nullptr && sink_->hasPending(); })) {
        update();
    }
}

void ScreenVideoItem::refreshVideoRect() {
    const QRectF next =
        (hasFrame_ && videoWidth_ > 0 && videoHeight_ > 0)
            ? computeAspectFitRect(QSizeF(width(), height()), videoWidth_, videoHeight_)
            : QRectF(0.0, 0.0, width(), height());
    if (videoRect_ == next) { return; }
    videoRect_ = next;
    emit videoRectChanged();
}

void ScreenVideoItem::updateMetadata(bool hasFrame, int width, int height, bool zeroCopy,
                                     bool hdr10) {
    if (hasFrame_ == hasFrame && videoWidth_ == width && videoHeight_ == height &&
        zeroCopyActive_ == zeroCopy && hdr10Active_ == hdr10) {
        return;
    }
    hasFrame_ = hasFrame;
    videoWidth_ = width;
    videoHeight_ = height;
    zeroCopyActive_ = zeroCopy;
    hdr10Active_ = hdr10;
    refreshVideoRect();
    emit frameMetadataChanged();
}

QSGNode* ScreenVideoItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    auto* node = static_cast<ScreenVideoNode*>(oldNode);
    if (node == nullptr) { node = new ScreenVideoNode(window()); }

    node->updateBounds(boundingRect());
    node->setDisplayHdrActive(displayHdrState_.isActive());

    const bool sinkSwitched = sinkChanged_;
    sinkChanged_ = false;

    if (sink_ == nullptr) {
        if (node->hasResourcesOrPicture()) { node->clearDisplayedFrame(); }
        return node;
    }

    if (QQuickWindow* win = window(); win != nullptr) {
        if (!lowLatencyConfigured_) { lowLatencyConfigured_ = configureQtD3D11LowLatency(win); }
        if (const QSGRendererInterface* rif = win->rendererInterface();
            rif != nullptr && rif->graphicsApi() != QSGRendererInterface::Direct3D11) {
            sink_->setSharedD3D11Allowed(false);
        }
    }

    // QRhi -> Direct DXGI handoff: release any held QRhi IDXGIKeyedMutex slot
    // (key 1) strictly on Qt's render thread BEFORE arming the dedicated DXGI
    // present thread so no decoder ring slot is leaked and single-consumer
    // ownership of ScreenVideoSink::takePending() is strictly preserved.
    if (directWanted_.load(std::memory_order_acquire) && directPresenter_ != nullptr) {
        if (node->hasResourcesOrPicture()) { node->clearDisplayedFrame(); }
        if (!directPresentAllowed_.exchange(true, std::memory_order_acq_rel)) {
            directPresenter_->setActive(true);
            directPresenter_->notifyFrameAvailable();
        }
        return node;
    }

    source::screen::PresentedVideoFrame frame;
    std::uint64_t serial = 0U;
    const bool hasPendingFrame =
        (directPresenter_ != nullptr && directPresenter_->takeFallbackFrame(frame, serial)) ||
        sink_->takePending(frame, serial);
    if (hasPendingFrame && serial != lastSerial_) {
        lastSerial_ = serial;
        bool hasPic = false;
        int w = 0;
        int h = 0;
        bool zeroCopy = false;
        bool hdr10 = false;
        bool disableShared = false;
        const bool applied = node->applyFrame(frame, hasPic, w, h, zeroCopy, hdr10, disableShared);
        if (disableShared) { sink_->setSharedD3D11Allowed(false); }
        if (applied && node->consumeMetadataChange(hasPic, w, h, zeroCopy, hdr10)) {
            QPointer<ScreenVideoItem> self(this);
            QMetaObject::invokeMethod(
                this,
                [self, hasPic, w, h, zeroCopy, hdr10] {
                    if (self != nullptr) { self->updateMetadata(hasPic, w, h, zeroCopy, hdr10); }
                },
                Qt::QueuedConnection);
        }
    } else if (sinkSwitched && node->hasResourcesOrPicture()) {
        node->clearDisplayedFrame();
        if (node->consumeMetadataChange(false, 0, 0, false, false)) {
            QPointer<ScreenVideoItem> self(this);
            QMetaObject::invokeMethod(
                this,
                [self] {
                    if (self != nullptr) { self->updateMetadata(false, 0, 0, false, false); }
                },
                Qt::QueuedConnection);
        }
    }
    return node;
}

void ScreenVideoItem::releaseResources() { lastSerial_ = 0U; }

} // namespace dish::qml
