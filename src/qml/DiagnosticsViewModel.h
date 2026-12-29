// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML sub-facade (`App.diagnostics`) for live telemetry, flight-recorder log,
// input inspector, stick/feedback bench, controller DB, and problem reports.

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightManager.h"
#include "architecture/Observable.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionsComposer.h"
#include "composer/DiagnosticsSessionCoordinator.h"
#include "core/controllerdb/AttachedRecords.h"
#include "core/controllerdb/ControllerCatalog.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "core/diagnostics/WriteVerdict.h"
#include "core/reducer/BenchItems.h"
#include "core/reducer/DiagnosticsLog.h"
#include "qml/DiagnosticsBundleProjector.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/http/ConnectionSnapshotGateway.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/system/MachineIdentity.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QTimer;

namespace dish {
class SlotRouter;
} // namespace dish

namespace dish::composer {
class FeedbackBenchCoordinator;
} // namespace dish::composer

namespace dish::ports {
class IClock;
class ITimerScheduler;
} // namespace dish::ports

namespace dish::input {
class GamepadInputProcessor;
class SDLGamepadBridge;
} // namespace dish::input

namespace dish::net {
class WifiConnection;
} // namespace dish::net

namespace dish::source {
class DiagnosticsHandoff;
} // namespace dish::source

namespace dish::source::audio {
class SpeakerPlayoutEngine;
} // namespace dish::source::audio

namespace dish::qml {

struct DiagnosticsPorts {
    input::GamepadInputProcessor* processor = nullptr;
    const SlotRouter* router = nullptr;
    const source::audio::SpeakerPlayoutEngine* speakerEngine = nullptr;
    const input::SDLGamepadBridge* bridge = nullptr;
    composer::FeedbackBenchCoordinator* bench = nullptr;
    source::DiagnosticsHandoff* handoff = nullptr;
    source::ControllerDbPreferenceStore* controllerDbPrefs = nullptr;
    source::PadTestOutcomeStore* padOutcomes = nullptr;
    const arch::Observable<std::vector<reducer::DiagnosticsEvent>>* diagnosticsLog = nullptr;
    const arch::Observable<source::controllerdb::ControllerDbStatus>* controllerDbStatus = nullptr;
    ports::IClock* clock = nullptr;
    ports::ITimerScheduler* scheduler = nullptr;
    source::MachineIdentity machine{};
    std::function<void()> checkControllerDbNow;
    std::function<bool(const QString&, reducer::BenchItem)> benchOffers;
    std::function<const models::ControllerSlot*(const QString&)> slotById;
    std::function<QList<models::ControllerSlot>()> allSlots;
    std::function<std::vector<composer::ConnectionRow>()> satelliteRows;
    std::function<const net::WifiConnection*(const QString&)> wifiConnection;
    std::function<bool(const QString&, int, const source::ConnectionSnapshotGateway::RawReply&)>
        fetchConnectionDiagnostics;
    std::function<QList<net::MoonlightHostRow>()> moonlightHostRows;
    std::function<QString(const QString&)> moonlightBoundHostFor;
    std::function<int(const QString&)> moonlightBindingType;
    std::function<QString(const QString&)> moonlightServerAppVersion;
    std::function<QList<models::MoonlightBinding>()> moonlightBindings;
    std::function<int(const QString&, const QString&)> currentTypeForConnection;
    std::function<QList<composer::PickableType>(const QString&)> pickableTypesForConnection;
    std::function<QString(const QString&)> touchpadModeFor;
    std::function<bool(const QString&)> motionEnabledFor;
    std::function<bool(const QString&)> rumbleEnabledFor;
    std::function<bool(const QString&)> micEnabledFor;
    std::function<bool(const QString&)> speakerEnabledFor;
    std::function<QVariantList(const QString&, int, const QString&, const QString&, const QString&,
                               bool, bool, int, bool, bool)>
        capabilityForCandidate;
    std::function<std::shared_ptr<const controllerdb::ControllerCatalog>()> controllerCatalog;
    AttachedIdentityLookup attachedIdentity;
    CachedCatalogLookup cachedCatalog;
    DirectDeviceLookup directDeviceFor;
    DirectWriteLookup lastDirectWrite;
    std::function<void(bool)> setInputInspectionActive;
    std::function<bool(const QString&)> armDirectCapture;
    std::function<std::vector<diagnostics::CapturedReport>(const QString&)> directCapturedReports;
    std::function<std::optional<diagnostics::PowerStatusBytes>()> readPowerStatus;
    std::function<std::optional<int>()> countUsbHostControllers;
    std::function<void()> onInspectionChanged;
};

class DiagnosticsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(int eventsPerSec READ eventsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(int sendsPerSec READ sendsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong totalSent READ totalSent NOTIFY telemetryChanged)
    Q_PROPERTY(bool controllerDbChecksEnabled READ controllerDbChecksEnabled WRITE
                   setControllerDbChecksEnabled NOTIFY controllerDbChanged)
    Q_PROPERTY(QVariantMap controllerDb READ controllerDb NOTIFY controllerDbChanged)
    Q_PROPERTY(QString machineModel READ machineModel CONSTANT)
    Q_PROPERTY(QString osVersion READ osVersion CONSTANT)
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportReadyChanged)
    Q_PROPERTY(QVariantMap controllerCapture READ controllerCapture NOTIFY controllerCaptureChanged)
    Q_PROPERTY(QVariantMap inputSnapshot READ inputSnapshot NOTIFY inputSnapshotChanged)
    Q_PROPERTY(QVariantMap stickTest READ stickTest NOTIFY stickTestChanged)

