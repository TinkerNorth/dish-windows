// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The single QML-facing adapter over dish::AppModel: it derives nothing, it
// only maps stores and composers onto Q_PROPERTY + role models. It lives in
// dish_core so the mapping helpers stay testable without the Quick stack, and
// the QmlEntryPoint registers it as the `App` singleton, outliving the engine.

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightHttpClient.h"
#include "architecture/Observable.h"
#include "composer/WakeStateComposer.h"
#include "core/reducer/ApplyBindingMachine.h"
#include "core/input/StickHealth.h"
#include "core/reducer/DiagnosticsLog.h"
#include "core/reducer/ReversePairing.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/UpdateMachine.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/ConnectionsComposer.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "composer/HostSnapshotCollector.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "qml/AppLibraryModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/PlayUiController.h"
#include "qml/SlotListModel.h"
#include "source/http/ConnectionSnapshotGateway.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/LightbarEnabledStore.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/UiPreferenceStore.h"
#include "source/store/UpdatePreferenceStore.h"
#include "Input/GamepadNavBridge.h"
#include "core/screen/SessionInputMode.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QTimer;

namespace dish {
class AppModel;
struct MainUiState;
} // namespace dish

namespace dish::net {
class WifiConnection;
struct MoonlightHostRow;
struct MoonlightStreamOptions;
} // namespace dish::net

namespace dish::qml {

class AppViewModel : public QObject {
    Q_OBJECT

