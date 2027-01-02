// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/DiagnosticsViewModel.h"

#include "qml/UserNoticeCopy.h"

#include "Input/GamepadInputProcessor.h"
#include "Network/WifiConnection.h"
#include "app/SlotRouter.h"
#include "composer/DiagnosticsRecorder.h"
#include "composer/FeedbackBenchCoordinator.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/diagnostics/ReportForm.h"
#include "core/diagnostics/UsbHost.h"
#include "qml/ConnectionMaps.h"
#include "qml/DiagnosticsMaps.h"
#include "qml/RenderTokens.h"
#include "source/diagnostics/DiagnosticsBundleJson.h"
#include "source/system/DiagnosticsHandoff.h"

#include <QClipboard>
#include <QDateTime>
#include <QGuiApplication>
#include <QTimer>

#include <string>
#include <string_view>
#include <utility>

#ifndef DISH_VERSION
#define DISH_VERSION "0.0.0"
#endif

namespace dish::qml {

namespace {

controllerdb::HostFacts hostFactsOf(const source::MachineIdentity& machine) {
    return controllerdb::HostFacts{machine.model.toStdString(), machine.windowsMajor};
}

} // namespace

DiagnosticsViewModel::DiagnosticsViewModel(DiagnosticsPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)) {
    telemetryTimer_ = new QTimer(this);
    telemetryTimer_->setInterval(1'000);
    QObject::connect(telemetryTimer_, &QTimer::timeout, this,
                     &DiagnosticsViewModel::onTelemetryTick);

    if (ports_.diagnosticsLog != nullptr) {
        diagnosticsLogSub_ = ports_.diagnosticsLog->subscribe(
            [this](const std::vector<reducer::DiagnosticsEvent>&) { emit diagnosticsLogChanged(); },
            false);
    }
    if (ports_.controllerDbStatus != nullptr) {
        controllerDbSub_ = ports_.controllerDbStatus->subscribe(
            [this](const source::controllerdb::ControllerDbStatus&) { emit controllerDbChanged(); },
            false);
    }
    if (ports_.controllerDbPrefs != nullptr) {
        controllerDbPrefsSub_ = ports_.controllerDbPrefs->state().subscribe(
            [this](const source::ControllerDbPreferences&) { emit controllerDbChanged(); }, false);
    }
    if (ports_.padOutcomes != nullptr) {
        outcomesSub_ = ports_.padOutcomes->state().subscribe(
            [this](const source::PadTestOutcomeMap&) { emit testOutcomesChanged(); }, false);
    }
    if (ports_.bench != nullptr) {
        QObject::connect(ports_.bench, &composer::FeedbackBenchCoordinator::benchChanged, this,
                         &DiagnosticsViewModel::benchChanged);
    }
    if (ports_.handoff != nullptr) {
        QObject::connect(ports_.handoff, &source::DiagnosticsHandoff::handedOff, this,
                         &DiagnosticsViewModel::diagnosticsMailHandedOff);
    }

    snapshotGateway_ = std::make_unique<source::ConnectionSnapshotGateway>(
        [fetch = ports_.fetchConnectionDiagnostics](
            const QString& key, int timeoutMs,
            const source::ConnectionSnapshotGateway::RawReply& reply) {
            if (!fetch || !fetch(key, timeoutMs, reply)) { reply(0, false, QByteArray()); }
        });

    if (ports_.clock != nullptr && ports_.scheduler != nullptr) {
        composer::DiagnosticsSessionPort diagPort;
        diagPort.setInputInspectionActive = ports_.setInputInspectionActive;
        diagPort.inspectInput = [proc = ports_.processor](const std::string& sid) {
            return proc != nullptr ? proc->inspect(sid)
                                   : input::GamepadInputProcessor::Inspection{};
        };
        diagPort.startBench = [bench = ports_.bench](const QString& sid, reducer::BenchTest test) {
            if (bench != nullptr) { bench->start(sid, test); }
        };
        diagPort.endBenchTest = [bench = ports_.bench](const QString& sid,
                                                       reducer::BenchTest test) {
            if (bench != nullptr) { bench->endTest(sid, test); }
        };
        diagPort.cancelBench = [bench = ports_.bench](const QString& sid, reducer::BenchTest test) {
            if (bench != nullptr) { bench->cancel(sid, test); }
        };
        diagPort.armDirectCapture = ports_.armDirectCapture;
        diagPort.directCapturedReports = ports_.directCapturedReports;
        diagPort.directHardwareFacts =
            [lookup = ports_.directDeviceFor](
                const QString& sid) -> std::optional<diagnostics::UsbHardwareFacts> {
            if (!lookup) { return std::nullopt; }
            const auto dev = lookup(sid);
            return dev.has_value() ? std::optional<diagnostics::UsbHardwareFacts>(dev->hardware)
                                   : std::nullopt;
        };
        diagPort.askableLiveSatellites = [rowsFn = ports_.satelliteRows,
                                          connFn = ports_.wifiConnection]() {
            std::vector<std::string> live;
            if (!rowsFn || !connFn) { return live; }
            for (const auto& link : rowsFn()) {
                const auto* conn = connFn(QString::fromStdString(link.id));
                if (conn != nullptr && conn->client() && !satelliteIsOlder(*conn)) {
                    live.push_back(link.id);
                }
            }
            return live;
        };
        diagPort.readPowerStatus = ports_.readPowerStatus;
        diagPort.countUsbHostControllers = ports_.countUsbHostControllers;
        diagnosticsSession_ = std::make_unique<composer::DiagnosticsSessionCoordinator>(
            std::move(diagPort), snapshotGateway_.get(), ports_.clock, ports_.scheduler, this);
        QObject::connect(
            diagnosticsSession_.get(), &composer::DiagnosticsSessionCoordinator::inputSampled, this,
            [this](const input::GamepadInputProcessor::Inspection& seen) {
                if (diagnosticsSession_ != nullptr && diagnosticsSession_->isInspecting()) {
                    publishInputSnapshot(inputSnapshotRow(seen));
                } else {
                    publishInputSnapshot({});
                }
            });
        QObject::connect(diagnosticsSession_.get(),
                         &composer::DiagnosticsSessionCoordinator::stickBenchChanged, this,
                         &DiagnosticsViewModel::publishStickTest);
        QObject::connect(diagnosticsSession_.get(),
                         &composer::DiagnosticsSessionCoordinator::controllerCaptureChanged, this,
                         &DiagnosticsViewModel::controllerCaptureChanged);
        QObject::connect(diagnosticsSession_.get(),
                         &composer::DiagnosticsSessionCoordinator::reportReadyChanged, this,
                         &DiagnosticsViewModel::reportReadyChanged);
    }
}

DiagnosticsViewModel::~DiagnosticsViewModel() {
    diagnosticsLogSub_ = {};
    controllerDbSub_ = {};
    controllerDbPrefsSub_ = {};
    outcomesSub_ = {};
    diagnosticsSession_.reset();
    snapshotGateway_.reset();
}

void DiagnosticsViewModel::setWindowVisible(bool visible) {
    if (windowVisible_ == visible) { return; }
    windowVisible_ = visible;
    updateTelemetryTimerState();
}

bool DiagnosticsViewModel::isInspecting() const {
    return diagnosticsSession_ != nullptr && diagnosticsSession_->isInspecting();
}

void DiagnosticsViewModel::setTelemetryActive(bool active) {
    if (telemetryActive_ == active) { return; }
    telemetryActive_ = active;
    updateTelemetryTimerState();
}

void DiagnosticsViewModel::updateTelemetryTimerState() {
    const bool shouldRun = windowVisible_ && telemetryActive_;
    if (shouldRun == telemetryTimer_->isActive()) { return; }
    if (shouldRun) {
        onTelemetryTick();
        telemetryTimer_->start();
    } else {
        telemetryTimer_->stop();
    }
}

void DiagnosticsViewModel::onTelemetryTick() {
    if (ports_.processor == nullptr) { return; }
    const auto snap = ports_.processor->drainTelemetry();
    if (snap.events == eventsPerSec_ && snap.sends == sendsPerSec_ &&
        snap.totalSent == totalSent_) {
        return;
    }
    eventsPerSec_ = snap.events;
    sendsPerSec_ = snap.sends;
    totalSent_ = snap.totalSent;
    emit telemetryChanged();
}

QVariantList DiagnosticsViewModel::diagnosticsHosts() const {
    QVariantList out;
    if (!ports_.satelliteRows || !ports_.wifiConnection) { return out; }
    for (const auto& link : ports_.satelliteRows()) {
        const auto* conn = ports_.wifiConnection(QString::fromStdString(link.id));
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        out.append(hostCardRow(link, facts));
    }
    return out;
}

QVariantMap DiagnosticsViewModel::bindingDiagnostics(const QString& slotId) const {
    const auto* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    if (slot == nullptr) { return {}; }
    const QString moonHost =
        ports_.moonlightBoundHostFor ? ports_.moonlightBoundHostFor(slotId) : QString();
    if (!moonHost.isEmpty()) { return moonlightBindingDiagnostics(*slot, moonHost); }
    if (slot->boundConnectionId.has_value()) {
        return satelliteBindingDiagnostics(*slot, *slot->boundConnectionId);
    }
    return {{QStringLiteral("bound"), false}};
}

QVariantMap DiagnosticsViewModel::satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                                              const QString& hostId) const {
    const auto* conn = ports_.wifiConnection ? ports_.wifiConnection(hostId) : nullptr;
    const BindingWireFacts wire =
        conn != nullptr ? bindingWireFactsOf(*conn, slot.id) : BindingWireFacts{};
    const int fallbackType =
        ports_.currentTypeForConnection ? ports_.currentTypeForConnection(hostId, slot.id) : 0;
    const int type = bindingTypeOf(wire, fallbackType);
    const QString tpMode = ports_.touchpadModeFor ? ports_.touchpadModeFor(hostId) : QString();
    const int touchpadPick = touchpadPickIndex(tpMode);
    QVariantMap row = bindingWireRow(wire);
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("satellite");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = composer::boundHostLabelOf(slot);
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("typeName")] =
        ports_.pickableTypesForConnection
            ? catalogTypeName(ports_.pickableTypesForConnection(hostId), type)
            : QString();
    if (ports_.capabilityForCandidate) {
        row[QStringLiteral("capabilities")] = ports_.capabilityForCandidate(
            slot.id, type, QStringLiteral("satellite"), hostId,
            tokens::desiredPathToken(slot.desiredPath),
            !ports_.motionEnabledFor || ports_.motionEnabledFor(slot.id),
            !ports_.rumbleEnabledFor || ports_.rumbleEnabledFor(slot.id), touchpadPick,
            ports_.micEnabledFor && ports_.micEnabledFor(slot.id),
            !ports_.speakerEnabledFor || ports_.speakerEnabledFor(slot.id));
    }
    return row;
}

