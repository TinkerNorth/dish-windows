// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Headless QtQuickTest harness (DishQmlFlowTests) verifying real QML runtime
// behavior for AppShell navigation, single shell-owned PairingDialog continuity,
// PcCard click isolation, and D-96 ScreenPlayWindow / PlayCommandOverlay /
// PlayStatusBanner / PlayTelemetryHud flows under QT_QPA_PLATFORM=offscreen.

#include "Input/GamepadNavBridge.h"
#include "UI/Theme.h"
#include "core/screen/ScreenDecisions.h"
#include "qml/ConnectionListModel.h"
#include "qml/SlotListModel.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"

#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QQmlEngine>
#include <QQmlExtensionPlugin>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQuickTest/quicktest.h>
#include <qqml.h>

#include <cstdio>
#include <string>
#include <vector>

Q_IMPORT_QML_PLUGIN(DishKitFacePlugin)

namespace {

class DummyImageProvider final : public QQuickImageProvider {
  public:
    DummyImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& /*id*/, QSize* size, const QSize& requestedSize) override {
        const QSize outSize =
            requestedSize.isValid() && !requestedSize.isEmpty() ? requestedSize : QSize(16, 16);
        QImage img(outSize, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        if (size != nullptr) { *size = outSize; }
        return img;
    }
};

class TestScreenVideoItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool hasFrame READ hasFrame WRITE setHasFrame NOTIFY frameChanged)
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY frameChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY frameChanged)
    Q_PROPERTY(bool zeroCopyActive READ zeroCopyActive CONSTANT)
    Q_PROPERTY(bool hdr10Active READ hdr10Active CONSTANT)
    Q_PROPERTY(bool overlayActive READ overlayActive WRITE setOverlayActive NOTIFY overlayChanged)
    Q_PROPERTY(
        QString framePacingMode READ framePacingMode WRITE setFramePacingMode NOTIFY pacingChanged)
    Q_PROPERTY(bool cursorVisible READ cursorVisible CONSTANT)
    Q_PROPERTY(int cursorX READ cursorX CONSTANT)
    Q_PROPERTY(int cursorY READ cursorY CONSTANT)
    Q_PROPERTY(int cursorStandardShape READ cursorStandardShape CONSTANT)

  public:
    explicit TestScreenVideoItem(QQuickItem* parent = nullptr) : QQuickItem(parent) {}

    bool hasFrame() const { return hasFrame_; }
    void setHasFrame(bool v) {
        if (hasFrame_ == v) { return; }
        hasFrame_ = v;
        emit frameChanged();
    }
    int videoWidth() const { return hasFrame_ ? 1920 : 0; }
    int videoHeight() const { return hasFrame_ ? 1080 : 0; }
    bool zeroCopyActive() const { return false; }
    bool hdr10Active() const { return false; }
    bool overlayActive() const { return overlayActive_; }
    void setOverlayActive(bool v) {
        if (overlayActive_ == v) { return; }
        overlayActive_ = v;
        emit overlayChanged();
    }
    QString framePacingMode() const { return pacing_; }
    void setFramePacingMode(const QString& m) {
        if (pacing_ == m) { return; }
        pacing_ = m;
        emit pacingChanged();
    }
    bool cursorVisible() const { return false; }
    int cursorX() const { return 0; }
    int cursorY() const { return 0; }
    int cursorStandardShape() const { return 0; }

  signals:
    void frameChanged();
    void overlayChanged();
    void pacingChanged();

  private:
    bool hasFrame_ = true;
    bool overlayActive_ = false;
    QString pacing_ = QStringLiteral("auto");
};

class TestChromeBridge final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark CONSTANT)
    Q_PROPERTY(bool micaActive READ micaActive CONSTANT)
    Q_PROPERTY(bool screenReaderActive READ screenReaderActive WRITE setScreenReaderActive NOTIFY
                   screenReaderActiveChanged)

  public:
    explicit TestChromeBridge(QObject* parent = nullptr) : QObject(parent) {}

    bool dark() const { return true; }
    bool micaActive() const { return false; }
    bool screenReaderActive() const { return screenReaderActive_; }
    void setScreenReaderActive(bool v) {
        if (screenReaderActive_ == v) { return; }
        screenReaderActive_ = v;
        emit screenReaderActiveChanged();
    }

    Q_INVOKABLE void refreshScreenReaderState() {}
    Q_INVOKABLE void preparePlayWindowFormat(QObject* /*window*/, bool /*hdr10*/) {}
    Q_INVOKABLE void applyPlayWindowChrome(QObject* /*window*/) {}
    Q_INVOKABLE void attachScreenVideoItem(QObject* /*item*/) {}
    Q_INVOKABLE void attachDesktopInputWindow(QObject* /*window*/) {}
    Q_INVOKABLE void setDesktopInputMode(const QString& /*mode*/) {}
    Q_INVOKABLE void setDesktopPointerLocked(bool /*locked*/) {}
    Q_INVOKABLE void releaseDesktopKeys() {}

  signals:
    void screenReaderActiveChanged();
    void navigateBackRequested();
    void playCommandOverlayRequested();
    void playModeToggleRequested();
    void desktopPointerLockedChanged(bool locked);

  private:
    bool screenReaderActive_ = false;
};

