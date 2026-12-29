// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/DiagnosticsBundleProjector.h"

#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "Models/MoonlightHost.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "app/SlotRouter.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/HostSnapshot.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/diagnostics/PadLanes.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/model/Protocol.h"
#include "core/reducer/FeedbackRouting.h"
#include "qml/DiagnosticsMaps.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/system/DiagnosticsHandoff.h"

#include <QDateTime>
#include <QLocale>

#include <array>
#include <string>
#include <utility>

namespace dish::qml {

namespace {

std::string controllerTypeName(const std::optional<models::CatalogDto>& catalog, int type) {
    if (catalog.has_value()) {
        for (const auto& known : catalog->controllerTypes) {
            if (known.id == type && !known.slug.isEmpty()) { return known.slug.toStdString(); }
        }
    }
    return std::to_string(type);
}

std::optional<std::string> nonEmpty(const QString& text) {
    if (text.isEmpty()) { return std::nullopt; }
    return text.toStdString();
}

composer::BundleCapabilities
bundleCapabilitiesOf(const models::CapabilitiesDto& caps,
                     const std::optional<models::CatalogDto>& catalog) {
    composer::BundleCapabilities out;
    out.serverVersion = caps.serverVersion.toStdString();
    out.protocol = caps.protocolVersion;
    for (const auto& backend : caps.backends) {
        out.backends.push_back(composer::BundleCapabilitiesBackend{
            backend.id.toStdString(), backend.supported, backend.available, backend.audio});
    }
    if (caps.hasControllerAudioBlock) {
        out.controllerAudio = composer::BundleControllerAudio{
            caps.controllerAudioEnabled, caps.controllerAudioMic, caps.controllerAudioSpeaker,
            caps.controllerAudioHapticAudio};
    }
    if (catalog.has_value()) { out.catalogVersion = catalog->catalogVersion; }
    return out;
}

std::optional<composer::BundleRtt> bundleRttOf(const net::SatelliteClient& client) {
    const reducer::LatencySummary latency = client.latencySummary();
    if (latency.samples <= 0) { return std::nullopt; }
    return composer::BundleRtt{latency.rttP50Ms, latency.rttP99Ms, latency.samples};
}

composer::BundleInputState
bundleInputStateOf(const input::GamepadInputProcessor::DeviceState& state) {
    return composer::BundleInputState{state.wButtons, state.lx, state.ly, state.rx,
                                      state.ry,       state.lt, state.rt, state.extButtons};
}

std::optional<std::uint8_t> endpointAddressOf(int address) {
    if (address < 0) { return std::nullopt; }
    return static_cast<std::uint8_t>(address);
}

void addDescriptorFacts(composer::BundleHardware& hw, const source::usb::UsbDeviceInfo& device) {
    const diagnostics::UsbHardwareFacts& facts = device.hardware;
    hw.endpointsRead = device.endpointsRead;
    hw.endpointIn = endpointAddressOf(device.endpointInAddress);
    hw.endpointOut = endpointAddressOf(device.endpointOutAddress);
    hw.bcdDevice = facts.bcdDevice.value_or(static_cast<std::uint16_t>(device.bcdDevice));
    if (!facts.interfaces.empty()) { hw.interfaces = facts.interfaces; }
    hw.descriptorSha256 = diagnostics::rawDescriptorsSha256(facts);
}

std::optional<composer::BundleBluetooth> bundleBluetoothOf(input::BluetoothLink link) {
    switch (link) {
    case input::BluetoothLink::Classic:
        return composer::BundleBluetooth{"hid", "classic"};
    case input::BluetoothLink::LowEnergy:
        return composer::BundleBluetooth{"ble", "le"};
    case input::BluetoothLink::None:
        return std::nullopt;
    }
    return std::nullopt;
}

std::string moonlightDeviceName(int deviceType) {
    switch (deviceType) {
    case models::kMoonlightDeviceXbox:
        return "xbox";
    case models::kMoonlightDevicePlayStation:
        return "playStation";
    case models::kMoonlightDeviceNintendo:
        return "nintendo";
    default:
        return "auto";
    }
}

struct LaneRow {
    diagnostics::OutputLane lane;
    reducer::FeedbackKind kind;
    composer::BundleLane composer::BundleOutput::* field;
};

constexpr std::array<LaneRow, 5> kLaneRows{{
    {diagnostics::OutputLane::Rumble, reducer::FeedbackKind::Rumble,
     &composer::BundleOutput::rumble},
    {diagnostics::OutputLane::Lightbar, reducer::FeedbackKind::Lightbar,
     &composer::BundleOutput::lightbar},
    {diagnostics::OutputLane::PlayerLeds, reducer::FeedbackKind::PlayerLeds,
     &composer::BundleOutput::playerLeds},
    {diagnostics::OutputLane::TriggerEffects, reducer::FeedbackKind::TriggerEffects,
     &composer::BundleOutput::triggerEffects},
    {diagnostics::OutputLane::MicLed, reducer::FeedbackKind::MicLed,
     &composer::BundleOutput::micLed},
}};

} // namespace

bool satelliteIsOlder(const net::WifiConnection& conn) {
    const auto& caps = conn.lastCapabilities();
    return caps.has_value() && diagnostics::isOlderSatellite(caps->serverVersion.toStdString());
}

std::optional<composer::BundleOutput>
buildBundleOutput(const models::ControllerSlot& slot, const SlotRouter* router,
                  const source::audio::SpeakerPlayoutEngine& speakerEngine) {
    if (router == nullptr) { return std::nullopt; }
    const reducer::SlotFeedbackInputs feedback = router->feedbackInputs(slot.id);
    composer::BundleOutput output;
    for (const LaneRow& row : kLaneRows) {
        const reducer::FeedbackTarget target = reducer::resolveFeedbackTarget(feedback, row.kind);
        const diagnostics::LaneSample sample = router->laneSample(slot.id, row.lane);
        output.*row.field =
            composer::BundleLane{std::string(diagnostics::feedbackTargetToken(target)), sample};
    }
    const audio::PadAudioRoute route = router->audioRouteForSlot(slot.id);
    const std::string slotId = slot.id.toStdString();
    if (route.speaker) {
        const bool playing = speakerEngine.playingFor(slotId, source::audio::PlayoutLane::Speaker);
        const bool refused =
            speakerEngine.playbackRefused(slotId, source::audio::PlayoutLane::Speaker,
                                          route.playbackDeviceName, route.playbackChannels);
        output.speaker = composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
    }
    if (route.haptics) {
        const bool playing = speakerEngine.playingFor(slotId, source::audio::PlayoutLane::Haptic);
        const bool refused =
            speakerEngine.playbackRefused(slotId, source::audio::PlayoutLane::Haptic,
                                          route.playbackDeviceName, route.playbackChannels);
        output.haptics = composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
    }
    return output;
}

composer::BundleController buildBundleController(
    const models::ControllerSlot& slot, const AttachedIdentityLookup& attachedIdentity,
    const DirectDeviceLookup& directDeviceFor, const DirectWriteLookup& lastDirectWrite,
    const source::PadTestOutcomeStore& padOutcomes, const input::GamepadInputProcessor& processor,
    const SlotRouter* router, const source::audio::SpeakerPlayoutEngine& speakerEngine,
    const input::SDLGamepadBridge* bridge) {
    composer::BundleController c;
    const auto identity = attachedIdentity(slot.id);
    if (identity.has_value() && identity->record.has_value()) {
        c.record = identity->record->id;
        c.verification =
            std::string(controllerdb::verificationToken(identity->record->verification));
        c.expectMismatch = identity->mismatches;
    }
    c.transport = slot.bluetooth ? "bluetooth" : "usb";
    c.path = slot.usbDirect ? "direct" : "sdl";
    c.hardware.vendorId = static_cast<std::uint16_t>(slot.vendorId);
    c.hardware.productId = static_cast<std::uint16_t>(slot.productId);
    const std::optional<source::usb::UsbDeviceInfo> device =
        slot.usbDirect ? directDeviceFor(slot.id) : std::nullopt;
    if (device.has_value()) {
        c.hardware.product = device->product;
        c.hardware.manufacturer = device->manufacturer;
        c.hardware.inputReportBytes = device->inputReportBytes;
        c.hardware.outputReportBytes = device->outputReportBytes;
        addDescriptorFacts(c.hardware, *device);
        c.lastWrite = lastDirectWrite(slot.id);
    } else {
        c.hardware.product = slot.name.toStdString();
    }
    c.outcomes = padOutcomes.outcomesFor(slot.id.toStdString());

    const std::string deviceId = slot.id.toStdString();
    composer::BundleInput padInput;
    padInput.frames = processor.inputCounters(deviceId).gamepadEvents;
    padInput.rateHz = slot.liveRates.gamepadHz;
    const auto seen = processor.inspect(deviceId);
    if (seen.wire.has_value()) { padInput.last = bundleInputStateOf(*seen.wire); }
    c.input = padInput;
    c.output = buildBundleOutput(slot, router, speakerEngine);

    if (slot.bluetooth && bridge != nullptr) {
        for (const auto& pad : bridge->devices()) {
            if (pad.id == slot.id) { c.bluetooth = bundleBluetoothOf(pad.bluetoothLink); }
        }
    }
    return c;
}

composer::BundleSession buildBundleSession(const net::WifiConnection& conn,
                                           const CachedCatalogLookup& cachedCatalog,
                                           const AttachedIdentityLookup& attachedIdentity) {
    const std::optional<models::CatalogDto> catalog = cachedCatalog(conn.id());
    const auto& caps = conn.lastCapabilities();
    composer::BundleSession session;
    for (const auto& report : conn.slotReports()) {
        composer::BundleSessionSlot slot;
        slot.index = report.controllerIndex;
        const auto identity = attachedIdentity(report.slotId);
        if (identity.has_value() && identity->record.has_value()) {
            slot.record = identity->record->id;
        }
        slot.requestedType = controllerTypeName(catalog, report.requestedType);
        if (report.appliedType.has_value()) {
            slot.appliedType = controllerTypeName(catalog, *report.appliedType);
        }
        if (caps.has_value()) { slot.backend = nonEmpty(caps->backendId); }
        slot.result = nonEmpty(report.applyResult);
        slot.touchpadMode = std::string(proto::touchpadModeName(report.touchpadMode));
        session.controllerSlots.push_back(std::move(slot));
    }
    const auto client = conn.client();
    if (client) {
        session.ack = bundleAckOf(*client);
        session.rtt = bundleRttOf(*client);
        session.wire = client->wireCounts();
    }
    return session;
}

composer::BundleHost
buildBundleSatellite(const composer::ConnectionRow& link, const net::WifiConnection* conn,
                     const CachedCatalogLookup& cachedCatalog,
                     const AttachedIdentityLookup& attachedIdentity,
                     const composer::DiagnosticsSessionCoordinator* diagnosticsSession) {
    const QString id = QString::fromStdString(link.id);
    const HostSessionFacts session =
        conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
    composer::BundleHost host;
    host.kind = "satellite";
    host.protocol = session.live ? session.settledProtocol : 0;
    host.link = hostCardRow(link, session).value(QStringLiteral("chip")).toString().toStdString();
    host.mic = session.audio.mic;
    host.speaker = session.audio.speaker;
    host.hapticAudio = session.audio.hapticAudio;
    if (conn != nullptr) {
        host.session = buildBundleSession(*conn, cachedCatalog, attachedIdentity);
        const auto& caps = conn->lastCapabilities();
        if (caps.has_value()) {
            host.capabilities = bundleCapabilitiesOf(*caps, cachedCatalog(id));
        }
    }
    if (conn != nullptr && satelliteIsOlder(*conn)) {
        host.snapshotError = diagnostics::SnapshotError::OlderSatellite;
        return host;
    }
    host.snapshotError = diagnostics::SnapshotError::Offline;
    if (diagnosticsSession != nullptr) {
        const auto& snaps = diagnosticsSession->hostSnapshots();
        const auto answered = snaps.find(link.id);
        if (answered != snaps.end()) {
            host.snapshotError = answered->second.error;
            host.hostSnapshot = answered->second.snapshot;
        }
    }
    return host;
}

composer::BundleHost buildBundleMoonlight(const net::MoonlightHostRow& row,
                                          const QString& serverAppVersion,
                                          const QList<models::MoonlightBinding>& bindings,
                                          const AttachedIdentityLookup& attachedIdentity) {
    composer::BundleHost host;
    host.kind = "moonlight";
    host.link = row.phaseToken.toStdString();
    host.grantsKnown = false;
    composer::BundleMoonlightInfo info;
    info.appVersion = nonEmpty(serverAppVersion);
    host.version = info.appVersion;
    host.moonlight = info;
    composer::BundleSession session;
    for (const auto& binding : bindings) {
        if (binding.hostId != row.id) { continue; }
        composer::BundleSessionSlot slot;
        const auto identity = attachedIdentity(binding.slotId);
        if (identity.has_value() && identity->record.has_value()) {
            slot.record = identity->record->id;
        }
        slot.requestedType = moonlightDeviceName(binding.controllerType);
        session.controllerSlots.push_back(std::move(slot));
    }
    host.session = std::move(session);
    return host;
}

std::string diagnosticsStringsLocale() {
    std::vector<std::string> languages;
    for (const QString& language : QLocale().uiLanguages()) {
        languages.push_back(language.toStdString());
    }
    return controllerdb::stringsLocaleFor(languages);
}

composer::BundleControllerDb
bundleControllerDbOf(const source::controllerdb::ControllerDbStatus& status) {
    composer::BundleControllerDb db;
    db.bundledVersion = status.bundledVersion;
    db.activeVersion = status.activeVersion;
    db.source = status.source == controllerdb::DbSource::Cache ? "cache" : "bundled";
    db.lastCheckAtMs = status.lastCheckAtMs;
    if (status.lastCheckResult.has_value()) {
        db.lastCheckResult = std::string(controllerdb::checkResultToken(*status.lastCheckResult));
    }
    return db;
}

std::string_view
diagnosticsCaptureStateToken(const std::optional<diagnostics::CaptureProgress>& progress) {
    if (!progress.has_value()) { return "idle"; }
    switch (*progress) {
    case diagnostics::CaptureProgress::Capturing:
        return "capturing";
    case diagnostics::CaptureProgress::Captured:
        return "captured";
    case diagnostics::CaptureProgress::Failed:
        return "failed";
    }
    return "idle";
}

QString writeDiagnosticsBundleFile(const composer::BundleFacts& facts) {
    const std::string bundle = composer::buildDiagnosticsBundle(facts);
    const QDateTime now = QDateTime::currentDateTime();
    const diagnostics::CivilTime local{now.date().year(), now.date().month(),  now.date().day(),
                                       now.time().hour(), now.time().minute(), now.time().second()};
    const QString name = QString::fromStdString(diagnostics::bundleFileName(local));
    return source::saveDiagnosticsFile(source::diagnosticsFolder(), name,
                                       QByteArray::fromStdString(bundle));
}

} // namespace dish::qml