QVariantMap DiagnosticsViewModel::moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                                              const QString& hostId) const {
    const int type = ports_.moonlightBindingType ? ports_.moonlightBindingType(slot.id)
                                                 : models::kMoonlightDeviceAuto;
    QVariantMap row = bindingWireRow(BindingWireFacts{});
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("moonlight");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] =
        ports_.moonlightHostRows ? moonlightHostLabel(ports_.moonlightHostRows(), hostId) : hostId;
    row[QStringLiteral("touchpadPick")] = kTouchpadPickOff;
    row[QStringLiteral("solvedType")] = type;
    if (ports_.capabilityForCandidate) {
        row[QStringLiteral("capabilities")] = ports_.capabilityForCandidate(
            slot.id, type, QStringLiteral("moonlight"), hostId,
            tokens::desiredPathToken(slot.desiredPath),
            !ports_.motionEnabledFor || ports_.motionEnabledFor(slot.id),
            !ports_.rumbleEnabledFor || ports_.rumbleEnabledFor(slot.id), kTouchpadPickOff,
            ports_.micEnabledFor && ports_.micEnabledFor(slot.id),
            !ports_.speakerEnabledFor || ports_.speakerEnabledFor(slot.id));
    }
    return row;
}

QVariantList DiagnosticsViewModel::diagnosticsLog() const {
    return ports_.diagnosticsLog != nullptr ? diagnosticsLogRows(ports_.diagnosticsLog->value())
                                            : QVariantList{};
}