// Deterministic headless App singleton implementing the full QML contract used
// by AppShell, ConnectionsPage, HomePage, ControllersPage, SettingsPage,
// PcDetailPage, EditBindingPage, PairingDialog, and ScreenPlayWindow.
class QmlFlowApp final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY stateChanged)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY stateChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)

    Q_PROPERTY(int eventsPerSec READ eventsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(int sendsPerSec READ sendsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong totalSent READ totalSent NOTIFY telemetryChanged)

    Q_PROPERTY(bool pairingActive READ pairingActive NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerName READ pairingServerName NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerId READ pairingServerId NOTIFY stateChanged)
    Q_PROPERTY(int satellitePinDigits READ satellitePinDigits CONSTANT)

    Q_PROPERTY(dish::qml::SlotListModel* slotModel READ slotModel CONSTANT)
    Q_PROPERTY(dish::qml::ConnectionListModel* connectionModel READ connectionModel CONSTANT)

    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool crashReportingEnabled READ crashReportingEnabled WRITE setCrashReportingEnabled
                   NOTIFY crashReportingChanged)
    Q_PROPERTY(bool runInBackground READ runInBackground WRITE setRunInBackground NOTIFY
                   runInBackgroundChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable CONSTANT)
    Q_PROPERTY(bool startWithWindows READ startWithWindows WRITE setStartWithWindows NOTIFY
                   startWithWindowsChanged)
    Q_PROPERTY(bool startWithWindowsBlocked READ startWithWindowsBlocked CONSTANT)
    Q_PROPERTY(bool startInBackground READ startInBackground CONSTANT)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)

    Q_PROPERTY(QVariantList discoveredServers READ discoveredServers NOTIFY discoveredChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(bool discoveryActive READ discoveryActive NOTIFY discoveryActiveChanged)
    Q_PROPERTY(bool moonlightScanActive READ moonlightScanActive NOTIFY moonlightScanningChanged)
    Q_PROPERTY(bool customConnectionBusy READ customConnectionBusy NOTIFY customConnectionChanged)

    Q_PROPERTY(QString reversePairingPhase READ reversePairingPhase NOTIFY reversePairingChanged)
    Q_PROPERTY(QString reversePairingPin READ reversePairingPin NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerName READ reversePairingServerName NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerId READ reversePairingServerId NOTIFY reversePairingChanged)
    Q_PROPERTY(
        int reversePairingRemainingSec READ reversePairingRemainingSec NOTIFY reversePairingChanged)

    Q_PROPERTY(bool emulateLoading READ emulateLoading NOTIFY emulateStateChanged)
    Q_PROPERTY(QString emulateError READ emulateError NOTIFY emulateStateChanged)
    Q_PROPERTY(bool emulateStale READ emulateStale NOTIFY emulateStateChanged)
    Q_PROPERTY(bool onboardingNeeded READ onboardingNeeded NOTIFY onboardingNeededChanged)

    Q_PROPERTY(QString donateSponsorsUrl READ donateSponsorsUrl CONSTANT)
    Q_PROPERTY(QString donateKofiUrl READ donateKofiUrl CONSTANT)
    Q_PROPERTY(QString donateBmacUrl READ donateBmacUrl CONSTANT)

    Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
    Q_PROPERTY(QString defaultPadSlotId READ defaultPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(int boundSlotCount READ boundSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int unboundControllerCount READ unboundControllerCount NOTIFY stateChanged)
    Q_PROPERTY(int streamingSlotCount READ streamingSlotCount NOTIFY stateChanged)
    Q_PROPERTY(QString firstOnlineName READ firstOnlineName NOTIFY stateChanged)
    Q_PROPERTY(int foundCount READ foundCount NOTIFY discoveredChanged)
    Q_PROPERTY(QString keepAwakeReach READ keepAwakeReach NOTIFY stateChanged)
    Q_PROPERTY(QString micIndicator READ micIndicator NOTIFY stateChanged)
    Q_PROPERTY(
        bool railCollapsed READ railCollapsed WRITE setRailCollapsed NOTIFY railCollapsedChanged)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(bool lightbarFollowGame READ lightbarFollowGame WRITE setLightbarFollowGame NOTIFY
                   lightbarChanged)
    Q_PROPERTY(bool motionForwardingEnabled READ motionForwardingEnabled WRITE
                   setMotionForwardingEnabled NOTIFY forwardedFeaturesChanged)
    Q_PROPERTY(bool rumbleForwardingEnabled READ rumbleForwardingEnabled WRITE
                   setRumbleForwardingEnabled NOTIFY forwardedFeaturesChanged)
    Q_PROPERTY(bool touchpadForwardingEnabled READ touchpadForwardingEnabled WRITE
                   setTouchpadForwardingEnabled NOTIFY forwardedFeaturesChanged)

    Q_PROPERTY(
        int keepAwakeMode READ keepAwakeMode WRITE setKeepAwakeMode NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(int keepAwakeTimeoutMinutes READ keepAwakeTimeoutMinutes WRITE
                   setKeepAwakeTimeoutMinutes NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(bool keepDisplayAwake READ keepDisplayAwake WRITE setKeepDisplayAwake NOTIFY
                   keepAwakePrefsChanged)

    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent CONSTANT)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled CONSTANT)

    Q_PROPERTY(bool applyInFlight READ applyInFlight NOTIFY applyChanged)
    Q_PROPERTY(QString applyConnectionState READ applyConnectionState NOTIFY applyChanged)
    Q_PROPERTY(QString applyDestinationState READ applyDestinationState NOTIFY applyChanged)
    Q_PROPERTY(int applyElapsedMs READ applyElapsedMs NOTIFY applyChanged)
    Q_PROPERTY(bool applyCancellable READ applyCancellable NOTIFY applyChanged)

    Q_PROPERTY(QString updatePhase READ updatePhase NOTIFY updateChanged)
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(double updateProgress READ updateProgress NOTIFY updateChanged)
    Q_PROPERTY(QString updateReceivedText READ updateReceivedText NOTIFY updateChanged)
    Q_PROPERTY(QString updateTotalText READ updateTotalText NOTIFY updateChanged)
    Q_PROPERTY(QString updateErrorToken READ updateErrorToken NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotesUrl READ updateNotesUrl NOTIFY updateChanged)
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY updateChanged)
    Q_PROPERTY(bool updatePortable READ updatePortable NOTIFY updateChanged)
    Q_PROPERTY(bool updateMeteredDeferred READ updateMeteredDeferred NOTIFY updateChanged)
    Q_PROPERTY(QDateTime updateLastCheck READ updateLastCheck NOTIFY updateChanged)
    Q_PROPERTY(QString updatedFromVersion READ updatedFromVersion NOTIFY updateChanged)
    Q_PROPERTY(bool updateChecksEnabled READ updateChecksEnabled WRITE setUpdateChecksEnabled NOTIFY
                   updatePrefsChanged)
    Q_PROPERTY(bool updateAutoDownload READ updateAutoDownload WRITE setUpdateAutoDownload NOTIFY
                   updatePrefsChanged)

    Q_PROPERTY(bool controllerDbChecksEnabled READ controllerDbChecksEnabled WRITE
                   setControllerDbChecksEnabled NOTIFY controllerDbChanged)
    Q_PROPERTY(QVariantMap controllerDb READ controllerDb NOTIFY controllerDbChanged)
    Q_PROPERTY(QString machineModel READ machineModel CONSTANT)
    Q_PROPERTY(QString osVersion READ osVersion CONSTANT)
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportReadyChanged)
    Q_PROPERTY(QVariantMap controllerCapture READ controllerCapture NOTIFY controllerCaptureChanged)
    Q_PROPERTY(QVariantMap inputSnapshot READ inputSnapshot NOTIFY inputSnapshotChanged)
    Q_PROPERTY(QVariantMap stickTest READ stickTest NOTIFY stickTestChanged)

    Q_PROPERTY(bool playWindowOpen READ playWindowOpen NOTIFY screenStateChanged)
    Q_PROPERTY(QVariantMap playWindowState READ playWindowState NOTIFY screenStateChanged)
    Q_PROPERTY(bool hasActiveScreenOrSound READ hasActiveScreenOrSound NOTIFY screenStateChanged)
    Q_PROPERTY(bool playTelemetryHudEnabled READ playTelemetryHudEnabled WRITE
                   setPlayTelemetryHudEnabled NOTIFY playTelemetryHudEnabledChanged)
    Q_PROPERTY(QString telemetryHudMode READ telemetryHudMode WRITE setTelemetryHudMode NOTIFY
                   telemetryHudModeChanged)
    Q_PROPERTY(QString layoutPreference READ layoutPreference WRITE setLayoutPreference NOTIFY
                   layoutPreferenceChanged)
    Q_PROPERTY(bool handheldMode READ handheldMode NOTIFY handheldModeChanged)
    Q_PROPERTY(dish::input::GamepadNavBridge* gamepadNav READ gamepadNav CONSTANT)
    Q_PROPERTY(QString clipboardSyncMode READ clipboardSyncMode WRITE setClipboardSyncMode NOTIFY
                   clipboardSyncModeChanged)
    Q_PROPERTY(QString sessionInputMode READ sessionInputMode NOTIFY sessionInputModeChanged)
    Q_PROPERTY(bool pointerLocked READ pointerLocked NOTIFY pointerLockedChanged)

    // Test-observable action counters.
    Q_PROPERTY(int leaveStreamCalls READ leaveStreamCalls NOTIFY actionLogChanged)
    Q_PROPERTY(int closeAppCalls READ closeAppCalls NOTIFY actionLogChanged)
    Q_PROPERTY(int forceCloseAppCalls READ forceCloseAppCalls NOTIFY actionLogChanged)
    Q_PROPERTY(int dismissStillRunningCalls READ dismissStillRunningCalls NOTIFY actionLogChanged)
    Q_PROPERTY(QString lastCloseAppId READ lastCloseAppId NOTIFY actionLogChanged)
    Q_PROPERTY(QString lastForceCloseAppId READ lastForceCloseAppId NOTIFY actionLogChanged)
    Q_PROPERTY(int reverseRequestCount READ reverseRequestCount NOTIFY actionLogChanged)
    Q_PROPERTY(int reverseCancelCount READ reverseCancelCount NOTIFY actionLogChanged)

  public:
    explicit QmlFlowApp(QObject* parent = nullptr) : QObject(parent) { testReset(); }

    Q_INVOKABLE void testReset() {
        pairedDesk_ = false;
        pairingActive_ = false;
        pairingServerId_.clear();
        pairingServerName_.clear();
        reversePhase_ = QStringLiteral("idle");
        reversePin_.clear();
        reverseServerId_.clear();
        reverseServerName_.clear();
        reverseRemainingSec_ = 0;
        pinCounter_ = 0;
        deviceName_ = QStringLiteral("Emir-Laptop");

        playOpen_ = false;
        playPcId_ = QStringLiteral("mid:den-1");
        playPcLabel_ = QStringLiteral("Den PC");
        playAppId_ = QStringLiteral("steam");
        playAppKind_ = QStringLiteral("steamBigPicture");
        playAppName_ = QStringLiteral("Steam Big Picture");
        playHasFirstFrame_ = true;
        playAppStarting_ = false;
        playClosingApp_ = false;
        playStillRunning_ = false;
        playMutedLocally_ = false;
        playTelemetryHudEnabled_ = false;
        telemetryHudMode_ = QStringLiteral("off");
        layoutPreference_ = QStringLiteral("desktop");
        handheldMode_ = false;
        clipboardSyncMode_ = QStringLiteral("off");
        sessionInputMode_ = QStringLiteral("game");
        pointerLocked_ = false;
        quickSettings_.clear();

        leaveStreamCalls_ = 0;
        closeAppCalls_ = 0;
        forceCloseAppCalls_ = 0;
        dismissStillRunningCalls_ = 0;
        lastCloseAppId_.clear();
        lastForceCloseAppId_.clear();
        reverseRequestCount_ = 0;
        reverseCancelCount_ = 0;

        rebuildModels();
        emit stateChanged();
        emit discoveredChanged();
        emit reversePairingChanged();
        emit screenStateChanged();
        emit playTelemetryHudEnabledChanged();
        emit telemetryHudModeChanged();
        emit layoutPreferenceChanged();
        emit handheldModeChanged();
        emit clipboardSyncModeChanged();
        emit sessionInputModeChanged();
        emit pointerLockedChanged();
        emit deviceNameChanged();
        emit actionLogChanged();
    }

    Q_INVOKABLE void testTriggerPairingActive(const QString& id, const QString& name) {
        pairingActive_ = true;
        pairingServerId_ = id;
        pairingServerName_ = name;
        emit stateChanged();
    }

    Q_INVOKABLE void testTickReverseCountdown() {
        if (reversePhase_ == QLatin1String("awaiting") && reverseRemainingSec_ > 0) {
            --reverseRemainingSec_;
            emit reversePairingChanged();
        }
    }

    Q_INVOKABLE void testSimulatePathAFail(const QString& serverId, const QString& reason) {
        emit pairingFailed(serverId, reason);
    }

    Q_INVOKABLE void testSimulatePathBDecline() {
        reversePhase_ = QStringLiteral("declined");
        reverseRemainingSec_ = 0;
        emit reversePairingChanged();
    }

    Q_INVOKABLE void testApproveReversePairing() {
        pairedDesk_ = true;
        reversePhase_ = QStringLiteral("approved");
        reverseRemainingSec_ = 0;
        rebuildModels();
        emit reversePairingChanged();
        emit discoveredChanged();
        emit stateChanged();
        emit pairingSucceeded();
    }

    Q_INVOKABLE void testOpenPlayWindow(const QString& appId, const QString& appName,
                                        bool isDesktop) {
        playOpen_ = true;
        playPcId_ = QStringLiteral("mid:den-1");
        playPcLabel_ = QStringLiteral("Den PC");
        playAppId_ = appId;
        playAppKind_ = isDesktop ? QStringLiteral("desktop") : QStringLiteral("steamBigPicture");
        playAppName_ = appName;
        playHasFirstFrame_ = true;
        playAppStarting_ = false;
        playClosingApp_ = false;
        playStillRunning_ = false;
        playMutedLocally_ = false;
        emit screenStateChanged();
    }

    Q_INVOKABLE void testSetStillRunning(bool stillRunning) {
        playClosingApp_ = false;
        playStillRunning_ = stillRunning;
        emit screenStateChanged();
    }

    // ── Property getters / setters ──────────────────────────────────────────
    QString statusText() const { return QStringLiteral("Online"); }
    QString summaryText() const { return QStringLiteral("1 online"); }
    int onlineCount() const { return pairedDesk_ ? 2 : 1; }
    int connectionCount() const { return pairedDesk_ ? 2 : 1; }
    bool busy() const { return false; }
    int eventsPerSec() const { return 0; }
    int sendsPerSec() const { return 0; }
    qulonglong totalSent() const { return 0; }
    bool pairingActive() const { return pairingActive_; }
    QString pairingServerName() const { return pairingServerName_; }
    QString pairingServerId() const { return pairingServerId_; }
    int satellitePinDigits() const { return 4; }
    dish::qml::SlotListModel* slotModel() { return &slotModel_; }
    dish::qml::ConnectionListModel* connectionModel() { return &connectionModel_; }
    int themeMode() const { return themeMode_; }
    Q_INVOKABLE void setThemeMode(int m) {
        themeMode_ = m;
        emit themeModeChanged();
    }
    bool crashReportingEnabled() const { return false; }
    Q_INVOKABLE void setCrashReportingEnabled(bool) {}
    bool runInBackground() const { return false; }
    Q_INVOKABLE void setRunInBackground(bool) {}
    bool trayAvailable() const { return true; }
    bool startWithWindows() const { return false; }
    Q_INVOKABLE void setStartWithWindows(bool) {}
    Q_INVOKABLE void refreshStartWithWindows() {}
    bool startWithWindowsBlocked() const { return false; }
    bool startInBackground() const { return false; }
    QString appVersion() const { return QStringLiteral("2.9.0"); }

    QVariantList discoveredServers() const {
        QVariantList out;
        if (!pairedDesk_) {
            QVariantMap desk;
            desk[QStringLiteral("id")] = QStringLiteral("mid:desk-1");
            desk[QStringLiteral("name")] = QStringLiteral("Desk PC");
            desk[QStringLiteral("ip")] = QStringLiteral("10.0.0.50");
            desk[QStringLiteral("udpPort")] = 9876;
            desk[QStringLiteral("pairPort")] = 9443;
            desk[QStringLiteral("httpPort")] = 9443;
            desk[QStringLiteral("machineId")] = QStringLiteral("desk-1");
            desk[QStringLiteral("source")] = QStringLiteral("mDNS");
            desk[QStringLiteral("tier")] = QStringLiteral("lan");
            out.append(desk);
        }
        return out;
    }
    bool scanning() const { return false; }
    bool discoveryActive() const { return false; }
    bool moonlightScanActive() const { return false; }
    bool customConnectionBusy() const { return false; }

    QString reversePairingPhase() const { return reversePhase_; }
    QString reversePairingPin() const { return reversePin_; }
    QString reversePairingServerName() const { return reverseServerName_; }
    QString reversePairingServerId() const { return reverseServerId_; }
    int reversePairingRemainingSec() const { return reverseRemainingSec_; }

    bool emulateLoading() const { return false; }
    QString emulateError() const { return {}; }
    bool emulateStale() const { return false; }
    bool onboardingNeeded() const { return false; }
    QString donateSponsorsUrl() const { return QStringLiteral("https://example.invalid"); }
    QString donateKofiUrl() const { return QStringLiteral("https://example.invalid"); }
    QString donateBmacUrl() const { return QStringLiteral("https://example.invalid"); }

    int slotCount() const { return 1; }
    QString defaultPadSlotId() const { return QStringLiteral("slot-1"); }
    int boundSlotCount() const { return 1; }
    int unboundControllerCount() const { return 0; }
    int streamingSlotCount() const { return 1; }
    QString firstOnlineName() const { return QStringLiteral("Den PC"); }
    int foundCount() const { return pairedDesk_ ? 0 : 1; }
    QString keepAwakeReach() const { return QStringLiteral("off"); }
    QString micIndicator() const { return QStringLiteral("hidden"); }
    bool railCollapsed() const { return railCollapsed_; }
    Q_INVOKABLE void setRailCollapsed(bool c) {
        railCollapsed_ = c;
        emit railCollapsedChanged();
    }
    double uiScale() const { return 1.0; }
    Q_INVOKABLE void setUiScale(double) {}
    QString deviceName() const { return deviceName_; }
    Q_INVOKABLE void setDeviceName(const QString& name) {
        const QString trimmed = name.trimmed();
        if (trimmed.isEmpty() || trimmed == deviceName_) { return; }
        deviceName_ = trimmed;
        emit deviceNameChanged();
    }
    bool lightbarFollowGame() const { return true; }
    Q_INVOKABLE void setLightbarFollowGame(bool) {}
    bool motionForwardingEnabled() const { return true; }
    Q_INVOKABLE void setMotionForwardingEnabled(bool) {}
    bool rumbleForwardingEnabled() const { return true; }
    Q_INVOKABLE void setRumbleForwardingEnabled(bool) {}
    bool touchpadForwardingEnabled() const { return true; }
    Q_INVOKABLE void setTouchpadForwardingEnabled(bool) {}
    int keepAwakeMode() const { return 0; }
    Q_INVOKABLE void setKeepAwakeMode(int) {}
    int keepAwakeTimeoutMinutes() const { return 10; }
    Q_INVOKABLE void setKeepAwakeTimeoutMinutes(int) {}
    bool keepDisplayAwake() const { return false; }
    Q_INVOKABLE void setKeepDisplayAwake(bool) {}
    bool bluetoothPresent() const { return false; }
    bool bluetoothEnabled() const { return false; }
    bool applyInFlight() const { return false; }
    QString applyConnectionState() const { return QStringLiteral("pending"); }
    QString applyDestinationState() const { return QStringLiteral("pending"); }
    int applyElapsedMs() const { return 0; }
    bool applyCancellable() const { return false; }
    QString updatePhase() const { return QStringLiteral("idle"); }
    QString updateVersion() const { return {}; }
    double updateProgress() const { return 0.0; }
    QString updateReceivedText() const { return {}; }
    QString updateTotalText() const { return {}; }
    QString updateErrorToken() const { return {}; }
    QString updateNotesUrl() const { return {}; }
    bool updateRequired() const { return false; }
    bool updatePortable() const { return false; }
    bool updateMeteredDeferred() const { return false; }
    QDateTime updateLastCheck() const { return {}; }
    QString updatedFromVersion() const { return {}; }
    bool updateChecksEnabled() const { return false; }
    Q_INVOKABLE void setUpdateChecksEnabled(bool) {}
    bool updateAutoDownload() const { return false; }
    Q_INVOKABLE void setUpdateAutoDownload(bool) {}
    bool controllerDbChecksEnabled() const { return false; }
    Q_INVOKABLE void setControllerDbChecksEnabled(bool) {}
    QVariantMap controllerDb() const { return {}; }
    QString machineModel() const { return QStringLiteral("Test PC"); }
    QString osVersion() const { return QStringLiteral("Windows 11"); }
    bool reportReady() const { return true; }
    QVariantMap controllerCapture() const { return {}; }
    QVariantMap inputSnapshot() const { return {}; }
    QVariantMap stickTest() const { return {}; }

    bool playWindowOpen() const { return playOpen_; }
    bool hasActiveScreenOrSound() const { return playOpen_; }
    bool playTelemetryHudEnabled() const { return playTelemetryHudEnabled_; }
    Q_INVOKABLE void setPlayTelemetryHudEnabled(bool enabled) {
        setTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
    }
    QString telemetryHudMode() const { return telemetryHudMode_; }
    Q_INVOKABLE void setTelemetryHudMode(const QString& mode) {
        const QString norm = (mode == QLatin1String("compact") || mode == QLatin1String("full"))
                                 ? mode
                                 : QStringLiteral("off");
        const bool nextEnabled = norm != QLatin1String("off");
        const bool modeDiff = telemetryHudMode_ != norm;
        const bool enDiff = playTelemetryHudEnabled_ != nextEnabled;
        telemetryHudMode_ = norm;
        playTelemetryHudEnabled_ = nextEnabled;
        if (modeDiff) { emit telemetryHudModeChanged(); }
        if (enDiff) { emit playTelemetryHudEnabledChanged(); }
        if (modeDiff || enDiff) { emit screenStateChanged(); }
    }
    QString layoutPreference() const { return layoutPreference_; }
    Q_INVOKABLE void setLayoutPreference(const QString& pref) {
        const QString norm = (pref == QLatin1String("handheld") || pref == QLatin1String("desktop"))
                                 ? pref
                                 : QStringLiteral("auto");
        const bool nextHandheld = norm == QLatin1String("handheld");
        layoutPreference_ = norm;
        emit layoutPreferenceChanged();
        if (handheldMode_ != nextHandheld) {
            handheldMode_ = nextHandheld;
            emit handheldModeChanged();
        }
    }
    bool handheldMode() const { return handheldMode_; }
    dish::input::GamepadNavBridge* gamepadNav() { return &gamepadNav_; }
    QString clipboardSyncMode() const { return clipboardSyncMode_; }
    Q_INVOKABLE void setClipboardSyncMode(const QString& mode) {
        clipboardSyncMode_ = mode;
        emit clipboardSyncModeChanged();
    }
    QString sessionInputMode() const { return sessionInputMode_; }
    Q_INVOKABLE void setSessionInputMode(const QString& mode) {
        const QString next =
            mode == QLatin1String("desktop") ? QStringLiteral("desktop") : QStringLiteral("game");
        if (sessionInputMode_ == next) { return; }
        sessionInputMode_ = next;
        emit sessionInputModeChanged();
        emit screenStateChanged();
    }
    Q_INVOKABLE void toggleSessionInputMode() {
        setSessionInputMode(sessionInputMode_ == QLatin1String("game") ? QStringLiteral("desktop")
                                                                       : QStringLiteral("game"));
    }
    bool pointerLocked() const { return pointerLocked_; }
    Q_INVOKABLE void setPointerLocked(bool locked) {
        if (pointerLocked_ == locked) { return; }
        pointerLocked_ = locked;
        emit pointerLockedChanged();
        emit screenStateChanged();
    }
    Q_INVOKABLE void sendSpecialKey(const QString&) {}
    Q_INVOKABLE void sendVirtualKeyboardText(const QString&) {}
    Q_INVOKABLE void sendDesktopPointerAbs(double, double, int, int, int, bool, bool, bool) {}
    Q_INVOKABLE void syncClipboardNow() {}
    Q_INVOKABLE QVariantList allAppsForPc(const QString&) const { return {}; }
    Q_INVOKABLE bool canWakePc(const QString&) const { return false; }
    Q_INVOKABLE bool wakePc(const QString&) { return true; }
    Q_INVOKABLE void putPcToSleep(const QString&) {}
    Q_INVOKABLE QVariantMap streamQuickSettings(const QString&) const {
        if (!quickSettings_.isEmpty()) { return quickSettings_; }
        return {{QStringLiteral("maxWidth"), 0},
                {QStringLiteral("maxHeight"), 0},
                {QStringLiteral("maxFps"), 0},
                {QStringLiteral("maxBitrateKbps"), 0},
                {QStringLiteral("hdr"), QStringLiteral("auto")},
                {QStringLiteral("pacingMode"), QStringLiteral("auto")},
                {QStringLiteral("codec"), QStringLiteral("auto")},
                {QStringLiteral("audioChannels"), 0},
                {QStringLiteral("isAllAuto"), true}};
    }
    Q_INVOKABLE void saveStreamQuickSettings(const QString& pcId, const QVariantMap& values) {
        quickSettings_ = values;
        emit streamQuickSettingsChanged(pcId);
    }
    Q_INVOKABLE void resetStreamQuickSettings(const QString& pcId) {
        quickSettings_.clear();
        emit streamQuickSettingsChanged(pcId);
    }
    Q_INVOKABLE QString activeFramePacingMode() const {
        return quickSettings_.value(QStringLiteral("pacingMode"), QStringLiteral("auto"))
            .toString();
    }
    Q_INVOKABLE QString pcWebUiUrl(const QString&) const { return {}; }
    Q_INVOKABLE void openPcWebUi(const QString&) {}
    Q_INVOKABLE void pairMoonlightHostWithOtp(const QString&, const QString&, const QString&) {}
    Q_INVOKABLE bool addCustomConnectionAuto(const QString&, const QString& = QString(),
                                             const QString& = QStringLiteral("auto"), int = 9876) {
        return true;
    }
    Q_INVOKABLE QString resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                                bool isFullScreen) const {
        switch (dish::screen::resolvePlayEscape(confirmOpen, overlayOpen, isFullScreen)) {
        case dish::screen::PlayEscapeAction::CloseDialog:
            return QStringLiteral("closeDialog");
        case dish::screen::PlayEscapeAction::DismissOverlay:
            return QStringLiteral("dismissOverlay");
        case dish::screen::PlayEscapeAction::ExitFullScreen:
            return QStringLiteral("exitFullScreen");
        case dish::screen::PlayEscapeAction::SummonOverlay:
            return QStringLiteral("summonOverlay");
        }
        return QStringLiteral("summonOverlay");
    }

    QVariantMap playWindowState() const {
        QVariantMap out;
        out[QStringLiteral("open")] = playOpen_;
        out[QStringLiteral("pcId")] = playPcId_;
        out[QStringLiteral("pcLabel")] = playPcLabel_;
        out[QStringLiteral("appId")] = playAppId_;
        out[QStringLiteral("appKind")] = playAppKind_;
        out[QStringLiteral("appName")] = playAppName_;
        out[QStringLiteral("appStarting")] = playAppStarting_;
        out[QStringLiteral("hasFirstFrame")] = playHasFirstFrame_;
        out[QStringLiteral("viewerStalled")] = false;
        out[QStringLiteral("cannotCapture")] = false;
        out[QStringLiteral("closingApp")] = playClosingApp_;
        out[QStringLiteral("stillRunningTransient")] = playStillRunning_;
        out[QStringLiteral("appStillRunning")] = playStillRunning_;
        out[QStringLiteral("stillRunningAppId")] = playStillRunning_ ? playAppId_ : QString();
        out[QStringLiteral("stillRunningAppName")] = playStillRunning_ ? playAppName_ : QString();
        out[QStringLiteral("soundFailedTransient")] = false;
        out[QStringLiteral("soundOffTransient")] = false;
        out[QStringLiteral("mutedLocally")] = playMutedLocally_;
        out[QStringLiteral("hostSoundSupported")] = true;
        const QString soundTok =
            playMutedLocally_ ? QStringLiteral("unmute") : QStringLiteral("mute");
        out[QStringLiteral("pillSoundAction")] = soundTok;
        out[QStringLiteral("soundAction")] = soundTok;
        out[QStringLiteral("showCloseApp")] = playAppKind_ != QLatin1String("desktop");
        out[QStringLiteral("hdrActive")] = false;

        dish::screen::TelemetryHudInput hud{};
        hud.width = 1920;
        hud.height = 1080;
        hud.fps = 60;
        hud.codec = "hevc";
        hud.captureStrategy = "virtual";
        hud.latencyUs = 14'200ULL;
        hud.roundTripUs = 2'000ULL;
        hud.decodeUs = 3'000ULL;
        hud.bitsPerSecond = 24'500'000ULL;
        hud.hasLossSample = true;
        hud.lossPercent = 0.0;
        hud.audio = playMutedLocally_ ? dish::screen::TelemetryAudioState::Off
                                      : dish::screen::TelemetryAudioState::On;
        const auto lines = dish::screen::formatTelemetryHud(hud);
        out[QStringLiteral("telemetryLine1")] = QString::fromStdString(lines.resolutionFps);
        out[QStringLiteral("telemetryLine2")] = QString::fromStdString(lines.codecStrategy);
        out[QStringLiteral("telemetryLine3")] = QString::fromStdString(lines.latency);
        out[QStringLiteral("telemetryLine4")] = QString::fromStdString(lines.bitrateLossAudio);
        out[QStringLiteral("telemetryCompact")] = QStringLiteral("%1 · %2").arg(
            QString::fromStdString(lines.resolutionFps), QString::fromStdString(lines.latency));
        out[QStringLiteral("telemetryHudMode")] = telemetryHudMode_;
        out[QStringLiteral("sessionInputMode")] = sessionInputMode_;
        out[QStringLiteral("pointerLocked")] = pointerLocked_;
        out[QStringLiteral("framePacingMode")] = activeFramePacingMode();
        out[QStringLiteral("switchableApps")] = QVariantList{};
        out[QStringLiteral("canSyncClipboard")] = clipboardSyncMode_ != QLatin1String("off");
        return out;
    }

    int leaveStreamCalls() const { return leaveStreamCalls_; }
    int closeAppCalls() const { return closeAppCalls_; }
    int forceCloseAppCalls() const { return forceCloseAppCalls_; }
    int dismissStillRunningCalls() const { return dismissStillRunningCalls_; }
    QString lastCloseAppId() const { return lastCloseAppId_; }
    QString lastForceCloseAppId() const { return lastForceCloseAppId_; }
    int reverseRequestCount() const { return reverseRequestCount_; }
    int reverseCancelCount() const { return reverseCancelCount_; }

    // ── QML-invoked methods ─────────────────────────────────────────────────
    Q_INVOKABLE void requestReversePairing(const QString& serverId) {
        ++reverseRequestCount_;
        static constexpr const char* kPins[] = {"4821", "9357", "2614", "7049"};
        reversePin_ = QString::fromLatin1(kPins[pinCounter_ % 4]);
        ++pinCounter_;
        reverseServerId_ = serverId;
        reverseServerName_ = serverId == QLatin1String("mid:desk-1") ? QStringLiteral("Desk PC")
                                                                     : QStringLiteral("Den PC");
        reversePhase_ = QStringLiteral("awaiting");
        reverseRemainingSec_ = 120;
        emit reversePairingChanged();
        emit actionLogChanged();
    }
    Q_INVOKABLE void cancelReversePairing() {
        ++reverseCancelCount_;
        reversePhase_ = QStringLiteral("idle");
        reversePin_.clear();
        reverseServerId_.clear();
        reverseServerName_.clear();
        reverseRemainingSec_ = 0;
        emit reversePairingChanged();
        emit actionLogChanged();
    }
    Q_INVOKABLE void abandonPairing(const QString&) {}
    Q_INVOKABLE void pairByServerId(const QString&, const QString&) {}
    Q_INVOKABLE void clearPairingTarget() {
        pairingActive_ = false;
        emit stateChanged();
    }
    Q_INVOKABLE void closePlayWindow() {
        ++leaveStreamCalls_;
        playOpen_ = false;
        emit screenStateChanged();
        emit actionLogChanged();
    }
    Q_INVOKABLE void closeScreenApp(const QString&, const QString& appId, bool force = false) {
        if (force) {
            ++forceCloseAppCalls_;
            lastForceCloseAppId_ = appId;
            playStillRunning_ = false;
            playClosingApp_ = false;
            playOpen_ = false;
        } else {
            ++closeAppCalls_;
            lastCloseAppId_ = appId;
            playClosingApp_ = true;
        }
        emit screenStateChanged();
        emit actionLogChanged();
    }
    Q_INVOKABLE void forceCloseScreenApp(const QString& pcId, const QString& appId) {
        closeScreenApp(pcId, appId, true);
    }
    Q_INVOKABLE void dismissStillRunningBanner(const QString&) {
        ++dismissStillRunningCalls_;
        playStillRunning_ = false;
        emit screenStateChanged();
        emit actionLogChanged();
    }
    Q_INVOKABLE void setScreenSoundOff(const QString&) {
        playMutedLocally_ = true;
        emit screenStateChanged();
    }
    Q_INVOKABLE void setScreenSoundWithScreen(const QString&) {
        playMutedLocally_ = false;
        emit screenStateChanged();
    }
    Q_INVOKABLE void setScreenSoundHere(const QString&, bool) {
        playMutedLocally_ = false;
        emit screenStateChanged();
    }
    Q_INVOKABLE QVariantMap restoredPlayWindowGeometry(int, int, int, int) const {
        return {{QStringLiteral("hasSaved"), false},
                {QStringLiteral("x"), 100},
                {QStringLiteral("y"), 100},
                {QStringLiteral("width"), 960},
                {QStringLiteral("height"), 540}};
    }
    Q_INVOKABLE void savePlayWindowGeometry(int, int, int, int) {}
    Q_INVOKABLE void setPlayWindowState(bool, bool) {}

    Q_INVOKABLE QVariantList savedConnectionCards(bool) const {
        QVariantList out;
        auto addSat = [&](const QString& id, const QString& label, const QString& ip) {
            QVariantMap row;
            row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
            row[QStringLiteral("connectionId")] = id;
            row[QStringLiteral("kind")] = QStringLiteral("satellite");
            row[QStringLiteral("label")] = label;
            row[QStringLiteral("ip")] = ip;
            row[QStringLiteral("liveLink")] = true;
            row[QStringLiteral("linkState")] = QStringLiteral("connected");
            row[QStringLiteral("latencyText")] = QStringLiteral("2 ms");
            row[QStringLiteral("maxControllers")] = 16;
            row[QStringLiteral("ownSlots")] = 1;
            row[QStringLiteral("otherSlots")] = 0;
            row[QStringLiteral("compat")] = QStringLiteral("current");
            row[QStringLiteral("pointerRefused")] = false;
            row[QStringLiteral("serverBusy")] = false;
            row[QStringLiteral("backendAvailable")] = true;
            row[QStringLiteral("lastCloseReason")] = -1;
            row[QStringLiteral("mouseControlStatus")] = QStringLiteral("granted");
            row[QStringLiteral("moonlightSessionState")] = QString();
            out.append(row);
        };
        addSat(QStringLiteral("mid:den-1"), QStringLiteral("Den PC"), QStringLiteral("10.0.0.51"));
        if (pairedDesk_) {
            addSat(QStringLiteral("mid:desk-1"), QStringLiteral("Desk PC"),
                   QStringLiteral("10.0.0.50"));
        }
        return out;
    }

    Q_INVOKABLE QVariantMap pcDetail(const QString& pcId) const {
        const bool isDesk = pcId == QLatin1String("mid:desk-1");
        const bool paired = isDesk ? pairedDesk_ : true;
        QVariantMap m;
        m[QStringLiteral("id")] = pcId;
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = isDesk ? QStringLiteral("Desk PC") : QStringLiteral("Den PC");
        m[QStringLiteral("ip")] =
            isDesk ? QStringLiteral("10.0.0.50") : QStringLiteral("10.0.0.51");
        m[QStringLiteral("hostname")] = QString();
        m[QStringLiteral("httpPort")] = 9443;
        m[QStringLiteral("remembered")] = paired;
        m[QStringLiteral("udpPort")] = 9876;
        m[QStringLiteral("linkState")] =
            paired ? QStringLiteral("connected") : QStringLiteral("found");
        m[QStringLiteral("liveLink")] = paired;
        m[QStringLiteral("latencyText")] = paired ? QStringLiteral("2 ms") : QString();
        m[QStringLiteral("maxControllers")] = 16;
        m[QStringLiteral("ownSlots")] = paired ? 1 : 0;
        m[QStringLiteral("otherSlots")] = 0;
        m[QStringLiteral("settledProtocol")] = paired ? 6 : 0;
        m[QStringLiteral("compat")] = QStringLiteral("current");
        m[QStringLiteral("mouseControlStatus")] = QStringLiteral("granted");
        m[QStringLiteral("pointerRefused")] = false;
        m[QStringLiteral("serverBusy")] = false;
        m[QStringLiteral("backendAvailable")] = true;
        m[QStringLiteral("lastCloseReason")] = -1;
        m[QStringLiteral("backendName")] = QStringLiteral("vigem");
        m[QStringLiteral("hostMic")] = false;
        m[QStringLiteral("hostSpeaker")] = false;
        m[QStringLiteral("hostHapticAudio")] = false;
        m[QStringLiteral("moonlightSessionState")] = QString();
        m[QStringLiteral("paired")] = paired;
        m[QStringLiteral("discovered")] = true;
        m[QStringLiteral("boundControllers")] = QVariantList{};
        return m;
    }

    Q_INVOKABLE QVariantMap pcScreenDetail(const QString&) const {
        return {{QStringLiteral("visible"), false}};
    }
    Q_INVOKABLE QVariantMap pcTelemetry(const QString&) const { return {}; }
    Q_INVOKABLE QVariantMap sessionHeaderSummary() const {
        return {{QStringLiteral("stateToken"), QStringLiteral("connectedIdle")},
                {QStringLiteral("liveCount"), 1},
                {QStringLiteral("activeLabel"), QStringLiteral("Den PC")},
                {QStringLiteral("hasActiveStream"), false},
                {QStringLiteral("entries"), QVariantList{}}};
    }
    Q_INVOKABLE QVariantList playCards() const { return {}; }
    Q_INVOKABLE QVariantList bindingCards() const { return {}; }
    Q_INVOKABLE QVariantList controllerCards() const { return {}; }
    Q_INVOKABLE QVariantList moonlightHosts() const { return {}; }
    Q_INVOKABLE QVariantList moonlightApps() const { return {}; }
    Q_INVOKABLE QVariantList moonlightTypeOptions() const { return {}; }
    Q_INVOKABLE QVariantList deadzoneDevices() const { return {}; }
    Q_INVOKABLE QVariantList pcContextMenuItems(bool, bool, bool, bool, bool, bool, bool,
                                                bool) const {
        return {};
    }
    Q_INVOKABLE QVariantList bindingContextMenuItems(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList controllerContextMenuItems(bool, bool, bool, bool, bool, bool,
                                                        bool) const {
        return {};
    }
    Q_INVOKABLE QVariantList destinationCandidatesForSlot(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList emulateTypesForHost(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList canonicalCapabilityForCandidate(const QString&, int, const QString&,
                                                             const QString&, const QString&, bool,
                                                             bool, int, bool, bool) const {
        return {};
    }
    Q_INVOKABLE QVariantMap slotDetail(const QString& slotId) const {
        return {{QStringLiteral("slotId"), slotId},
                {QStringLiteral("name"), QStringLiteral("DualSense")},
                {QStringLiteral("bindable"), true},
                {QStringLiteral("bound"), true},
                {QStringLiteral("boundConnectionId"), QStringLiteral("mid:den-1")},
                {QStringLiteral("boundHostKind"), QStringLiteral("satellite")},
                {QStringLiteral("boundLabel"), QStringLiteral("Den PC")},
                {QStringLiteral("boundLive"), true},
                {QStringLiteral("desiredPath"), QStringLiteral("standard")},
                {QStringLiteral("pathSupported"), false},
                {QStringLiteral("bluetooth"), false},
                {QStringLiteral("steamTrackpads"), QStringLiteral("none")},
                {QStringLiteral("motionOn"), true},
                {QStringLiteral("rumbleOn"), true},
                {QStringLiteral("micOn"), false},
                {QStringLiteral("speakerOn"), true},
                {QStringLiteral("touchpadMode"), QStringLiteral("pad")}};
    }
    Q_INVOKABLE QVariantMap smartPreselectionForSlot(const QString&) const {
        return {{QStringLiteral("autoSelected"), false}};
    }
    Q_INVOKABLE QVariantMap bindingRates(const QString&) const { return {}; }
    Q_INVOKABLE QVariantMap bindingFeatures(const QString&) const { return {}; }
    Q_INVOKABLE QString resolveLiveSlotId(const QString& id) const { return id; }
    Q_INVOKABLE QString resolveSlotIdForBind(const QString& id) const { return id; }
    Q_INVOKABLE QString slotPathPhase(const QString&) const { return QStringLiteral("standard"); }
    Q_INVOKABLE bool isMoonlightHost(const QString&) const { return false; }
    Q_INVOKABLE bool hasPerPcEmulateMemory(const QString&, const QString&) const { return false; }
    Q_INVOKABLE int emulateCurrentTypeForHost(const QString&, const QString&) const { return 1; }
    Q_INVOKABLE int moonlightBindingType(const QString&) const { return 1; }
    Q_INVOKABLE bool moonlightSessionBlocksApply(const QString&, const QString&) const {
        return false;
    }
    Q_INVOKABLE QString touchpadModeFor(const QString&) const { return QStringLiteral("pad"); }
    Q_INVOKABLE int trackpadPickDraftModeFor(const QString&) const { return 1; }
    Q_INVOKABLE void startDiscovery() {}
    Q_INVOKABLE void startMoonlightDiscovery() {}
    Q_INVOKABLE void rescanAll() {}
    Q_INVOKABLE void setTelemetryActive(bool) {}
    Q_INVOKABLE void setPriorityDiscoveryActive(bool) {}
    Q_INVOKABLE void cancelPendingScreenPlay(const QString&) {}
    Q_INVOKABLE void refreshEmulateForHost(const QString&) {}
    Q_INVOKABLE void probeMoonlightHost(const QString&) {}
    Q_INVOKABLE void refreshMoonlightApps(const QString&) {}
    Q_INVOKABLE void setScreenTargetPickerOpen(const QString&, bool) {}
    Q_INVOKABLE void cancelCustomConnection() {}
    Q_INVOKABLE void cancelMoonlightPairing(const QString&) {}
    Q_INVOKABLE void disconnectConnection(const QString&) {}
    Q_INVOKABLE void reconnectConnection(const QString&) {}
    Q_INVOKABLE void forgetConnection(const QString&) {}
    Q_INVOKABLE void disconnectMoonlightHost(const QString&) {}
    Q_INVOKABLE void connectMoonlightHost(const QString&, const QString&) {}
    Q_INVOKABLE void forgetMoonlightHost(const QString&) {}
    Q_INVOKABLE void pairMoonlightHost(const QString&, const QString&) {}
    Q_INVOKABLE QString moonlightPairingPin() const { return QStringLiteral("1234"); }
    Q_INVOKABLE void openExternalUrl(const QString&) {}
    Q_INVOKABLE void copyToClipboard(const QString&) {}
    Q_INVOKABLE void invokeToastAction(const QString&) {}
    Q_INVOKABLE void dismissToastAction(const QString&) {}
    Q_INVOKABLE void toggleAllMics() {}
    Q_INVOKABLE void checkForUpdatesNow() {}
    Q_INVOKABLE void downloadUpdateNow() {}
    Q_INVOKABLE void restartToApplyUpdate() {}
    Q_INVOKABLE void skipUpdate() {}
    Q_INVOKABLE void acknowledgeUpdated() {}
    Q_INVOKABLE void openReleaseNotes() {}
    Q_INVOKABLE void checkControllerDbNow() {}
    Q_INVOKABLE void cancelApply() {}
    Q_INVOKABLE void unbindSlot(const QString&) {}
    Q_INVOKABLE void applyBinding(const QString&, const QString&, int, const QString&, bool, bool,
                                  int, bool, bool) {}
    Q_INVOKABLE QVariantMap takePendingDeepLink() { return {}; }
    Q_INVOKABLE void playScreenApp(const QString&, const QString&) {}
    Q_INVOKABLE void showScreenHere(const QString&) {}
    Q_INVOKABLE void showScreenOnCast(const QString&, const QString&) {}
    Q_INVOKABLE void stopScreenPicture(const QString&) {}
    Q_INVOKABLE void setSlotPath(const QString&, const QString&) {}
    Q_INVOKABLE void refreshBluetoothState() {}
    Q_INVOKABLE void openBluetoothSettings() {}
    Q_INVOKABLE QVariantMap editConnectionAddress(const QString&, const QString&, int, int) {
        return {};
    }
    Q_INVOKABLE void setMoonlightApp(const QString&, const QString&, const QString&) {}
    Q_INVOKABLE void quitMoonlightApp(const QString&) {}
    Q_INVOKABLE int moonlightResolvedAutoType(const QString&) const { return 1; }
    Q_INVOKABLE QString moonlightRefusalMessage(const QString&) const { return {}; }
    Q_INVOKABLE bool moonlightSessionIsProblem(const QString&) const { return false; }
    Q_INVOKABLE void setMotionEnabled(const QString&, bool) {}
    Q_INVOKABLE void setRumbleEnabled(const QString&, bool) {}
    Q_INVOKABLE void setLightbarEnabled(const QString&, bool) {}
    Q_INVOKABLE void setMicEnabled(const QString&, bool) {}
    Q_INVOKABLE void setSpeakerEnabled(const QString&, bool) {}

  signals:
    void stateChanged();
    void telemetryChanged();
    void errorMessage(const QString& message);
    void actionToast(const QString& message, const QString& severity, const QString& actionLabel,
                     const QString& actionToken);
    void themeModeChanged();
    void crashReportingChanged();
    void onboardingNeededChanged();
    void runInBackgroundChanged();
    void startWithWindowsChanged();
    void discoveredChanged();
    void scanningChanged();
    void discoveryActiveChanged();
    void moonlightScanningChanged();
    void customConnectionChanged();
    void customConnectionFinished(bool ok, const QString& transport, const QString& targetId,
                                  const QString& targetLabel, bool needsPairing,
                                  const QString& errorMessage);
    void reversePairingChanged();
    void moonlightHostsChanged();
    void moonlightPairingFinished(const QString& id, bool ok);
    void moonlightAppsChanged(const QString& id);
    void slotRatesChanged();
    void emulateStateChanged();
    void deadzonesChanged();
    void railCollapsedChanged();
    void uiScaleChanged();
    void deviceNameChanged();
    void lightbarChanged();
    void forwardedFeaturesChanged();
    void keepAwakePrefsChanged();
    void pairingSucceeded();
    void pairingFailed(const QString& serverId, const QString& reasonToken);
    void applyChanged();
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);
    void updateChanged();
    void updatePrefsChanged();
    void updateNotice(const QString& token, const QString& version);
    void pausedWhileLidClosed();
    void inputSnapshotChanged();
    void stickTestChanged();
    void controllerDbChanged();
    void reportReadyChanged();
    void controllerCaptureChanged();
    void screenStateChanged();
    void playTelemetryHudEnabledChanged();
    void telemetryHudModeChanged();
    void layoutPreferenceChanged();
    void handheldModeChanged();
    void clipboardSyncModeChanged();
    void sessionInputModeChanged();
    void pointerLockedChanged();
    void streamQuickSettingsChanged(const QString& pcId);
    void raisePlayWindowRequested();
    void actionLogChanged();

  private:
    void rebuildModels() {
        std::vector<dish::composer::ConnectionRow> rows;
        dish::composer::ConnectionRow den;
        den.id = "mid:den-1";
        den.label = "Den PC";
        den.ip = "10.0.0.51";
        den.udpPort = 9876;
        den.live = dish::reducer::UiLinkState::Connected;
        den.maxControllers = 16;
        den.ownSlots = 1;
        rows.push_back(den);
        if (pairedDesk_) {
            dish::composer::ConnectionRow desk;
            desk.id = "mid:desk-1";
            desk.label = "Desk PC";
            desk.ip = "10.0.0.50";
            desk.udpPort = 9876;
            desk.live = dish::reducer::UiLinkState::Connected;
            desk.maxControllers = 16;
            rows.push_back(desk);
        }
        connectionModel_.setRows(rows);
    }

    dish::qml::SlotListModel slotModel_;
    dish::qml::ConnectionListModel connectionModel_;
    bool pairedDesk_ = false;
    bool pairingActive_ = false;
    QString pairingServerId_;
    QString pairingServerName_;
    QString reversePhase_;
    QString reversePin_;
    QString reverseServerId_;
    QString reverseServerName_;
    int reverseRemainingSec_ = 0;
    int pinCounter_ = 0;
    QString deviceName_;
    int themeMode_ = 1;
    bool railCollapsed_ = false;

    bool playOpen_ = false;
    QString playPcId_;
    QString playPcLabel_;
    QString playAppId_;
    QString playAppKind_;
    QString playAppName_;
    bool playHasFirstFrame_ = true;
    bool playAppStarting_ = false;
    bool playClosingApp_ = false;
    bool playStillRunning_ = false;
    bool playMutedLocally_ = false;
    bool playTelemetryHudEnabled_ = false;
    QString telemetryHudMode_ = QStringLiteral("off");
    QString layoutPreference_ = QStringLiteral("desktop");
    bool handheldMode_ = false;
    dish::input::GamepadNavBridge gamepadNav_;
    QString clipboardSyncMode_ = QStringLiteral("off");
    QString sessionInputMode_ = QStringLiteral("game");
    bool pointerLocked_ = false;
    QVariantMap quickSettings_;

    int leaveStreamCalls_ = 0;
    int closeAppCalls_ = 0;
    int forceCloseAppCalls_ = 0;
    int dismissStillRunningCalls_ = 0;
    QString lastCloseAppId_;
    QString lastForceCloseAppId_;
    int reverseRequestCount_ = 0;
    int reverseCancelCount_ = 0;
};

class QuickFlowSetup final : public QObject {
    Q_OBJECT
  public:
    explicit QuickFlowSetup(QObject* parent = nullptr) : QObject(parent) {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    }

  public slots:
    void applicationAvailable() {
        dish::ui::setContrastThemeActive(false);
        dish::ui::setActiveAppearance(dish::ui::Appearance::Dark);
        QQuickStyle::setStyle(QStringLiteral("FluentWinUI3"));

        qmlRegisterUncreatableType<dish::qml::SlotListModel>("Dish.Chrome", 1, 0, "SlotListModel",
                                                             QStringLiteral("owned by App"));
        qmlRegisterUncreatableType<dish::qml::ConnectionListModel>(
            "Dish.Chrome", 1, 0, "ConnectionListModel", QStringLiteral("owned by App"));
        qmlRegisterUncreatableType<dish::input::GamepadNavBridge>(
            "Dish.Chrome", 1, 0, "GamepadNavBridge", QStringLiteral("owned by App"));
        qmlRegisterType<TestScreenVideoItem>("Dish.Chrome", 1, 0, "ScreenVideoItem");

        theme_ = new dish::chrome::ThemeBridge(this);
        tokens_ = new dish::chrome::TokensBridge(this);
        chrome_ = new TestChromeBridge(this);
        app_ = new QmlFlowApp(this);

        QQmlEngine::setObjectOwnership(theme_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(tokens_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(chrome_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_, QQmlEngine::CppOwnership);

        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Theme", theme_);
        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Tokens", tokens_);
        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "ChromeBridge", chrome_);
        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "App", app_);

        const QString base = QStringLiteral(DISH_QML_SRC_DIR) + QLatin1Char('/');
        struct QmlEntry {
            const char* name;
            const char* rel;
        };
        static constexpr QmlEntry kComponents[] = {
            {"AppShell", "AppShell.qml"},
            {"AppLibrarySheet", "AppLibrarySheet.qml"},
            {"PlayCommandOverlay", "PlayCommandOverlay.qml"},
            {"PlayQuickSettingsDrawer", "PlayQuickSettingsDrawer.qml"},
            {"PlayStatusBanner", "PlayStatusBanner.qml"},
            {"PlayTelemetryHud", "PlayTelemetryHud.qml"},
            {"PlayVirtualKeyboard", "PlayVirtualKeyboard.qml"},
            {"ScreenPlaySurface", "ScreenPlaySurface.qml"},
            {"ScreenPlayWindow", "ScreenPlayWindow.qml"},
            {"UpdatePill", "UpdatePill.qml"},
            {"UpdatePopover", "UpdatePopover.qml"},
            {"BindingDraft", "shared/BindingDraft.qml"},
            {"LinkVocabulary", "shared/LinkVocabulary.qml"},
            {"ControllerDbVocabulary", "shared/ControllerDbVocabulary.qml"},
            {"MoonlightVocabulary", "shared/MoonlightVocabulary.qml"},
            {"HomePage", "pages/HomePage.qml"},
            {"ControllerGrid", "pages/ControllerGrid.qml"},
            {"SavedConnectionGrid", "pages/SavedConnectionGrid.qml"},
            {"ControllersPage", "pages/ControllersPage.qml"},
            {"ConnectionsPage", "pages/ConnectionsPage.qml"},
            {"SettingsPage", "pages/SettingsPage.qml"},
            {"PcDetailPage", "pages/PcDetailPage.qml"},
            {"ControllerPage", "pages/ControllerPage.qml"},
            {"EditBindingPage", "pages/EditBindingPage.qml"},
            {"DeadzoneSettingsPage", "pages/DeadzoneSettingsPage.qml"},
            {"DonatePage", "pages/DonatePage.qml"},
            {"LicensesPage", "pages/LicensesPage.qml"},
            {"ControlsRemapPage", "pages/ControlsRemapPage.qml"},
            {"DiagnosticsPage", "pages/DiagnosticsPage.qml"},
            {"InputInspectorPage", "pages/InputInspectorPage.qml"},
            {"ReportProblemPage", "pages/ReportProblemPage.qml"},
            {"PairingDialog", "pages/PairingDialog.qml"},
            {"CustomConnectionDialog", "pages/CustomConnectionDialog.qml"},
            {"MoonlightPairDialog", "pages/MoonlightPairDialog.qml"},
            {"SetupWizardPage", "wizard/SetupWizardPage.qml"},
            {"WizardInputPage", "wizard/WizardInputPage.qml"},
            {"WizardDestinationPage", "wizard/WizardDestinationPage.qml"},
            {"WizardTypePage", "wizard/WizardTypePage.qml"},
            {"WizardSessionPage", "wizard/WizardSessionPage.qml"},
            {"WizardFeelPage", "wizard/WizardFeelPage.qml"},
            {"WizardReviewPage", "wizard/WizardReviewPage.qml"},
        };
        for (const QmlEntry& entry : kComponents) {
            qmlRegisterType(QUrl::fromLocalFile(base + QString::fromLatin1(entry.rel)),
                            "Dish.Chrome", 1, 0, entry.name);
        }
        const QDir kitDir(base + QStringLiteral("kit"));
        for (const QString& qmlFile : kitDir.entryList({QStringLiteral("*.qml")}, QDir::Files)) {
            const QByteArray typeName = QFileInfo(qmlFile).completeBaseName().toUtf8();
            qmlRegisterType(QUrl::fromLocalFile(kitDir.filePath(qmlFile)), "Dish.Chrome", 1, 0,
                            typeName.constData());
        }
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        // Strip the build root so QML never resolves Dish.Chrome to Dish.exe's
        // generated qmldir (whose qrc:/qt/qml/Dish/Chrome/... resources are not
        // compiled into DishQmlFlowTests).
        QStringList importPaths;
        importPaths.append(QStringLiteral(DISH_QML_IMPORT_DIR));
        for (const QString& path : engine->importPathList()) {
            if (QFileInfo::exists(path + QStringLiteral("/Dish/Chrome/qmldir"))) { continue; }
            if (!importPaths.contains(path)) { importPaths.append(path); }
        }
        engine->setImportPathList(importPaths);
        engine->addImageProvider(QStringLiteral("brand"), new DummyImageProvider);
        engine->addImageProvider(QStringLiteral("ui"), new DummyImageProvider);
    }

  private:
    dish::chrome::ThemeBridge* theme_ = nullptr;
    dish::chrome::TokensBridge* tokens_ = nullptr;
    TestChromeBridge* chrome_ = nullptr;
    QmlFlowApp* app_ = nullptr;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(DishQmlFlowTests, QuickFlowSetup)

#include "tst_qml_flows.moc"
