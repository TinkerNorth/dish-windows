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

#include "core/screen/HdrColorMath.h"
#include "source/screen/ScreenVideoFrame.h"

#include <QAbstractNativeEventFilter>
#include <QMetaObject>
#include <QQuickItem>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <cstdint>
#include <memory>

class QQuickWindow;

namespace dish::qml {

class ScreenVideoItem : public QQuickItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(ScreenVideoItem)

    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY frameMetadataChanged)
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY frameMetadataChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY frameMetadataChanged)
    Q_PROPERTY(bool zeroCopyActive READ zeroCopyActive NOTIFY frameMetadataChanged)
    Q_PROPERTY(bool hdr10Active READ hdr10Active NOTIFY frameMetadataChanged)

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
    bool zeroCopyActive() const noexcept { return zeroCopyActive_; }
    bool hdr10Active() const noexcept { return hdr10Active_; }
    bool displayHdrActive() const noexcept { return displayHdrState_.isActive(); }

    // Total cross-thread GUI wakes posted from MediaDecode (diagnostic/test).
    std::uint64_t wakePostCount() const noexcept {
        return wakePostCount_.load(std::memory_order_relaxed);
    }

    // Re-probes Windows display HDR10 status strictly on the GUI thread
    // (invoked on window/screen change or WM_DISPLAYCHANGE) and publishes
    // lock-free to the scene-graph render node.
    void refreshDisplayHdr();

    // Pure aspect-fit letterboxing geometry helper (centered within `bounds`).
    static QRectF computeAspectFitRect(const QSizeF& bounds, int videoWidth, int videoHeight);

  signals:
    void frameMetadataChanged();

  protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;
    void releaseResources() override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

  private:
    void requestFrameRepaint();
    void onScheduledUpdate();
    void onFrameSwapped();
    void reconnectWindowSignals(QQuickWindow* win);
    void kickIfStreamingVisible();
    bool isStreamingVisible() const noexcept;
    void updateMetadata(bool hasFrame, int width, int height, bool zeroCopy, bool hdr10);

    source::screen::ScreenVideoSink* sink_ = nullptr;
    bool hasFrame_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    bool zeroCopyActive_ = false;
    bool hdr10Active_ = false;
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
};

} // namespace dish::qml