void DiagnosticsViewModel::copyToClipboard(const QString& text) const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(text); }
}

void DiagnosticsViewModel::startInputInspection(const QString& slotId) {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->startInputInspection(slotId); }
    if (ports_.onInspectionChanged) { ports_.onInspectionChanged(); }
}

void DiagnosticsViewModel::stopInputInspection() {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->stopInputInspection(); }
    if (ports_.onInspectionChanged) { ports_.onInspectionChanged(); }
}

void DiagnosticsViewModel::startStickTest(const QString& kind) {
    const auto parsed = stickTestKindFrom(kind);
    if (diagnosticsSession_ == nullptr || !parsed.has_value()) { return; }
    diagnosticsSession_->startStickTest(*parsed);
}

QStringList DiagnosticsViewModel::benchItems(const QString& slotId) const {
    return ports_.router != nullptr ? benchItemsRow(ports_.router->feedbackInputs(slotId))
                                    : QStringList{};
}

void DiagnosticsViewModel::startBenchTest(const QString& slotId, const QString& test) {
    const auto parsed = benchTestFrom(test);
    if (ports_.bench == nullptr || slotId.isEmpty() || !parsed.has_value()) { return; }
    if (!ports_.benchOffers || !ports_.benchOffers(slotId, reducer::benchItemOf(*parsed))) {
        return;
    }
    ports_.bench->start(slotId, *parsed);
}