    // ── Dashboard header ─────────────────────────────────────────────────────
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY stateChanged)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY stateChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)

    // ── Live telemetry footer, sampled ~1 Hz off the processor ───────────────
    Q_PROPERTY(int eventsPerSec READ eventsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(int sendsPerSec READ sendsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong totalSent READ totalSent NOTIFY telemetryChanged)

    // ── Pairing one-shot ─────────────────────────────────────────────────────
    Q_PROPERTY(bool pairingActive READ pairingActive NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerName READ pairingServerName NOTIFY stateChanged)
    // The parked target's stable id, so the sheet can drive both pairing paths
    // for a satellite that demanded pairing mid-connect, not only clicked rows.
    Q_PROPERTY(QString pairingServerId READ pairingServerId NOTIFY stateChanged)
    // How many digits the satellite's own PIN has, so the sheet's cells and
    // its submit gate cannot disagree with what the satellite mints.
    Q_PROPERTY(int satellitePinDigits READ satellitePinDigits CONSTANT)

    // ── Collections the pages iterate ────────────────────────────────────────
    // Owned children with pointers stable for the app lifetime, so QML binds
    // once. Not named `slots`: moc strips that token as the Q_SLOTS keyword.
    Q_PROPERTY(dish::qml::SlotListModel* slotModel READ slotModel CONSTANT)
    Q_PROPERTY(dish::qml::ConnectionListModel* connectionModel READ connectionModel CONSTANT)

    // ── Settings: appearance + diagnostics ───────────────────────────────────
    // themeMode 0=Light 1=Dark 2=System, the SettingsPage chip order.
    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool crashReportingEnabled READ crashReportingEnabled WRITE setCrashReportingEnabled
                   NOTIFY crashReportingChanged)

    // ── Settings: window ──────────────────────────────────────────────────────
    Q_PROPERTY(bool runInBackground READ runInBackground WRITE setRunInBackground NOTIFY
                   runInBackgroundChanged)
    // False means the shell did not accept the tray icon, so the preference
    // above cannot take effect and the row says so.
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool startWithWindows READ startWithWindows WRITE setStartWithWindows NOTIFY
                   startWithWindowsChanged)
    Q_PROPERTY(
        bool startWithWindowsBlocked READ startWithWindowsBlocked NOTIFY startWithWindowsChanged)
    Q_PROPERTY(bool startInBackground READ startInBackground CONSTANT)

    // ── About ─────────────────────────────────────────────────────────────────
    // CMake project VERSION, threaded in as DISH_VERSION.
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)

    // ── Connections discovery ────────────────────────────────────────────────
    Q_PROPERTY(QVariantList discoveredServers READ discoveredServers NOTIFY discoveredChanged)
    Q_PROPERTY(bool scanning READ isScanning NOTIFY scanningChanged)
    Q_PROPERTY(bool discoveryActive READ discoveryActive NOTIFY discoveryActiveChanged)
    Q_PROPERTY(bool moonlightScanActive READ moonlightScanning NOTIFY moonlightScanningChanged)
    Q_PROPERTY(bool customConnectionBusy READ customConnectionBusy NOTIFY customConnectionChanged)

    // ── Reverse (host-initiated) pairing ─────────────────────────────────────
    // Phase is "idle" | "awaiting" | "approved" | "declined" | "timedout" |
    // "windowclosed" | "ratelimited" | "identitychanged" | "versionmismatch"
    // (qml/AppSettingsMaps: reversePairingPhaseToken).
    Q_PROPERTY(QString reversePairingPhase READ reversePairingPhase NOTIFY reversePairingChanged)
    Q_PROPERTY(QString reversePairingPin READ reversePairingPin NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerName READ reversePairingServerName NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerId READ reversePairingServerId NOTIFY reversePairingChanged)
    Q_PROPERTY(
        int reversePairingRemainingSec READ reversePairingRemainingSec NOTIFY reversePairingChanged)
    Q_PROPERTY(int reversePairingRetryAfterSec READ reversePairingRetryAfterSec NOTIFY
                   reversePairingChanged)

    // ── Emulate picker catalog lifecycle (AsyncState<CatalogDto>) ─────────────
    // emulateLoading is the in-flight GET with nothing cached yet; once content
    // exists a revalidate shows the stale rows instead of a blank spinner.
    Q_PROPERTY(bool emulateLoading READ emulateLoading NOTIFY emulateStateChanged)
    Q_PROPERTY(QString emulateError READ emulateError NOTIFY emulateStateChanged)
    Q_PROPERTY(bool emulateStale READ emulateStale NOTIFY emulateStateChanged)

    // ── First-run onboarding ─────────────────────────────────────────────────
    Q_PROPERTY(bool onboardingNeeded READ onboardingNeeded NOTIFY onboardingNeededChanged)

    // ── Donate ───────────────────────────────────────────────────────────────
    Q_PROPERTY(QString donateSponsorsUrl READ donateSponsorsUrl CONSTANT)
    Q_PROPERTY(QString donateKofiUrl READ donateKofiUrl CONSTANT)
    Q_PROPERTY(QString donateBmacUrl READ donateBmacUrl CONSTANT)

    // ── Shell header + rail ──────────────────────────────────────────────────
    // Counts only: the header sub-lines are assembled in QML so their words stay
    // in the qsTr catalogues.
    Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
    // The pad the setup wizard adopts when nothing seeded it; empty with no pads.
    Q_PROPERTY(QString defaultPadSlotId READ defaultPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(int boundSlotCount READ boundSlotCount NOTIFY stateChanged)
    // Connected, bindable physical controllers not currently bound to any PC.
    Q_PROPERTY(int unboundControllerCount READ unboundControllerCount NOTIFY stateChanged)
    // Bound and the link Connected, the same composer::streamingSlotCount rule
    // the wake controller inhibits the display on.
    Q_PROPERTY(int streamingSlotCount READ streamingSlotCount NOTIFY stateChanged)
    Q_PROPERTY(QString firstOnlineName READ firstOnlineName NOTIFY stateChanged)
    Q_PROPERTY(int foundCount READ foundCount NOTIFY discoveredChanged)
    // How far the hold currently reaches: "off" | "system" | "display".
    Q_PROPERTY(QString keepAwakeReach READ keepAwakeReach NOTIFY stateChanged)
    // The app-wide microphone chip: "hidden" | "live" | "muted", folded over
    // every bound slot (core/reducer/MicIndicatorState.h).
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

    // ── Settings: keep awake ─────────────────────────────────────────────────
    // 0 Off, 1 While a controller is active, 2 While connected — the
    // SettingsPage option order.
    Q_PROPERTY(
        int keepAwakeMode READ keepAwakeMode WRITE setKeepAwakeMode NOTIFY keepAwakePrefsChanged)
    // Minutes of stillness before mode 1 lets go. Clamped 1..180 by the store.
    Q_PROPERTY(int keepAwakeTimeoutMinutes READ keepAwakeTimeoutMinutes WRITE
                   setKeepAwakeTimeoutMinutes NOTIFY keepAwakePrefsChanged)
    // Whether the hold covers the screen as well as the machine.
    Q_PROPERTY(bool keepDisplayAwake READ keepDisplayAwake WRITE setKeepDisplayAwake NOTIFY
                   keepAwakePrefsChanged)

    // ── Bluetooth radio ──────────────────────────────────────────────────────
    // Two facts, not one: an absent adapter and a switched-off radio need
    // different copy, and only the second has an action.
    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent NOTIFY bluetoothChanged)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled NOTIFY bluetoothChanged)

    // ── Apply sequencer ──────────────────────────────────────────────────────
    // The Connection step can sit for 20 s while Windows hands the device over,
    // which is why it is a step with an elapsed clock and an escape.
    Q_PROPERTY(bool applyInFlight READ applyInFlight NOTIFY applyChanged)
    // "pending" | "active" | "done" | "failed" | "skipped".
    Q_PROPERTY(QString applyConnectionState READ applyConnectionState NOTIFY applyChanged)
    Q_PROPERTY(QString applyDestinationState READ applyDestinationState NOTIFY applyChanged)
    // Milliseconds on the current step.
    Q_PROPERTY(int applyElapsedMs READ applyElapsedMs NOTIFY applyChanged)
    // Only while the Connection step is active: aborting a claim falls back to
    // Standard, but the REST round-trip cannot be cancelled at all.
    Q_PROPERTY(bool applyCancellable READ applyCancellable NOTIFY applyChanged)

    // ── Auto-updater ─────────────────────────────────────────────────────────
    // Tokens only, never sentences: every word the user reads is composed in
    // QML so it stays in the qsTr catalogues.
    // "disabled"|"idle"|"checking"|"upToDate"|"available"|"downloading"|
    // "verifying"|"ready"|"failed".
    Q_PROPERTY(QString updatePhase READ updatePhase NOTIFY updateChanged)
    // The target version, "" when there is nothing to offer.
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    // 0..1, or -1 for indeterminate (verifying, or a length-less download).
    Q_PROPERTY(double updateProgress READ updateProgress NOTIFY updateChanged)
    Q_PROPERTY(QString updateReceivedText READ updateReceivedText NOTIFY updateChanged)
    Q_PROPERTY(QString updateTotalText READ updateTotalText NOTIFY updateChanged)
    // ""|"offline"|"http"|"manifestInvalid"|"corrupt"|"diskFull"|"io"|
    // "stalled"|"applyFailed". Empty in every phase but failed.
    Q_PROPERTY(QString updateErrorToken READ updateErrorToken NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotesUrl READ updateNotesUrl NOTIFY updateChanged)
    // The running build is below the manifest's minimumSupportedVersion.
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY updateChanged)
    // No uninstall.exe sibling: check and notify only, never download or apply.
    Q_PROPERTY(bool updatePortable READ updatePortable NOTIFY updateChanged)
    Q_PROPERTY(bool updateMeteredDeferred READ updateMeteredDeferred NOTIFY updateChanged)
    // Invalid means never checked.
    Q_PROPERTY(QDateTime updateLastCheck READ updateLastCheck NOTIFY updateChanged)
    // The one-shot "updated to" moment: the version this run upgraded FROM,
    // "" once acknowledged.
    Q_PROPERTY(QString updatedFromVersion READ updatedFromVersion NOTIFY updateChanged)
    Q_PROPERTY(bool updateChecksEnabled READ updateChecksEnabled WRITE setUpdateChecksEnabled NOTIFY
                   updatePrefsChanged)
    Q_PROPERTY(bool updateAutoDownload READ updateAutoDownload WRITE setUpdateAutoDownload NOTIFY
                   updatePrefsChanged)

    // ── Controller database (docs/controller-db.md section 6) ────────────────
    // "Check for controller updates automatically", default on.
    Q_PROPERTY(bool controllerDbChecksEnabled READ controllerDbChecksEnabled WRITE
                   setControllerDbChecksEnabled NOTIFY controllerDbChanged)
    // qml/DiagnosticsMaps.h's controllerDbRow.
    Q_PROPERTY(QVariantMap controllerDb READ controllerDb NOTIFY controllerDbChanged)
    // The machine as the diagnostics bundle names it: "AYN Thor", "Windows 11 ... (10.0.22631)".
    Q_PROPERTY(QString machineModel READ machineModel CONSTANT)
    Q_PROPERTY(QString osVersion READ osVersion CONSTANT)
    // "Report a problem" (docs/diagnostics-bundle.md, "Second cut"): true once every live
    // Satellite has answered the snapshot request prepareReport sent, or let it time out.
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportReadyChanged)
    // "Capture this controller" (docs/diagnostics-bundle.md, Capture): { slotId, state }, state one
    // of `idle`, `capturing`, `captured`, `failed`, for the pad last asked for.
    Q_PROPERTY(QVariantMap controllerCapture READ controllerCapture NOTIFY controllerCaptureChanged)

    // ── Diagnostics: the input inspector ─────────────────────────────────────
    // Republished at the poll rate while an inspection is armed; the shapes are
    // qml/DiagnosticsMaps.h's inputSnapshotRow and stickTestRow.
    Q_PROPERTY(QVariantMap inputSnapshot READ inputSnapshot NOTIFY inputSnapshotChanged)
    Q_PROPERTY(QVariantMap stickTest READ stickTest NOTIFY stickTestChanged)

    // ── Protocol 6 & 7: Play surface, screen, sound, modes & handheld (D-91..D-101)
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
    Q_PROPERTY(dish::qml::PlayUiController* play READ play CONSTANT)
    Q_PROPERTY(QString clipboardSyncMode READ clipboardSyncMode WRITE setClipboardSyncMode NOTIFY
                   clipboardSyncModeChanged)
    Q_PROPERTY(QString sessionInputMode READ sessionInputMode NOTIFY sessionInputModeChanged)
    Q_PROPERTY(bool pointerLocked READ pointerLocked NOTIFY pointerLockedChanged)
    Q_PROPERTY(
        bool playChromeInteractive READ playChromeInteractive NOTIFY playChromeInteractiveChanged)
    Q_PROPERTY(bool virtualMouseSwapSticks READ virtualMouseSwapSticks WRITE
                   setVirtualMouseSwapSticks NOTIFY virtualMouseSwapSticksChanged)
    Q_PROPERTY(dish::qml::AppLibraryModel* gamesModel READ gamesModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* launchersModel READ launchersModel CONSTANT)
    Q_PROPERTY(QString autoDisplaySummary READ autoDisplaySummary NOTIFY displayProbeChanged)
    Q_PROPERTY(
        QVariantMap globalStreamSettings READ globalStreamSettings NOTIFY streamSettingsChanged)

  public:
    explicit AppViewModel(dish::AppModel* model, QObject* parent = nullptr);
    ~AppViewModel() override;

    QString statusText() const { return statusText_; }
    QString summaryText() const { return summaryText_; }
    int onlineCount() const { return onlineCount_; }
    int connectionCount() const { return connectionCount_; }
    bool busy() const { return busy_; }

    int eventsPerSec() const { return eventsPerSec_; }
    int sendsPerSec() const { return sendsPerSec_; }
    qulonglong totalSent() const { return totalSent_; }

    bool pairingActive() const { return pairingActive_; }
    QString pairingServerName() const { return pairingServerName_; }
    QString pairingServerId() const { return pairingServerId_; }

    SlotListModel* slotModel() { return &slotModel_; }
    ConnectionListModel* connectionModel() { return &connectionModel_; }

    int themeMode() const;
    // Q_INVOKABLE as well as the property WRITE: QML can only assign a WRITE
    // accessor, and the pages call these as functions.
    Q_INVOKABLE void setThemeMode(int mode);
    bool crashReportingEnabled() const;
    Q_INVOKABLE void setCrashReportingEnabled(bool enabled);
    bool runInBackground() const;
    Q_INVOKABLE void setRunInBackground(bool enabled);
    bool trayAvailable() const;
    bool startWithWindows() const;
    bool startWithWindowsBlocked() const;
    Q_INVOKABLE void setStartWithWindows(bool enabled);
    Q_INVOKABLE void refreshStartWithWindows();
    bool startInBackground() const { return startInBackground_; }
    void setStartInBackground(bool startInBackground) { startInBackground_ = startInBackground; }

    // Single-instance activation and dish:// deep-link handoff (N-12).
    void setInitialDeepLink(const QString& deepLink);
    void handleActivation(const QString& deepLink);
    Q_INVOKABLE QVariantMap takePendingDeepLink();

    // Window geometry persistence (D-65 / D-80).
    Q_INVOKABLE QVariantMap restoredWindowGeometry() const;
    Q_INVOKABLE void saveWindowGeometry(int x, int y, int width, int height, bool maximized);

    // D-94 Dedicated Play window geometry persistence (always opens windowed).
    Q_INVOKABLE QVariantMap restoredPlayWindowGeometry(int hostX, int hostY, int hostW,
                                                       int hostH) const;
    Q_INVOKABLE void savePlayWindowGeometry(int x, int y, int width, int height);

    // ── Protocol 6: Screen, sound, and apps (D-91, D-94 & D-96) ──────────────
    bool playWindowOpen() const;
    QVariantMap playWindowState() const;
    bool hasActiveScreenOrSound() const;
    bool playTelemetryHudEnabled() const;
    Q_INVOKABLE void setPlayTelemetryHudEnabled(bool enabled);
    QString telemetryHudMode() const;
    Q_INVOKABLE void setTelemetryHudMode(const QString& mode);
    QString layoutPreference() const;
    Q_INVOKABLE void setLayoutPreference(const QString& pref);
    bool handheldMode() const;
    void setForceHandheld(bool force);
    dish::input::GamepadNavBridge* gamepadNav() { return &gamepadNav_; }
    dish::qml::PlayUiController* play() { return &playUi_; }
    QString clipboardSyncMode() const;
    Q_INVOKABLE void setClipboardSyncMode(const QString& mode);
    QString sessionInputMode() const;
    Q_INVOKABLE void setSessionInputMode(const QString& mode);
    Q_INVOKABLE void toggleSessionInputMode();
    bool pointerLocked() const { return pointerLocked_; }
    Q_INVOKABLE void setPointerLocked(bool locked);
    bool playChromeInteractive() const noexcept { return playChromeInteractive_; }
    Q_INVOKABLE void setPlayChromeInteractive(bool interactive);
    bool virtualMouseSwapSticks() const noexcept { return virtualMouseSwapSticks_; }
    Q_INVOKABLE void setVirtualMouseSwapSticks(bool swapped);
    AppLibraryModel* gamesModel() { return &gamesModel_; }
    AppLibraryModel* launchersModel() { return &launchersModel_; }
    void setArtworkCache(std::shared_ptr<repository::IOfflineAppLibraryStore> cache);
    Q_INVOKABLE void bindLibraryPc(const QString& pcId);
    Q_INVOKABLE void toggleAppFavorite(const QString& pcId, const QString& appId);
    Q_INVOKABLE QVariantMap screenStatsFor(const QString& pcId) const;
    Q_INVOKABLE void undoAutoBind();
    Q_INVOKABLE void resetLiveVideoSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE void resetLiveAudioSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveVideoSettingsToGame(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveVideoSettingsToPc(const QString& pcId);
    Q_INVOKABLE void promoteLiveAudioSettingsToGame(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveAudioSettingsToPc(const QString& pcId);
    // ── Protocol 8: Unified Cast Destination, Companion Remote & Multi-Stream
    Q_INVOKABLE QVariantMap playDestinationFor(const QString& pcId) const;
    Q_INVOKABLE void setPlayDestination(const QString& pcId, const QString& kind,
                                        const QString& targetId = QString(),
                                        const QString& label = QString());
    Q_INVOKABLE QVariantList dedupedCastTargetsFor(const QString& pcId) const;
    Q_INVOKABLE void setTvOverlayMode(const QString& pcId, const QString& mode);
    Q_INVOKABLE void pullCastStreamHere(const QString& pcId);
    Q_INVOKABLE void moveScreenToDestination(const QString& pcId, const QString& kind,
                                             const QString& targetId = QString());
    Q_INVOKABLE QVariantMap multiStreamInfoFor(const QString& pcId) const;
    Q_INVOKABLE QVariantMap requestPlayOrJoin(const QString& pcId,
                                              const QString& appId = QString());
    Q_INVOKABLE void refreshDisplays(const QString& pcId);
    Q_INVOKABLE void refreshRoster(const QString& pcId);
    Q_INVOKABLE void joinSharedStream(const QString& pcId,
                                      const QString& targetStreamId = QString(),
                                      const QString& appId = QString());
    Q_INVOKABLE void startVirtualDisplayStream(const QString& pcId,
                                               const QString& appId = QString());
    Q_INVOKABLE void startPhysicalDisplayStream(const QString& pcId, const QString& displayId,
                                                const QString& appId = QString());
    Q_INVOKABLE void takeoverStreamAdmin(const QString& pcId, const QString& appId = QString());
    Q_INVOKABLE void leaveOwnStream(const QString& pcId);
    Q_INVOKABLE void setScreenAudioRouteV8(const QString& pcId, const QString& v8Route,
                                           const QString& audioSource = QString());
    Q_INVOKABLE void setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                          const QString& inputPolicy);
    Q_INVOKABLE void setRosterPanicMute(const QString& pcId, bool paused);
    Q_INVOKABLE void removeViewerFromStream(const QString& pcId, const QString& streamId);
    Q_INVOKABLE bool submitPairRelay(const QString& host, const QString& code,
                                     const QString& name = QString());
    Q_INVOKABLE void sendSpecialKey(const QString& token);
    Q_INVOKABLE void sendVirtualKeyboardText(const QString& text);
    Q_INVOKABLE void sendDesktopPointerAbs(double normX, double normY, int buttons, int wheelV,
                                           int wheelH, bool hasMove, bool hasButtons,
                                           bool hasScroll);
    Q_INVOKABLE void syncClipboardNow();
    Q_INVOKABLE QVariantList allAppsForPc(const QString& pcId) const;
    Q_INVOKABLE bool canWakePc(const QString& pcId) const;
    Q_INVOKABLE bool wakePc(const QString& pcId);
    Q_INVOKABLE void putPcToSleep(const QString& pcId);
    Q_INVOKABLE QVariantMap streamQuickSettings(const QString& pcId) const;
    Q_INVOKABLE void saveStreamQuickSettings(const QString& pcId, const QVariantMap& values);
    Q_INVOKABLE void resetStreamQuickSettings(const QString& pcId);
    // D-103 3-tier stream settings cascade (Global -> Per-PC -> Per-Game -> Live).
    QString autoDisplaySummary() const;
    Q_INVOKABLE void refreshDisplayProbe();
    QVariantMap globalStreamSettings() const;
    Q_INVOKABLE void saveGlobalStreamSettings(const QVariantMap& values);
    Q_INVOKABLE void resetGlobalStreamSettings();
    Q_INVOKABLE QVariantMap perPcStreamSettings(const QString& pcId) const;
    Q_INVOKABLE void savePerPcStreamSettings(const QString& pcId, const QVariantMap& values);
    Q_INVOKABLE void resetPerPcStreamSettings(const QString& pcId);
    Q_INVOKABLE QVariantMap perGameStreamSettings(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void savePerGameStreamSettings(const QString& pcId, const QString& appId,
                                               const QVariantMap& values);
    Q_INVOKABLE void resetPerGameStreamSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE QVariantMap liveStreamSettings(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void applyLiveStreamSettings(const QString& pcId, const QString& appId,
                                             const QVariantMap& values);
    Q_INVOKABLE void promoteLiveSettingsToGame(const QString& pcId, const QString& appId);
    Q_INVOKABLE void promoteLiveSettingsToPc(const QString& pcId);
    // D-104 rich offline game library & context menu.
    Q_INVOKABLE void refreshAppLibrary(const QString& pcId);
    Q_INVOKABLE bool isAppLibraryScanning(const QString& pcId) const;
    Q_INVOKABLE QVariantMap appLibraryView(const QString& pcId, const QString& searchQuery,
                                           const QString& filterChip,
                                           const QString& sortMode) const;
    Q_INVOKABLE QVariantList libraryAppContextMenuItems(bool running, bool closable,
                                                        bool stillRunning, bool isDesktop) const;
    Q_INVOKABLE QVariantList moonlightAppsFor(const QString& pcId) const;
    Q_INVOKABLE QString activeFramePacingMode() const;
    Q_INVOKABLE QString pcWebUiUrl(const QString& pcId) const;
    Q_INVOKABLE void openPcWebUi(const QString& pcId);
    Q_INVOKABLE void pairMoonlightHostWithOtp(const QString& id, const QString& otp,
                                              const QString& passphrase);
    Q_INVOKABLE bool
    addCustomConnectionAuto(const QString& address, const QString& name = QString(),
                            const QString& protocolOverride = QStringLiteral("auto"),
                            int udpPort = dish::models::kDefaultUdpPort);
    Q_INVOKABLE QString resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                                bool isFullScreen) const;
    Q_INVOKABLE QVariantList playCards() const;
    Q_INVOKABLE QVariantMap pcScreenDetail(const QString& pcId) const;
    Q_INVOKABLE void playScreenApp(const QString& pcId, const QString& appId);
    Q_INVOKABLE void showScreenHere(const QString& pcId);
    Q_INVOKABLE void showScreenOnCast(const QString& pcId, const QString& targetId);
    Q_INVOKABLE void stopScreenPicture(const QString& pcId);
    Q_INVOKABLE void closePlayWindow();
    Q_INVOKABLE void setScreenSoundHere(const QString& pcId, bool on);
    Q_INVOKABLE void setScreenSoundWithScreen(const QString& pcId);
    Q_INVOKABLE void setScreenSoundOff(const QString& pcId);
    Q_INVOKABLE void setScreenSoundLocalMuted(const QString& pcId, bool muted);
    Q_INVOKABLE void closeScreenApp(const QString& pcId, const QString& appId, bool force = false);
    Q_INVOKABLE void forceCloseScreenApp(const QString& pcId, const QString& appId);
    Q_INVOKABLE void dismissStillRunningBanner(const QString& pcId);
    Q_INVOKABLE void cancelPendingScreenPlay(const QString& pcId = QString());
    Q_INVOKABLE void setScreenTargetPickerOpen(const QString& pcId, bool open);
    Q_INVOKABLE void setPlayWindowState(bool visible, bool minimized);
    Q_INVOKABLE void prepareQuitStopScreen();

    // Pure D-49 / D-88 card context-menu item derivation, mapped to lowercase tokens.
    Q_INVOKABLE QVariantList controllerContextMenuItems(bool connected, bool bound, bool bindable,
                                                        bool registering, bool pathSupported,
                                                        bool directDesired,
                                                        bool claimInProgress) const;
    Q_INVOKABLE QVariantList bindingContextMenuItems(const QString& fixToken) const;
    Q_INVOKABLE QVariantList pcContextMenuItems(bool paired, bool liveLink, bool connecting,
                                                bool pairing, bool needsPairing, bool serverBusy,
                                                bool isMoonlight, bool canOpenDetail) const;
    // True when the shell should hide the window instead of quitting. Not a
    // query: this is what spends the one-time "still running" notice.
    Q_INVOKABLE bool requestWindowClose();
    // The tray item is derived from this, and the shell is the only thing that
    // knows it.
    Q_INVOKABLE void setWindowVisible(bool visible);
    Q_INVOKABLE void setTelemetryActive(bool active);
    QString appVersion() const;
    int satellitePinDigits() const { return reducer::kSatellitePinDigits; }
    bool onboardingNeeded() const;
    QString reversePairingPhase() const;
    QString reversePairingPin() const;
    QString reversePairingServerName() const;
    QString reversePairingServerId() const;
    int reversePairingRemainingSec() const;
    int reversePairingRetryAfterSec() const;
    QString donateSponsorsUrl() const;
    QString donateKofiUrl() const;
    QString donateBmacUrl() const;

    int slotCount() const { return slotCount_; }
    QString defaultPadSlotId() const { return defaultPadSlotId_; }
    int boundSlotCount() const { return boundSlotCount_; }
    int unboundControllerCount() const { return unboundControllerCount_; }
    int streamingSlotCount() const { return streamingSlotCount_; }
    QString firstOnlineName() const { return firstOnlineName_; }
    int foundCount() const;
    QString keepAwakeReach() const { return keepAwakeReach_; }
    bool railCollapsed() const;
    Q_INVOKABLE void setRailCollapsed(bool collapsed);
    bool lightbarFollowGame() const;
    Q_INVOKABLE void setLightbarFollowGame(bool followGame);

    int keepAwakeMode() const;
    Q_INVOKABLE void setKeepAwakeMode(int mode);
    int keepAwakeTimeoutMinutes() const;
    Q_INVOKABLE void setKeepAwakeTimeoutMinutes(int minutes);
    bool keepDisplayAwake() const;
    Q_INVOKABLE void setKeepDisplayAwake(bool enabled);

    bool bluetoothPresent() const { return bluetoothPresent_; }
    bool bluetoothEnabled() const { return bluetoothEnabled_; }
    bool applyInFlight() const;
    QString applyConnectionState() const;
    QString applyDestinationState() const;
    int applyElapsedMs() const { return apply_.elapsedMsOnStep; }
    bool applyCancellable() const;

    // A seam so dish_core need not link the exe-only ExternalLink and
    // NotificationQueue. Returns true when the open was handed off; unset in
    // tests, where the default falls back to QDesktopServices.
    using ExternalOpenSink = std::function<bool(const QString& url)>;
    void setExternalOpenSink(ExternalOpenSink sink) { externalOpenSink_ = std::move(sink); }

    // Runs after setThemeMode so the QML palette and the native title bar follow
    // the new mode (true == dark). Unset in tests.
    using ThemeAppliedSink = std::function<void(bool dark)>;
    void setThemeAppliedSink(ThemeAppliedSink sink) { themeAppliedSink_ = std::move(sink); }

    // ── Commands, forwarded verbatim to the AppModel surface ────────────────

    Q_INVOKABLE void bindSlot(const QString& slotId, const QString& connectionId);
    Q_INVOKABLE void unbindSlot(const QString& slotId);

    // "standard" (SDL/XInput owns the pad), "direct" (raw-HID claim) or "auto"
    // (clear the override). Resolving slotId to (vid, pid) differs per source: a
    // synthetic slot's id IS the packed vpKey, an SDL slot's identity comes from
    // the bridge device list. A no-op when neither resolves.
    Q_INVOKABLE void setSlotPath(const QString& slotId, const QString& choice);

    // Rows of {connectionId,label,dotColor,glyph} from the pure
    // reducer::connectionsVisibleInPicker. One-shot, read when the chooser
    // opens, so no NOTIFY.
    Q_INVOKABLE QVariantList availableConnectionsForSlot(const QString& slotId) const;

    // emulateTypes rows are {type,slug,name,shortName,description,known};
    // emulateCurrentType is the pre-selected wire id.
    Q_INVOKABLE void refreshEmulate(const QString& slotId);
    Q_INVOKABLE QVariantList emulateTypes(const QString& slotId) const;
    Q_INVOKABLE int emulateCurrentType(const QString& slotId) const;
    Q_INVOKABLE void setControllerType(const QString& slotId, int type);

    // The same three keyed on the destination rather than an existing binding:
    // the wizard picks a type for a pad that is not bound yet, which the
    // slot-keyed reads above vend nothing for.
    Q_INVOKABLE void refreshEmulateForHost(const QString& connectionId);
    Q_INVOKABLE QVariantList emulateTypesForHost(const QString& connectionId) const;
    Q_INVOKABLE int emulateCurrentTypeForHost(const QString& connectionId,
                                              const QString& slotId) const;
    bool emulateLoading() const;
    QString emulateError() const;
    bool emulateStale() const;

    // discoveredServers rows are
    // {name,ip,udpPort,pairPort,httpPort,machineId,source,id}.
    Q_INVOKABLE void startDiscovery();
    Q_INVOKABLE bool isScanning() const;
    bool discoveryActive() const;
    Q_INVOKABLE void setPriorityDiscoveryActive(bool active);
    Q_INVOKABLE void rescanAll();
    Q_INVOKABLE QVariantList discoveredServers() const;

    // ── Moonlight (GameStream) hosts ─────────────────────────────────────────
    // Rows of {id,name,ip,paired,discovered,phase}; phase is a lowercase token
    // ("idle"|"pairing"|"paired"|"connecting"|"streaming"|"faltering"|"failed").
    // The sibling of the Satellite discovery surface above, kept clearly labeled
    // as a distinct host kind. moonlightPairingFinished(id, ok) reports a pair.
    Q_INVOKABLE QVariantList moonlightHosts() const;
    Q_INVOKABLE bool moonlightScanning() const;
    Q_INVOKABLE void startMoonlightDiscovery();
    Q_INVOKABLE void addMoonlightHost(const QString& ip, const QString& name);
    Q_INVOKABLE void pairMoonlightHost(const QString& id, const QString& pin);
    // Back out of a pairing. Phase 1 parks on the host until a human types the
    // PIN, so a dialog that closes without this leaves a request running and the
    // section still showing a code nobody will type.
    Q_INVOKABLE void cancelMoonlightPairing(const QString& id);
    Q_INVOKABLE void connectMoonlightHost(const QString& id, const QString& appId);
    Q_INVOKABLE void disconnectMoonlightHost(const QString& id);
    Q_INVOKABLE void forgetMoonlightHost(const QString& id);

    // App pick: refresh asks the host, the rows arrive on moonlightAppsChanged,
    // and setMoonlightApp remembers the choice for the next launch.
    Q_INVOKABLE void refreshMoonlightApps(const QString& id);
    // Rows of {id,title} for the host whose list arrived last.
    Q_INVOKABLE QVariantList moonlightApps() const;
    Q_INVOKABLE void setMoonlightApp(const QString& id, const QString& appId,
                                     const QString& appName);

    // Emulated-device pick: 0xFF Auto, 1 Xbox, 2 PlayStation, 3 Nintendo. It
    // rides the next CONTROLLER_ARRIVAL, so a change takes effect on the next
    // bind. Per HOST here, which is only the default a fresh binding starts
    // from; the pick that ships is the binding's own.
    Q_INVOKABLE int moonlightDeviceType(const QString& id) const;
    Q_INVOKABLE void setMoonlightDeviceType(const QString& id, int deviceType);

    // Per-slot routing into a live Moonlight session. bindMoonlightSlot reads the
    // pad's real capabilities from the slot list, so the host is told what the
    // hardware can actually do, and the session is reference counted per host:
    // the first pad starts one and the last pad off cancels it.
    // Returns the empty string when the pad was routed, and otherwise the token
    // naming what stopped it: "hostGone" | "identityFailed" | "hostFull". Never
    // void, because a bind that says nothing is one the user cannot tell from a
    // bind that worked.
    Q_INVOKABLE QString bindMoonlightSlot(const QString& slotId, const QString& hostId,
                                          int controllerType);
    Q_INVOKABLE void unbindMoonlightSlot(const QString& slotId);
    Q_INVOKABLE QString moonlightBoundHostFor(const QString& slotId) const;

    // Whether this destination id names a Moonlight host. The one place the two
    // host kinds are told apart, so nothing else has to know how an id is spelt.
    Q_INVOKABLE bool isMoonlightHost(const QString& connectionId) const;

    // Re-verify remembered trust: PairStatus and the host's identity, over
    // plaintext. NEVER POLLED. Called on entering a screen and before a session
    // starts, because the host cannot tell us it has forgotten us.
    Q_INVOKABLE void probeMoonlightHost(const QString& id);

    // The session section's ONE state, as a token: "checking" | "notPaired" |
    // "pairingPin" | "pairingRefused" | "unreachable" | "remembered" |
    // "trustLost" | "hostReplaced" | "appsLoading" | "newSession" | "noApps" |
    // "appsFailed" | "joining" | "hostFull" | "busyOther" | "resumeFailed" |
    // "refused" | "setupFailed" | "live" | "dropped" | "endedByHost". QML
    // localizes and colours from it and never re-derives it. `slotId` names the
    // binding asking, which is what tells riding a session from joining one; it
    // may be empty for a binding that has not been applied.
    Q_INVOKABLE QString moonlightSessionState(const QString& id, const QString& slotId) const;
    Q_INVOKABLE bool moonlightSessionBlocksApply(const QString& id, const QString& slotId) const;
    Q_INVOKABLE bool moonlightSessionIsProblem(const QString& id, const QString& slotId) const;

    // The host row's trust word: "paired" | "remembered" | "notPaired". Never a
    // liveness light, because there is no liveness to draw.
    Q_INVOKABLE QString moonlightTrust(const QString& id) const;

    // A fresh four-digit pairing code. Generated here rather than in QML: a PIN
    // is security-relevant and Math.random() is not a suitable source.
    Q_INVOKABLE QString moonlightPairingPin() const;

    // How many controllers the host carries now, and the protocol ceiling it is
    // measured against. Both are counts; the one-based ordinal a screen shows is
    // arithmetic QML does on them, not a second number this has to vend.
    Q_INVOKABLE int moonlightBoundSlotCount(const QString& id) const;
    Q_INVOKABLE int moonlightMaxControllers() const;

    // The app the host is running for us, so a joining binding can name it.
    Q_INVOKABLE QString moonlightRunningAppName(const QString& id) const;

    // The host's own words for its last refusal, quoted rather than paraphrased.
    Q_INVOKABLE QString moonlightRefusalMessage(const QString& id) const;

    // Close whatever the host is running. /cancel answers 200 whether or not
    // anything was running, so this re-probes rather than believing it.
    Q_INVOKABLE void quitMoonlightApp(const QString& id);

    // The four type cards, in order, as {type, token} with token one of
    // "auto" | "xbox" | "playstation" | "nintendo".
    Q_INVOKABLE QVariantList moonlightTypeOptions() const;

    // What Auto resolves to for this pad, before the wire: PlayStation when the
    // source reports motion, Xbox otherwise. The token is the same vocabulary
    // moonlightTypeOptions vends.
    Q_INVOKABLE int moonlightResolvedAutoType(const QString& slotId) const;

    // The type this binding carries, Auto when it has none stored yet.
    Q_INVOKABLE int moonlightBindingType(const QString& slotId) const;
    Q_INVOKABLE void forgetConnection(const QString& connectionId);

    // Keyed on the stable id, never a list index: the discovered list can reorder
    // between the read and the call.
    Q_INVOKABLE void connectByServerId(const QString& serverId);

    // Reconnects a remembered satellite that may not be discovered right now,
    // with no rescan and no re-pairing.
    Q_INVOKABLE void reconnectConnection(const QString& connectionId);

    // Disconnects a live session without forgetting it: the row and the key stay.
    Q_INVOKABLE void disconnectConnection(const QString& connectionId);

    // clearPairingTarget consumes the one-shot trigger before the sheet shows.
    Q_INVOKABLE void pairByServerId(const QString& serverId, const QString& pin);
    Q_INVOKABLE bool isPairingInFlight(const QString& serverId) const;
    Q_INVOKABLE void clearPairingTarget();

    Q_INVOKABLE void requestReversePairing(const QString& serverId);
    Q_INVOKABLE void cancelReversePairing();
    Q_INVOKABLE void abandonPairing(const QString& serverId);

    // ── Deadzone settings page ───────────────────────────────────────────────
    // Rows of {id,name,hasGyro,stickFlat,triggerFlat,forwardMotion}, re-pulled on
    // deadzonesChanged. setDeadzones both persists the override and pushes it
    // into the live processor.
    Q_INVOKABLE QVariantList deadzoneDevices() const;
    Q_INVOKABLE void setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat);
    Q_INVOKABLE void setMotionEnabled(const QString& deviceId, bool enabled);

    // ── Configure-controls (raw-joystick remap) page ─────────────────────────
    // slotRemap is the EFFECTIVE remap: which raw axis/button/hat each logical
    // output reads, plus the invert states. Persisting an assignment pushes it
    // into the bridge, so it takes effect live. All resolve slotId to (vid,pid)
    // the way setSlotPath does, and no-op when that fails.
    Q_INVOKABLE QVariantMap slotRemap(const QString& slotId) const;
    Q_INVOKABLE void assignSlotInput(const QString& slotId, const QString& target, int kind,
                                     int index);
    Q_INVOKABLE void setSlotInvert(const QString& slotId, const QString& which, bool on);
    Q_INVOKABLE void resetSlotRemap(const QString& slotId);

    // startInputCapture also records which slot is capturing, so the
    // rawInputCaptured relay can filter to it.
    Q_INVOKABLE void startInputCapture(const QString& slotId);
    Q_INVOKABLE void stopInputCapture();

    // ── Bluetooth radio ──────────────────────────────────────────────────────
    // Emits only on a real change.
    Q_INVOKABLE void refreshBluetoothState();
    Q_INVOKABLE void openBluetoothSettings();

    // ── The capability surface ───────────────────────────────────────────────
    // One row per feature in fixed render order:
    // { feature, inOk, linkOk, typeOk, hostOk, verdict, failingLayer,
    //   hasFailingLayer }. feature / verdict / failingLayer are lowercase tokens
    // ("motion", "unavailable", "link"): the C++ never vends a sentence, QML
    // localizes. hostKind is "satellite" or "bluetooth", hostId "" means no
    // destination chosen yet, desiredPath is "standard" or "direct" and
    // touchpadMode is 0=off 1=pad 2=mouse.
    Q_INVOKABLE QVariantList capabilityForCandidate(const QString& slotId, int type,
                                                    const QString& hostKind, const QString& hostId,
                                                    const QString& desiredPath, bool motionOn,
                                                    bool rumbleOn, int touchpadMode, bool micOn,
                                                    bool speakerOn) const;
    // Dish 1.0 canonical 12-feature matrix (D-70) in exact model order, folding
    // the 4 global forwarded-feature switches and per-pad/type/host facts.
    Q_INVOKABLE QVariantList canonicalCapabilityForCandidate(
        const QString& slotId, int type, const QString& hostKind, const QString& hostId,
        const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
        bool speakerOn) const;

    // { feature, supported } rows for the type picker's preview pills. Empty
    // while the catalog is unresolved: a guessed pill is worse than none.
    Q_INVOKABLE QVariantList typeFeatureSummary(const QString& hostId, int type) const;

    // False means every capability row renders Pending, never a cross.
    Q_INVOKABLE bool catalogResolvedFor(const QString& hostId) const;

    // ── Host slot accounting (dynamic up to 16 Satellite / 4 Moonlight, D-66) ─
    Q_INVOKABLE int hostBoundSlotCount(const QString& connectionId) const;
    Q_INVOKABLE int hostSlotCapacity() const;
    Q_INVOKABLE int hostSlotCapacityFor(const QString& connectionId) const;
    Q_INVOKABLE int hostOtherSlotCount(const QString& connectionId) const;
    // The pad that would be unbound if this host is already full, "" when none.
    Q_INVOKABLE QString displacedSlotName(const QString& connectionId) const;
    // D-5 per-PC Emulate-as memory: true when the user previously chose a type
    // for (connectionId, slotId).
    Q_INVOKABLE bool hasPerPcEmulateMemory(const QString& connectionId,
                                           const QString& slotId) const;

    // ── Unified Dish 1.0 PC, Binding & Controller surfaces ───────────────────
    Q_INVOKABLE QVariantList unifiedPcCards() const;
    Q_INVOKABLE QVariantList bindingCards() const;
    Q_INVOKABLE QVariantList controllerCards() const;
    Q_INVOKABLE QVariantMap pcDetail(const QString& pcId) const;
    Q_INVOKABLE QVariantMap pcTelemetry(const QString& pcId) const;
    Q_INVOKABLE QVariantMap editConnectionAddress(const QString& pcId, const QString& address,
                                                  int udpPort = 0);
    Q_INVOKABLE QVariantMap slotDetail(const QString& slotId) const;
    Q_INVOKABLE QString slotPathPhase(const QString& slotId) const;
    Q_INVOKABLE QVariantMap sessionHeaderSummary() const;
    Q_INVOKABLE bool addManualSatellite(const QString& ip, const QString& name = QString(),
                                        int udpPort = dish::models::kDefaultUdpPort);
    Q_INVOKABLE bool addCustomConnection(const QString& transport, const QString& address,
                                         const QString& name = QString(),
                                         int udpPort = dish::models::kDefaultUdpPort);
    Q_INVOKABLE void cancelCustomConnection();
    bool customConnectionBusy() const { return customConnectionBusy_; }

    double uiScale() const;
    Q_INVOKABLE void setUiScale(double scale);
    QString deviceName() const;
    Q_INVOKABLE void setDeviceName(const QString& name);
    bool motionForwardingEnabled() const;
    Q_INVOKABLE void setMotionForwardingEnabled(bool enabled);
    bool rumbleForwardingEnabled() const;
    Q_INVOKABLE void setRumbleForwardingEnabled(bool enabled);
    bool touchpadForwardingEnabled() const;
    Q_INVOKABLE void setTouchpadForwardingEnabled(bool enabled);

    // ── Binding-draft helpers ───────────────────────────────────────────────
    // Re-resolve by (vid, pid) immediately before binding: a Direct claim retires
    // the framework slot id for a synthetic twin, so the id the wizard opened
    // with can already be stale. "" when the pad is genuinely gone.
    Q_INVOKABLE QString resolveSlotIdForBind(const QString& slotId) const;
    // Resolves any live or twin-swapped slot id (including unbindable or
    // non-Direct slots) across Standard <-> Direct transitions. "" when gone.
    Q_INVOKABLE QString resolveLiveSlotId(const QString& slotId) const;
    // Unified Satellite + Moonlight destination options for ControllerPage.
    Q_INVOKABLE QVariantList destinationCandidatesForSlot(const QString& slotId) const;
    // D-82 smart pre-selection: auto-picks the sole paired ready PC (if any) +
    // its Last used / recommended Emulate as type when the controller is unbound.
    Q_INVOKABLE QVariantMap smartPreselectionForSlot(const QString& slotId) const;
    // Whether the raw-HID fast lane knows this model's report layout. Always
    // false over Bluetooth.
    Q_INVOKABLE bool isVerifiedModel(const QString& slotId) const;
    // "off" | "pad" | "mouse" for the host's pick, and "pad" when the user never
    // picked one, because that is what the runtime forwards then.
    Q_INVOKABLE QString touchpadModeFor(const QString& connectionId) const;
    Q_INVOKABLE void setTouchpadMode(const QString& connectionId, const QString& mode);
    // Home and saved inventories share the same live projections.
    Q_INVOKABLE QVariantMap bindingRates(const QString& slotId) const;
    Q_INVOKABLE QVariantMap bindingFeatures(const QString& slotId) const;
    Q_INVOKABLE QVariantList savedConnectionCards(bool availableOnly) const;
    // "off" | "pad" | "mouse": what the slot's binding declares, from the
    // runtime's own answer (a satellite descriptor, or a Moonlight arrival), so
    // the binding strip cannot show another routing.
    Q_INVOKABLE QString touchpadRoutingFor(const QString& slotId) const;
    // A Steam Controller slot's trackpads ("none" | "2015" | "2026"), the pick in
    // force for them ("stick" | "pad" | "mouse" | "off"), the picks its model and
    // this client offer, and the draft touchpadMode the pick stands for.
    Q_INVOKABLE QString steamTrackpadsFor(const QString& slotId) const;
    Q_INVOKABLE QString trackpadPickFor(const QString& slotId) const;
    Q_INVOKABLE QStringList trackpadPickChoicesFor(const QString& slotId) const;
    Q_INVOKABLE int trackpadPickDraftModeFor(const QString& slotId) const;
    Q_INVOKABLE void setTrackpadPick(const QString& slotId, const QString& pick);
    // Keyed exactly as setMotionEnabled writes, so a draft seeded from it cannot
    // silently re-enable gyro the user turned off on the Dead zones page.
    Q_INVOKABLE bool motionEnabledFor(const QString& slotId) const;
    Q_INVOKABLE bool rumbleEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setRumbleEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool lightbarEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setLightbarEnabled(const QString& slotId, bool on);
    // Controller audio, persisted per slot like motion. Mic defaults OFF
    // (privacy: capture is opt-in per binding), speaker ON.
    Q_INVOKABLE bool micEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setMicEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool speakerEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setSpeakerEnabled(const QString& slotId, bool on);
    // The live mute control (both surfaces' click lands here; the pad's own
    // button reaches the same state through the report decoder). State reads
    // ride the slot model's micArmed/micMuted roles, so there is no getter.
    Q_INVOKABLE void toggleSlotMicMute(const QString& slotId);
    // The app-wide chip's click: mute every armed slot, or unmute every armed
    // slot, whichever micIndicator says. All-or-nothing, like the chip's one
    // state.
    Q_INVOKABLE void toggleAllMics();
    QString micIndicator() const;

    // ── Apply ────────────────────────────────────────────────────────────────
    // The one write the binding surfaces make. Terminates in exactly one
    // applyFinished, and is ignored while a run is already in flight.
    Q_INVOKABLE void applyBinding(const QString& slotId, const QString& connectionId, int type,
                                  const QString& desiredPath, bool motionOn, bool rumbleOn,
                                  int touchpadMode, bool micOn, bool speakerOn);
    // Accepted only while the Connection step is active.
    Q_INVOKABLE void cancelApply();

    // The same discovery-source label discoveredServers() vends, by id.
    Q_INVOKABLE QString discoverySourceFor(const QString& serverId) const;

    // ── Licenses page ────────────────────────────────────────────────────────
    // The bundled third-party manifest as {name,version,license,url} rows.
    Q_INVOKABLE QVariantList licenses() const;

    // ── Onboarding + external links ──────────────────────────────────────────
    Q_INVOKABLE void markOnboardingComplete();
    Q_INVOKABLE void openExternalUrl(const QString& url);

    // ── Auto-updater ─────────────────────────────────────────────────────────
    QString updatePhase() const;
    QString updateVersion() const;
    double updateProgress() const;
    QString updateReceivedText() const;
    QString updateTotalText() const;
    QString updateErrorToken() const;
    QString updateNotesUrl() const;
    bool updateRequired() const { return update_.required; }
    bool updatePortable() const { return update_.portable; }
    bool updateMeteredDeferred() const { return update_.meteredDeferred; }
    QDateTime updateLastCheck() const;
    QString updatedFromVersion() const;
    bool updateChecksEnabled() const { return update_.checksEnabled; }
    Q_INVOKABLE void setUpdateChecksEnabled(bool enabled);
    bool updateAutoDownload() const { return update_.autoDownload; }
    Q_INVOKABLE void setUpdateAutoDownload(bool enabled);

    Q_INVOKABLE void checkForUpdatesNow();
    Q_INVOKABLE void downloadUpdateNow();
    // Arms the restart and asks the window to close NORMALLY, so every existing
    // close guard runs first; the staged installer is spawned from the
    // aboutToQuit hook, never here.
    Q_INVOKABLE void restartToApplyUpdate();
    Q_INVOKABLE void skipUpdate();
    // Falls back to the releases page when the manifest carried no notes URL,
    // which is also the portable copy's "Open download page".
    Q_INVOKABLE void openReleaseNotes();
    Q_INVOKABLE void acknowledgeUpdated();

    // ── Diagnostics ──────────────────────────────────────────────────────────
    // One card per remembered or live satellite, keyed and named by its
    // Connections row, with its session's own account of itself. Re-pull on
    // telemetryChanged, which ticks once a second.
    Q_INVOKABLE QVariantList diagnosticsHosts() const;
    // The slot's binding: where it goes, its side of the wire, and the
    // capability rows its own stored settings produce. `bound` is false while
    // it goes nowhere.
    Q_INVOKABLE QVariantMap bindingDiagnostics(const QString& slotId) const;
    // The flight recorder, oldest first. Re-pull on diagnosticsLogChanged.
    Q_INVOKABLE QVariantList diagnosticsLog() const;
    Q_INVOKABLE void copyToClipboard(const QString& text) const;
    // Arms the inspector on one slot until stopInputInspection. Arming another
    // slot re-points it and drops the last one's stick test.
    Q_INVOKABLE void startInputInspection(const QString& slotId);
    Q_INVOKABLE void stopInputInspection();
    // "drift" or "range"; ignored while no inspection is armed. Each is a bench run of its own
    // (`stick.drift`, `stick.range`), asked about once its capture ends.
    Q_INVOKABLE void startStickTest(const QString& kind);
    // ── The bench (docs/diagnostics-bundle.md, "The bench") ──────────────────
    // The items the slot's pad is offered on the path it is on now, by token
    // (DiagnosticsMaps' benchItemsRow). Re-pull on stateChanged.
    Q_INVOKABLE QStringList benchItems(const QString& slotId) const;
    // Starts a test by its outcome name ("rumble.weak", "lightbar.cycle", "mic.level", ...),
    // ending whatever test the pad was running first. A name the contract does not list, or an
    // item the pad is not offered, starts nothing.
    Q_INVOKABLE void startBenchTest(const QString& slotId, const QString& test);
    // Ends the running test now, as if it had run its course: the microphone's level early.
    Q_INVOKABLE void stopBenchTest(const QString& slotId);
    // The answer to "Did it work?" for the slot's ended test; ignored while none is awaited.
    Q_INVOKABLE void answerBenchTest(const QString& slotId, bool worked);
    // DiagnosticsMaps' benchStateRow for the slot. Re-pull on benchChanged.
    Q_INVOKABLE QVariantMap benchState(const QString& slotId) const;
    QVariantMap inputSnapshot() const { return inputSnapshot_; }
    QVariantMap stickTest() const { return stickTest_; }

    // ── The controller database and the levels of Diagnostics ────────────────
    bool controllerDbChecksEnabled() const;
    Q_INVOKABLE void setControllerDbChecksEnabled(bool enabled);
    QVariantMap controllerDb() const;
    // One check now; nothing leaves the PC while the switch is off.
    Q_INVOKABLE void checkControllerDbNow();
    QString machineModel() const;
    QString osVersion() const;
    // The slot's record facts (DiagnosticsMaps' controllerRecordRow) plus `lastWrite`, the Direct
    // claim's last write verdict (writeVerdictRow). Re-pull on stateChanged and telemetryChanged.
    Q_INVOKABLE QVariantMap controllerRecordFacts(const QString& slotId) const;
    // testOutcomeRow of the slot's last answer; {} before any.
    Q_INVOKABLE QVariantMap lastTestOutcome(const QString& slotId) const;
    // One row per controller for the mail's summary and the report's picker: { slotId, name,
    // recordId, chip, usbDirect, bluetooth }, `recordId` "" and `chip` "" for a pad no record
    // lists.
    Q_INVOKABLE QVariantList diagnosticsControllers() const;
    // Writes the bundle under %LOCALAPPDATA%\Dish\diagnostics and shows it in Explorer. The
    // file's path, or "" when it could not be written.
    Q_INVOKABLE QString saveDiagnostics();
    // ── Report a problem ─────────────────────────────────────────────────────
    bool reportReady() const { return reportReady_; }
    // Asks every live Satellite for its own snapshot of the session, two seconds at most, and
    // reads the PC's power facts; reportReady turns true when the answers are in.
    Q_INVOKABLE void prepareReport();
    // The file as it would be written: `category` a token (`notRecognised` / `noFeedback` /
    // `connection` / `audio` / `other` / `question`), `text` the person's words, `slotId` the
    // controller it concerns or "".
    Q_INVOKABLE QString reportPreview(const QString& category, const QString& text,
                                      const QString& slotId) const;
    // Writes the file, then opens the person's mail client addressed to support: the subject names
    // `categoryWords` (the category in their language), the body is `text` then `summary`. False
    // when the file could not be written or a compose window from the last one is still open.
    Q_INVOKABLE bool sendReport(const QString& category, const QString& categoryWords,
                                const QString& text, const QString& slotId, const QString& summary);
    // A Direct pad's descriptors and its next twenty input reports, taken while it lies still,
    // kept for this run and written only into a report about that pad. False for a pad Dish does
    // not read directly, or while a capture is running.
    Q_INVOKABLE bool captureController(const QString& slotId);
    QVariantMap controllerCapture() const;

    // ── Per-toast action channel (e.g. D-91 Undo for bindings made by playing) ─
    QString postActionToast(const QString& message, const QString& severity,
                            const QString& actionLabel, std::function<void()> onAction);
    Q_INVOKABLE void invokeToastAction(const QString& actionToken);
    Q_INVOKABLE void dismissToastAction(const QString& actionToken);

  signals:
    // Folds AppModel's stateChanged and the coordinator's connectionsChanged.
    void stateChanged();
    void telemetryChanged();
    void errorMessage(const QString& message);
    void actionToast(const QString& message, const QString& severity, const QString& actionLabel,
                     const QString& actionToken);

    void themeModeChanged();
    void crashReportingChanged();
    void onboardingNeededChanged();
    void runInBackgroundChanged();
    void trayAvailableChanged();
    void startWithWindowsChanged();
    // Raised by the tray item or single-instance IPC, which is the way back to
    // a hidden window, into deep-link targets, or out of the process.
    void showWindowRequested();
    void openDiagnosticsRequested();
    void openSettingsRequested();
    void deepLinkRequested(const QVariantMap& route);
    void quitRequested();

    // Folds the manager's discoveredChanged AND a connection-row id-set move:
    // the FOUND list excludes ids that already have a row (the one-spot rule),
    // so a pair landing or a forget has to re-read too.
    void discoveredChanged();

    void scanningChanged();
    void discoveryActiveChanged();
    void moonlightScanningChanged();
    void customConnectionChanged();
    void customConnectionFinished(bool ok, const QString& transport, const QString& targetId,
                                  const QString& targetLabel, bool needsPairing,
                                  const QString& errorMessage);
    void reversePairingChanged();

    // Moonlight host list moved (discovery, pairing, or a phase transition), and
    // the terminal pairing edge keyed by host id.
    void moonlightHostsChanged();
    void moonlightPairingFinished(const QString& id, bool ok);
    // A fresh /applist landed for `id`; moonlightApps() now answers for it.
    void moonlightAppsChanged(const QString& id);
    void slotRatesChanged();
    void emulateStateChanged();
    void deadzonesChanged();
    void railCollapsedChanged();
    void uiScaleChanged();
    void deviceNameChanged();

    // Folds FeatureSettings::changed so an external mutation re-reads too.
    void lightbarChanged();
    void forwardedFeaturesChanged();

    void keepAwakePrefsChanged();

    // The rising edge of a connection going live after a pair. Best-effort,
    // fired at most once per live transition.
    void pairingSucceeded();

    // kind is 0=axis 1=button 2=hat; value is the axis int16, 1 for a button, or
    // an SDL_HAT_* bitmask. Re-emitted from AppModel's rawJoystickInput only when
    // the source deviceId maps to the capturing slot.
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);

    void bluetoothChanged();
    void applyChanged();

    // Fired exactly once per run. reasonToken is "" on success, else "slotGone" |
    // "hostUnreachable" | "bindRejected" | "cancelled". directFellBack means the
    // Direct claim did not land and the pad streams over Standard, a warning
    // rather than an error.
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);

    // Keyed by the stable discovered-server id the sheet opened for. reasonToken
    // is "wrongPin" | "versionMismatch" | "unreachable" | "pending". The toast
    // fires as well, and that duplication is intended.
    void pairingFailed(const QString& serverId, const QString& reasonToken);

    void updateChanged();
    void updatePrefsChanged();

    // token is "ready" | "available" | "unsupported" | "updated"; edge-detected
    // in the coordinator, so it fires once per version per session. Periodic
    // check FAILURES never reach here: they live in Settings.
    void updateNotice(const QString& token, const QString& version);

    // Once per resume after a lid-closed sleep paused a stream
    // (composer/SleepCoordinator). The toast is the shell's.
    void pausedWhileLidClosed();

    void diagnosticsLogChanged();
    void inputSnapshotChanged();
    void stickTestChanged();
    void controllerDbChanged();
    void testOutcomesChanged();
    // A bench run started, stepped, ended or was answered, or the microphone's level moved.
    void benchChanged();
    // After sendReport: true when the mail client took it, false when the mailto: fallback opened.
    // Explorer shows the file either way; `fileName` is the file.
    void diagnosticsMailHandedOff(bool viaMailClient, const QString& fileName);
    void reportReadyChanged();
    void controllerCaptureChanged();
    void screenStateChanged();
    void screenStatsChanged();
    void playTelemetryHudEnabledChanged();
    void telemetryHudModeChanged();
    void layoutPreferenceChanged();
    void handheldModeChanged();
    void clipboardSyncModeChanged();
    void sessionInputModeChanged();
    void pointerLockedChanged();
    void playChromeInteractiveChanged();
    void virtualMouseSwapSticksChanged();
    void playDestinationChanged(const QString& pcId);
    void streamQuickSettingsChanged(const QString& pcId);
    void streamSettingsChanged();
    void displayProbeChanged();
    void appLibraryChanged(const QString& pcId);
    void raisePlayWindowRequested();
    void virtualKeyboardToggleRequested();
    void releaseDesktopInputRequested();
    void multiStreamError(const QString& pcId, const QString& code, const QString& message,
                          const QString& fallbackAttachDisplayId);
    void quitScreenStopFinished();

  private:
    void onStateChanged();
    void onSlotRatesChanged();
    void emitDeadzonesIfChanged();

    // What the header strip reads off the connection list.
    struct ConnectionTally {
        int live = 0;
        int total = 0;
        QString firstLabel;
    };
    static ConnectionTally tallyConnections(const QList<models::ConnectionSummary>& conns);
    QString statusTextFor(const ConnectionTally& tally) const;
    QString summaryTextFor(const ConnectionTally& tally) const;
    void publishSlotCounts(const dish::MainUiState& st);
    void publishPairingTarget(const dish::MainUiState& st);
    void onConnectionsChanged();
    void onTelemetryTick();
    void onRawJoystickInput(const QString& deviceId, int kind, int index, int value);

    // ── Apply sequencer internals ────────────────────────────────────────────
    // Feeds the pure machine, stops the budgets it has outgrown, and fires
    // applyFinished once on reaching a terminal phase.
    void dispatchApply(const reducer::ApplyEvent& event);
    void beginApplyBind();
    void onApplyTick();
    const models::ControllerSlot* slotById(const QString& slotId) const;

    dish::AppModel* model_;
    SlotListModel slotModel_;
    ConnectionListModel connectionModel_;
    AppLibraryModel gamesModel_;
    AppLibraryModel launchersModel_;
    QTimer* telemetryTimer_;
    bool windowVisible_ = true;
    bool telemetryActive_ = false;
    void updateTelemetryTimerState();

    QString statusText_;
    QString summaryText_;
    int onlineCount_ = 0;
    int connectionCount_ = 0;
    bool busy_ = false;
    int slotCount_ = 0;
    QString defaultPadSlotId_;
    int boundSlotCount_ = 0;
    int unboundControllerCount_ = 0;
    int streamingSlotCount_ = 0;
    QString firstOnlineName_;
    QString keepAwakeReach_ = QStringLiteral("off");

    int eventsPerSec_ = 0;
    int sendsPerSec_ = 0;
    qulonglong totalSent_ = 0;

    bool pairingActive_ = false;
    QString pairingServerName_;
    QString pairingServerId_;

    // Empty when no capture is running. The rawJoystickInput relay filters to it
    // so only the capturing slot's page sees the event.
    QString capturingSlotId_;

    // Edge detector for pairingSucceeded().
    int lastOnlineCount_ = 0;

    // Edge detector so deadzonesChanged() fires only when deadzone rows move.
    QVariantList lastDeadzoneDevices_;

    // Edge detector only: discoveredServers() re-reads the coordinator's rows on
    // every call, never this cache. A membership move re-emits discoveredChanged
    // because the FOUND list excludes ids that already have a row.
    QSet<QString> connectionRowIds_;

    // Edge detector, so onboardingNeededChanged fires only on a real transition.
    bool onboardingNeeded_ = false;
    bool startInBackground_ = false;
    bool startWithWindows_ = false;
    bool startWithWindowsBlocked_ = false;
    QVariantMap pendingDeepLink_;
    bool customConnectionBusy_ = false;
    std::uint64_t customConnGeneration_ = 0;

    // The probe enumerates SetupAPI + BluetoothFindFirstRadio, so it runs asynchronously on the
    // thread pool with in-flight coalescing and never stalls the GUI thread.
    void onBluetoothProbeFinished();
    bool bluetoothPresent_ = false;
    bool bluetoothEnabled_ = false;
    bool bluetoothProbeInFlight_ = false;
    bool bluetoothProbePending_ = false;
    QFutureWatcher<std::pair<bool, bool>>* bluetoothProbeWatcher_ = nullptr;

    std::vector<reducer::SlotIdentityEntry> buildSlotIdentities() const;
    std::optional<reducer::SlotIdentityEntry> resolveKnownSlotTarget(const QString& slotId) const;
    QString resolveLiveSlotIdInternal(const QString& slotId, bool requireBindable,
                                      bool preferDirectTwin) const;
    void syncKnownSlotIdentities();
    int countDirectProblemsForSlot(const models::ControllerSlot& slot, const QString& hostKind,
                                   const QString& hostId, int type) const;
    std::map<std::string, reducer::SlotIdentityEntry> lastKnownSlotIdentities_;
    std::vector<std::string> prevLiveSlotIds_;
    std::map<std::string, std::string> retiredTwinRedirect_;

    // ── Apply sequencer state ────────────────────────────────────────────────
    // The run's parameters are held so the Connection step can hand off to the
    // Destination step without the caller re-supplying them.
    struct ApplyRollback {
        QString priorSlotId;
        QString priorBoundConnectionId;
        std::optional<models::MoonlightBinding> priorMoonlight;
        QString displacedSlotId;
        std::optional<int> priorTypeOnInitialSlot;
        std::optional<int> priorTypeOnLiveSlot;
        bool priorMotionOn = true;
        bool priorRumbleOn = true;
        std::optional<std::string> priorTouchpadMode;
        bool priorMicOn = false;
        bool priorSpeakerOn = true;
        bool bindStarted = false;
    };
    void rollbackHalfAppliedBinding(const ApplyRollback& rollback, const QString& attemptedConnId,
                                    const QString& activeSlotId, bool revertDirect,
                                    const QString& slotToRevert);
    reducer::ApplyState apply_;
    ApplyRollback applyRollback_;
    QString applySlotId_;
    QString applyConnectionId_;
    int applyType_ = 0;
    bool applyMotionOn_ = true;
    bool applyRumbleOn_ = true;
    int applyTouchpadMode_ = 0;
    // The store defaults, restated so an apply that never touched audio writes
    // the same answer the stores would have given.
    bool applyMicOn_ = false;
    bool applySpeakerOn_ = true;
    // The 20 s path budget, the 8 s bind budget, and the 250 ms elapsed tick.
    QTimer* applyPathTimer_ = nullptr;
    QTimer* applyBindTimer_ = nullptr;
    QTimer* applyTickTimer_ = nullptr;

    ExternalOpenSink externalOpenSink_;
    ThemeAppliedSink themeAppliedSink_;

    // Held for the model's lifetime: dropping a subscription stops the store-side
    // republish from reaching the Qt NOTIFYs.
    arch::Observable<source::ThemeMode>::Subscription themeSub_;
    arch::Observable<bool>::Subscription crashSub_;
    arch::Observable<source::BackgroundPreferences>::Subscription backgroundSub_;
    arch::Observable<source::OnboardingState>::Subscription onboardingSub_;
    arch::Observable<composer::WakeState>::Subscription keepAwakeSub_;
    arch::Observable<reducer::KeepAwakePreferences>::Subscription keepAwakePrefsSub_;
    arch::Observable<source::LightbarEnabledMap>::Subscription lightbarSwitchSub_;

    // The updater's whole surface is this one cached slice, republished by the
    // coordinator; the prefs subscription only exists so an external write
    // (the boot gate's quarantine mute) still reaches the toggles.
    reducer::UpdateStatus update_;
    arch::Observable<reducer::UpdateStatus>::Subscription updateSub_;
    arch::Observable<source::UpdatePreferences>::Subscription updatePrefsSub_;

    // Shell-only state & Phase 0 cohesive collaborators.
    source::UiPreferenceStore uiPrefs_;
    dish::input::GamepadNavBridge gamepadNav_;
    PlayUiController playUi_;
    composer::AudioVideoSettingsController avSettings_;
    composer::MultiStreamController multiStream_;
    composer::InputOwnershipCoordinator inputOwnership_;
    composer::MediaPipelineSupervisor mediaSupervisor_;
    composer::AppLibraryCoordinator library_;
    composer::PowerLifecycleBridge powerBridge_;
    bool moonlightSwitchingSettings_ = false;
    bool forceHandheld_ = false;
    dish::screen::SessionInputMode sessionInputMode_ = dish::screen::SessionInputMode::Game;
    bool pointerLocked_ = false;
    std::uint16_t kbdSeq_ = 0U;
    std::uint16_t absPtrSeq_ = 0U;
    std::uint8_t mlAbsButtons_ = 0U;
    bool moonlightPlayOpen_ = false;
    QString moonlightPlayHostId_;
    QString moonlightPlayAppId_;
    QString moonlightPlayAppName_;
    bool moonlightSoundMuted_ = false;
    bool playChromeInteractive_ = false;
    bool virtualMouseSwapSticks_ = false;
    struct PlayDestinationChoice {
        QString kind = QStringLiteral("this_device"); // "this_device" | "cast"
        QString targetId;
        QString label;
    };
    QHash<QString, PlayDestinationChoice> playDestinations_;
    void syncLibraryModelsFor(const QString& pcId, bool liveStateOnly = false);
    void dispatchLiveSettingsResult(const QString& pcId, const QString& appId,
                                    const composer::LiveSettingsApplyResult& res);
    void refreshHandheldDetection();
    void syncInputOwnership();
    QString macAddressForPc(const QString& pcId) const;

    // The last /applist to arrive, keyed by the host it came from, so the picker
    // never renders one host's apps under another's name.
    // A Moonlight binding writes a record and routes the pad; there is no
    // descriptor to PUT and no liveness to wait on, so it settles at once.
    void applyMoonlightBinding(const QString& slotId, const QString& hostId, int type);
    // Re-routes the standing Moonlight bindings whose pad is present and not yet
    // routed. A binding is an intent that outlives a session, so it is the pad
    // appearing that starts one, not the binding being saved.
    void reattachMoonlightBindings();

    QString lastMoonlightAppsHostId_;
    dish::screen::HostStreamCapabilities hostCapabilitiesFor(const QString& pcId) const;
    dish::screen::ResolvedStreamSettings
    resolveStreamSettingsFor(const QString& pcId, const QString& appId,
                             const dish::screen::DisplayProbeInfo& display,
                             bool includeLiveOverrides) const;
    net::MoonlightStreamOptions
    buildMoonlightStreamOptions(const QString& pcId,
                                const dish::screen::ResolvedStreamSettings& resolved) const;

    // ── Diagnostics internals ────────────────────────────────────────────────
    QVariantMap satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    QVariantMap moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    // One poll: the snapshot, and the stick test's sample and clock.
    void onInspectionTick();
    void dropStickTest();
    void publishInputSnapshot(const QVariantMap& snapshot);
    void publishStickTest(std::int64_t nowMs);

    QTimer* inspectionTimer_ = nullptr;
    QString inspectedSlotId_;
    input::StickBench stickBench_;
    QVariantMap inputSnapshot_;
    QVariantMap stickTest_;
    arch::Observable<std::vector<reducer::DiagnosticsEvent>>::Subscription diagnosticsLogSub_;

    // The bundle's facts, gathered from what the page shows and what each host said, and the file
    // it is written to.
    // `reportSlotId` is the controller the report names, the only one whose capture rides.
    composer::BundleFacts diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                                 const QString& reportSlotId = QString()) const;
    std::optional<diagnostics::Json> captureFor(const QString& slotId,
                                                const QString& reportSlotId) const;
    std::optional<composer::BundleReport> reportOf(const QString& category, const QString& text,
                                                   const QString& slotId) const;
    composer::BundleController bundleControllerOf(const models::ControllerSlot& slot) const;
    std::optional<composer::BundleOutput> bundleOutputOf(const models::ControllerSlot& slot) const;
    composer::BundleHost bundleSatelliteOf(const composer::ConnectionRow& link) const;
    composer::BundleSession bundleSessionOf(const net::WifiConnection& conn) const;
    composer::BundleHost bundleMoonlightOf(const net::MoonlightHostRow& row) const;
    QString writeDiagnosticsBundle(const composer::BundleFacts& facts);
    void readDeviceFacts();
    void onHostSnapshots(int generation, composer::HostSnapshots snapshots);
    // The gateway before the collector, which holds it by reference and must go first.
    std::unique_ptr<source::ConnectionSnapshotGateway> snapshotGateway_;
    std::unique_ptr<composer::HostSnapshotCollector> snapshotCollector_;
    composer::HostSnapshots hostSnapshots_;
    std::optional<diagnostics::PowerStatusBytes> powerStatus_;
    std::optional<int> usbHostControllers_;
    bool reportReady_ = false;
    // A preparation answered after a newer one started is not the one on screen.
    int reportGeneration_ = 0;
    // The capture in progress, polled until its reports are in, and the captures taken this run.
    struct StoredCapture {
        diagnostics::UsbHardwareFacts hardware;
        std::vector<diagnostics::RestReport> reports;
    };
    void onCaptureTick();
    void finishCapture(diagnostics::CaptureProgress progress);
    QTimer* captureTimer_ = nullptr;
    QString captureSlotId_;
    int capturePolls_ = 0;
    std::optional<diagnostics::CaptureProgress> captureProgress_;
    std::map<QString, StoredCapture> captures_;
    arch::Observable<source::controllerdb::ControllerDbStatus>::Subscription controllerDbSub_;
    arch::Observable<source::ControllerDbPreferences>::Subscription controllerDbPrefsSub_;
    arch::Observable<source::PadTestOutcomeMap>::Subscription outcomesSub_;

    // Bounded one-shot toast action registry (D-91 Undo channel).
    static constexpr std::size_t kMaxPendingToastActions = 16;
    std::uint64_t nextToastActionId_ = 1;
    std::map<QString, std::function<void()>> toastActions_;
    std::deque<QString> toastActionOrder_;
};

} // namespace dish::qml