  public:
    explicit DiagnosticsViewModel(DiagnosticsPorts ports, QObject* parent = nullptr);
    ~DiagnosticsViewModel() override;

    void setWindowVisible(bool visible);
    bool isInspecting() const;

    int eventsPerSec() const { return eventsPerSec_; }
    int sendsPerSec() const { return sendsPerSec_; }
    qulonglong totalSent() const { return totalSent_; }
    bool controllerDbChecksEnabled() const;
    Q_INVOKABLE void setControllerDbChecksEnabled(bool enabled);
    QVariantMap controllerDb() const;
    QString machineModel() const { return ports_.machine.model; }
    QString osVersion() const { return ports_.machine.os; }
    bool reportReady() const;
    QVariantMap controllerCapture() const;
    QVariantMap inputSnapshot() const { return inputSnapshot_; }
    QVariantMap stickTest() const { return stickTest_; }

    Q_INVOKABLE void setTelemetryActive(bool active);
    Q_INVOKABLE QVariantList diagnosticsHosts() const;
    Q_INVOKABLE QVariantMap bindingDiagnostics(const QString& slotId) const;
    Q_INVOKABLE QVariantList diagnosticsLog() const;
    Q_INVOKABLE void copyToClipboard(const QString& text) const;
    Q_INVOKABLE void startInputInspection(const QString& slotId);
    Q_INVOKABLE void stopInputInspection();
    Q_INVOKABLE void startStickTest(const QString& kind);
    Q_INVOKABLE QStringList benchItems(const QString& slotId) const;
    Q_INVOKABLE void startBenchTest(const QString& slotId, const QString& test);
    Q_INVOKABLE void stopBenchTest(const QString& slotId);
    Q_INVOKABLE void answerBenchTest(const QString& slotId, bool worked);
    Q_INVOKABLE QVariantMap benchState(const QString& slotId) const;
    Q_INVOKABLE void checkControllerDbNow();
    Q_INVOKABLE QVariantMap controllerRecordFacts(const QString& slotId) const;
    Q_INVOKABLE QVariantMap lastTestOutcome(const QString& slotId) const;
    Q_INVOKABLE QVariantList diagnosticsControllers() const;
    Q_INVOKABLE QString saveDiagnostics();
    Q_INVOKABLE void prepareReport();
    Q_INVOKABLE QString reportPreview(const QString& category, const QString& text,
                                      const QString& slotId) const;
    Q_INVOKABLE bool sendReport(const QString& category, const QString& categoryWords,
                                const QString& text, const QString& slotId, const QString& summary);
    Q_INVOKABLE bool captureController(const QString& slotId);

  signals:
    void telemetryChanged();
    void diagnosticsLogChanged();
    void inputSnapshotChanged();
    void stickTestChanged();
    void controllerDbChanged();
    void testOutcomesChanged();
    void benchChanged();
    void diagnosticsMailHandedOff(bool viaMailClient, const QString& fileName);
    void reportReadyChanged();
    void controllerCaptureChanged();

  private:
    void onTelemetryTick();
    void updateTelemetryTimerState();
    void publishInputSnapshot(const QVariantMap& snapshot);
    void publishStickTest(std::int64_t nowMs);
    QVariantMap satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    QVariantMap moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    composer::BundleFacts diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                                 const QString& reportSlotId = QString()) const;
    std::optional<composer::BundleReport> reportOf(const QString& category, const QString& text,
                                                   const QString& slotId) const;

    DiagnosticsPorts ports_;
    QTimer* telemetryTimer_ = nullptr;
    bool windowVisible_ = true;
    bool telemetryActive_ = false;
    int eventsPerSec_ = 0;
    int sendsPerSec_ = 0;
    qulonglong totalSent_ = 0;
    QVariantMap inputSnapshot_;
    QVariantMap stickTest_;

    std::unique_ptr<source::ConnectionSnapshotGateway> snapshotGateway_;
    std::unique_ptr<composer::DiagnosticsSessionCoordinator> diagnosticsSession_;
    arch::Observable<std::vector<reducer::DiagnosticsEvent>>::Subscription diagnosticsLogSub_;
    arch::Observable<source::controllerdb::ControllerDbStatus>::Subscription controllerDbSub_;
    arch::Observable<source::ControllerDbPreferences>::Subscription controllerDbPrefsSub_;
    arch::Observable<source::PadTestOutcomeMap>::Subscription outcomesSub_;
};

} // namespace dish::qml