void DiagnosticsViewModel::stopBenchTest(const QString& slotId) {
    if (ports_.bench != nullptr) { ports_.bench->endNow(slotId); }
}

void DiagnosticsViewModel::answerBenchTest(const QString& slotId, bool worked) {
    if (ports_.bench != nullptr) { ports_.bench->answer(slotId, worked); }
}

QVariantMap DiagnosticsViewModel::benchState(const QString& slotId) const {
    if (ports_.bench == nullptr) { return {}; }
    return benchStateRow(BenchStateInputs{ports_.bench->runFor(slotId),
                                          ports_.bench->micMeterFor(slotId),
                                          ports_.bench->unavailableFor(slotId)});
}

void DiagnosticsViewModel::publishInputSnapshot(const QVariantMap& snapshot) {
    if (snapshot == inputSnapshot_) { return; }
    inputSnapshot_ = snapshot;
    emit inputSnapshotChanged();
}

void DiagnosticsViewModel::publishStickTest(std::int64_t nowMs) {
    if (diagnosticsSession_ == nullptr) { return; }
    const QVariantMap next = stickTestRow(diagnosticsSession_->stickBench(), nowMs);
    if (next == stickTest_) { return; }
    stickTest_ = next;
    emit stickTestChanged();
}

bool DiagnosticsViewModel::controllerDbChecksEnabled() const {
    return ports_.controllerDbPrefs != nullptr && ports_.controllerDbPrefs->checksEnabled();
}

void DiagnosticsViewModel::setControllerDbChecksEnabled(bool enabled) {
    if (ports_.controllerDbPrefs != nullptr) {
        ports_.controllerDbPrefs->setChecksEnabled(enabled);
    }
}

QVariantMap DiagnosticsViewModel::controllerDb() const {
    return ports_.controllerDbStatus != nullptr
               ? controllerDbRow(ports_.controllerDbStatus->value())
               : QVariantMap{};
}

void DiagnosticsViewModel::checkControllerDbNow() {
    if (ports_.checkControllerDbNow) { ports_.checkControllerDbNow(); }
}

QVariantMap DiagnosticsViewModel::controllerRecordFacts(const QString& slotId) const {
    const models::ControllerSlot* slot = ports_.slotById ? ports_.slotById(slotId) : nullptr;
    RecordCardInputs inputs;
    if (ports_.attachedIdentity) { inputs.identity = ports_.attachedIdentity(slotId); }
    if (ports_.controllerCatalog) { inputs.catalog = ports_.controllerCatalog(); }
    inputs.locale = diagnosticsStringsLocale();
    const bool overBluetooth = slot != nullptr && slot->bluetooth;
    inputs.transport =
        overBluetooth ? controllerdb::Transport::Bluetooth : controllerdb::Transport::Usb;
    inputs.host = hostFactsOf(ports_.machine);
    QVariantMap row = controllerRecordRow(inputs);
    if (ports_.lastDirectWrite) {
        row[QStringLiteral("lastWrite")] = writeVerdictRow(ports_.lastDirectWrite(slotId));
    }
    if (ports_.padOutcomes != nullptr) {
        row[QStringLiteral("lastTest")] =
            testOutcomeRow(ports_.padOutcomes->lastFor(slotId.toStdString()));
    }
    return row;
}

