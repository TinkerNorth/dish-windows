// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-copy D3D11 / QRhi Qt Quick video renderer for Protocol 6 screen
// streaming. Renders decoded NV12/P010 frames through a BT.709 SDR / BT.2020
// PQ HDR10 / PQ-to-SDR tone-mapped QSGMaterialShader (precompiled via qsb) with
// aspect-fit letterboxing onto DishTokens::pictureGround (#000000).
//
// Zero-copy VRAM path: opens shared DXGI NT-handle + IDXGIKeyedMutex NV12/P010
// textures directly on Qt's D3D11 RHI device and wraps Y (R8/R16) + UV
// (RG8/RG16) planes via QRhiTexture::createFrom + createTextureFromRhiTexture.
// Automatic fallback: uploads packed NV12/P010 CPU planes via
// QRhiResourceUpdateBatch when running on software decode, WARP, or non-D3D11
// RHI backends.

#pragma once

#include "core/screen/DxgiPresenterPolicy.h"
#include "core/screen/HdrColorMath.h"
#include "source/screen/ScreenVideoFrame.h"

#include <QAbstractNativeEventFilter>
#include <QMetaObject>
#include <QQuickItem>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <cstdint>
#include <memory>

class QQuickWindow;

namespace dish::qml {

class DirectDxgiPresenter;

class ScreenVideoItem : public QQuickItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(ScreenVideoItem)

    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY frameMetadataChanged)
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY frameMetadataChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY frameMetadataChanged)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoRectChanged)
    Q_PROPERTY(bool zeroCopyActive READ zeroCopyActive NOTIFY frameMetadataChanged)
    Q_PROPERTY(bool hdr10Active READ hdr10Active NOTIFY frameMetadataChanged)
    Q_PROPERTY(
        bool overlayActive READ overlayActive WRITE setOverlayActive NOTIFY overlayActiveChanged)
    Q_PROPERTY(QString framePacingMode READ framePacingMode WRITE setFramePacingMode NOTIFY
                   framePacingModeChanged)
    Q_PROPERTY(bool cursorVisible READ cursorVisible NOTIFY cursorChanged)
    Q_PROPERTY(int cursorX READ cursorX NOTIFY cursorChanged)
    Q_PROPERTY(int cursorY READ cursorY NOTIFY cursorChanged)
    Q_PROPERTY(int cursorStandardShape READ cursorStandardShape NOTIFY cursorChanged)

  public:
    explicit ScreenVideoItem(QQuickItem* parent = nullptr);
    ~ScreenVideoItem() override;

    // Binds this item to a ScreenVideoSink (owned by ScreenViewer). Passing
    // nullptr detaches the item and clears the displayed picture.
    void setSink(source::screen::ScreenVideoSink* sink);
    source::screen::ScreenVideoSink* sink() const noexcept { return sink_; }

    bool hasFrame() const noexcept { return hasFrame_; }
    int videoWidth() const noexcept { return videoWidth_; }
    int videoHeight() const noexcept { return videoHeight_; }
    QRectF videoRect() const noexcept { return videoRect_; }
    bool zeroCopyActive() const noexcept { return zeroCopyActive_; }
    bool hdr10Active() const noexcept { return hdr10Active_; }
    bool displayHdrActive() const noexcept { return displayHdrState_.isActive(); }
    bool overlayActive() const noexcept { return overlayActive_; }
    void setOverlayActive(bool active);
    QString framePacingMode() const { return framePacingMode_; }
    void setFramePacingMode(const QString& mode);
    bool cursorVisible() const noexcept { return cursorVisible_; }
    int cursorX() const noexcept { return cursorX_; }
    int cursorY() const noexcept { return cursorY_; }
    int cursorStandardShape() const noexcept { return cursorStandardShape_; }

    // Total cross-thread GUI wakes posted from MediaDecode (diagnostic/test).
    std::uint64_t wakePostCount() const noexcept {
        return wakePostCount_.load(std::memory_order_relaxed);
    }

    // Re-probes Windows display HDR10 status strictly on the GUI thread
    // (invoked on window/screen change or WM_DISPLAYCHANGE) and publishes
    // lock-free to the scene-graph render node.
    void refreshDisplayHdr();
    void handleDisplayOrDpiEvent();

    // Pure aspect-fit letterboxing geometry helper (centered within `bounds`).
    static QRectF computeAspectFitRect(const QSizeF& bounds, int videoWidth, int videoHeight);

  signals:
    void frameMetadataChanged();
    void videoRectChanged();
    void overlayActiveChanged();
    void framePacingModeChanged();
    void cursorChanged();

  protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;
    void releaseResources() override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;

  private:
    void requestFrameRepaint();
    void onScheduledUpdate();
    void onFrameSwapped();
    void reconnectWindowSignals(QQuickWindow* win);
    void kickIfStreamingVisible();
    bool isStreamingVisible() const noexcept;
    void updateMetadata(bool hasFrame, int width, int height, bool zeroCopy, bool hdr10);
    void refreshVideoRect();
    void syncCursorFromSink();
    void syncDirectPresenter();
    void onDirectFallback();

    source::screen::ScreenVideoSink* sink_ = nullptr;
    bool hasFrame_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    QRectF videoRect_;
    bool zeroCopyActive_ = false;
    bool hdr10Active_ = false;
    bool overlayActive_ = false;
    QString framePacingMode_ = QStringLiteral("auto");
    bool cursorVisible_ = false;
    int cursorX_ = 0;
    int cursorY_ = 0;
    int cursorStandardShape_ = 0;
    std::uint32_t lastCursorEpoch_ = 0U;
    bool lowLatencyConfigured_ = false;
    bool sinkChanged_ = false;
    std::uint64_t lastSerial_ = 0U;

    // Lock-free Dekker wake gate: MediaDecode posts at most ONE cross-thread
    // wake to start the vsync loop; steady-state frames are pulled directly by
    // QQuickWindow::frameSwapped with zero MediaDecode postEvent mutex/allocs.
    source::screen::ScreenVideoWakeGate wakeGate_;
    std::atomic<std::uint64_t> wakePostCount_{0U};
    QMetaObject::Connection frameSwappedConn_;
    QMetaObject::Connection windowVisibleConn_;
    QMetaObject::Connection windowScreenConn_;

    // GUI-thread-probed DXGI output HDR10 status published lock-free to the
    // scene-graph render node so the render thread never calls winId() or DXGI.
    dish::screen::DisplayHdrState displayHdrState_;
    std::unique_ptr<QAbstractNativeEventFilter> displayChangeFilter_;
    std::unique_ptr<DirectDxgiPresenter> directPresenter_;
    std::atomic<bool> directWanted_{false};
    std::atomic<bool> directPresentAllowed_{false};
    dish::screen::FallbackRecoveryBudget fallbackBudget_{};
    QTimer directRetryTimer_;
};

} // namespace dish::qml