QVariantMap DiagnosticsViewModel::lastTestOutcome(const QString& slotId) const {
    return ports_.padOutcomes != nullptr
               ? testOutcomeRow(ports_.padOutcomes->lastFor(slotId.toStdString()))
               : QVariantMap{};
}

QVariantList DiagnosticsViewModel::diagnosticsControllers() const {
    QVariantList out;
    if (!ports_.allSlots) { return out; }
    for (const models::ControllerSlot& slot : ports_.allSlots()) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slotDisplayName(slot);
        row[QStringLiteral("recordId")] = QString();
        row[QStringLiteral("chip")] = QString();
        if (ports_.attachedIdentity) {
            const auto identity = ports_.attachedIdentity(slot.id);
            if (identity.has_value() && identity->record.has_value()) {
                const controllerdb::ControllerRecord& record = *identity->record;
                const std::string_view chip =
                    controllerdb::verificationChipToken(record.verification);
                row[QStringLiteral("recordId")] = QString::fromStdString(record.id);
                row[QStringLiteral("chip")] =
                    QString::fromLatin1(chip.data(), static_cast<qsizetype>(chip.size()));
            }
        }
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        out.append(row);
    }
    return out;
}

composer::BundleFacts
DiagnosticsViewModel::diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                             const QString& reportSlotId) const {
    composer::BundleFacts facts;
    facts.createdAtMs = QDateTime::currentMSecsSinceEpoch();
    facts.report = std::move(report);
    facts.appVersion = DISH_VERSION;
    facts.model = ports_.machine.model.toStdString();
    facts.os = ports_.machine.os.toStdString();
    facts.arch = ports_.machine.arch.toStdString();
    if (diagnosticsSession_ != nullptr) {
        facts.power = diagnostics::powerFactsOf(diagnosticsSession_->powerStatus());
        facts.usbHost = diagnostics::usbHostOf(diagnosticsSession_->usbHostControllers());
    }
    if (ports_.controllerDbStatus != nullptr) {
        facts.controllerDb = bundleControllerDbOf(ports_.controllerDbStatus->value());
    }

    if (ports_.allSlots && ports_.padOutcomes != nullptr && ports_.processor != nullptr &&
        ports_.speakerEngine != nullptr) {
        for (const models::ControllerSlot& slot : ports_.allSlots()) {
            composer::BundleController c = buildBundleController(
                slot, ports_.attachedIdentity, ports_.directDeviceFor, ports_.lastDirectWrite,
                *ports_.padOutcomes, *ports_.processor, ports_.router, *ports_.speakerEngine,
                ports_.bridge);
            if (diagnosticsSession_ != nullptr) {
                c.capture = diagnosticsSession_->captureJsonFor(slot.id, reportSlotId);
            }
            facts.controllers.push_back(std::move(c));
        }
    }
    if (ports_.satelliteRows && ports_.wifiConnection) {
        for (const auto& link : ports_.satelliteRows()) {
            const QString id = QString::fromStdString(link.id);
            facts.hosts.push_back(
                buildBundleSatellite(link, ports_.wifiConnection(id), ports_.cachedCatalog,
                                     ports_.attachedIdentity, diagnosticsSession_.get()));
            facts.hostLabels.push_back(link.label);
            facts.hostAddresses.push_back(link.ip);
        }
    }
    if (ports_.moonlightHostRows && ports_.moonlightBindings) {
        const auto bindings = ports_.moonlightBindings();
        for (const auto& row : ports_.moonlightHostRows()) {
            if (!row.paired) { continue; }
            const QString ver = ports_.moonlightServerAppVersion
                                    ? ports_.moonlightServerAppVersion(row.id)
                                    : QString();
            facts.hosts.push_back(
                buildBundleMoonlight(row, ver, bindings, ports_.attachedIdentity));
            facts.hostLabels.push_back(row.name.toStdString());
            facts.hostAddresses.push_back(row.ip.toStdString());
        }
    }
    if (ports_.diagnosticsLog != nullptr) {
        for (const QVariant& row : diagnosticsLogRows(ports_.diagnosticsLog->value())) {
            facts.log.push_back(bundleLogEventOf(row.toMap()));
        }
    }
    return facts;
}

QString DiagnosticsViewModel::saveDiagnostics() {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->readDeviceFacts(); }
    const QString path = writeDiagnosticsBundleFile(diagnosticsBundleFacts(std::nullopt));
    if (!path.isEmpty()) { source::revealInExplorer(path); }
    return path;
}

bool DiagnosticsViewModel::captureController(const QString& slotId) {
    return diagnosticsSession_ != nullptr && diagnosticsSession_->captureController(slotId);
}

QVariantMap DiagnosticsViewModel::controllerCapture() const {
    const std::string_view state = diagnosticsCaptureStateToken(
        diagnosticsSession_ != nullptr ? diagnosticsSession_->captureProgress() : std::nullopt);
    QVariantMap row;
    row[QStringLiteral("slotId")] =
        diagnosticsSession_ != nullptr ? diagnosticsSession_->captureSlotId() : QString();
    row[QStringLiteral("state")] =
        QString::fromLatin1(state.data(), static_cast<qsizetype>(state.size()));
    return row;
}

bool DiagnosticsViewModel::reportReady() const {
    return diagnosticsSession_ != nullptr && diagnosticsSession_->reportReady();
}

void DiagnosticsViewModel::prepareReport() {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->prepareReport(); }
}

std::optional<composer::BundleReport> DiagnosticsViewModel::reportOf(const QString& category,
                                                                     const QString& text,
                                                                     const QString& slotId) const {
    const auto known = diagnostics::reportCategoryFromToken(category.toStdString());
    const diagnostics::ReportCategory picked = known.value_or(diagnostics::ReportCategory::Other);
    composer::BundleReport report;
    report.category = std::string(diagnostics::reportCategoryToken(picked));
    report.text = text.trimmed().toStdString();
    const models::ControllerSlot* slot =
        !slotId.isEmpty() && ports_.slotById ? ports_.slotById(slotId) : nullptr;
    if (slot != nullptr) {
        const auto identity =
            ports_.attachedIdentity ? ports_.attachedIdentity(slot->id) : std::nullopt;
        const std::optional<std::string> record =
            identity.has_value() && identity->record.has_value()
                ? std::optional<std::string>(identity->record->id)
                : std::nullopt;
        report.controller = diagnostics::reportControllerOf(record, slot->name.toStdString());
    }
    return report;
}

QString DiagnosticsViewModel::reportPreview(const QString& category, const QString& text,
                                            const QString& slotId) const {
    return QString::fromStdString(source::buildDiagnosticsBundle(
        diagnosticsBundleFacts(reportOf(category, text, slotId), slotId)));
}

bool DiagnosticsViewModel::sendReport(const QString& category, const QString& categoryWords,
                                      const QString& text, const QString& slotId,
                                      const QString& summary) {
    if (ports_.handoff == nullptr) { return false; }
    const QString path = writeDiagnosticsBundleFile(
        diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    if (path.isEmpty()) { return false; }
    source::DiagnosticsMail mail;
    mail.to = QString::fromLatin1(diagnostics::kSupportAddress.data(),
                                  static_cast<qsizetype>(diagnostics::kSupportAddress.size()));
    mail.subject = QString::fromStdString(diagnostics::reportSubject(
        categoryWords.toStdString(), DISH_VERSION, ports_.machine.model.toStdString()));
    mail.body = QString::fromStdString(
        diagnostics::reportMailBody(text.toStdString(), summary.toStdString()));
    mail.attachmentPath = path;
    return ports_.handoff->send(mail);
}

} // namespace dish::qml
