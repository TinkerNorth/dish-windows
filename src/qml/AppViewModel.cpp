// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModel.h"

#include "qml/HomeCards.h"

#include "AppModel.h"
#include "FeatureSettings.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/JoystickMapping.h"
#include "Input/SDLGamepadBridge.h"
#include "Network/MoonlightControlChannel.h"
#include "Network/MoonlightManager.h"
#include "Network/MoonlightSession.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "core/library/FallbackArt.h"
#include "core/library/GameLibraryFilter.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightBindingReattach.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/net/AutoProbe.h"
#include "core/reducer/HandheldMode.h"
#include "core/reducer/HostDeduplication.h"
#include "core/screen/StreamDiagnostics.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/net/WakeOnLanSender.h"
#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "Network/WifiConnectionManager.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/DiagnosticsRecorder.h"
#include "composer/StreamingSlotCount.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/HostSnapshot.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/diagnostics/PadLanes.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/ReportForm.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/diagnostics/UsbHost.h"
#include "core/input/HidTransport.h"
#include "core/model/Protocol.h"
#include "core/reducer/FeedbackRouting.h"
#include "core/reducer/SessionDiagnostics.h"
#include "core/catalog/BundledCatalog.h"
#include "core/input/InputReadout.h"
#include "core/input/Deadzones.h"
#include "core/net/DishDeepLink.h"
#include "core/reducer/CapabilitySolver.h"
#include "core/reducer/CardContextMenu.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/PickerVisibility.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/SlotOccupancy.h"
#include "core/reducer/SlotPathFields.h"
#include "core/screen/PlayLayout.h"
#include "core/screen/ScreenDecisions.h"
#include "source/screen/ScreenSessionCoordinator.h"
#include "source/usb/UsbGamepadManager.h"
#include "qml/AppSettingsMaps.h"
#include "qml/DiagnosticsMaps.h"
#include "qml/RenderTokens.h"
#include "repository/DeadzoneRepository.h"
#include "source/store/AudioEnabledStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/LightbarEnabledStore.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/store/SlotSwitches.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/ControllerTypeStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/TouchpadModeStore.h"
#include "source/system/DiagnosticsHandoff.h"
#include "source/system/PowerStatus.h"
#include "source/system/UsbHostProbe.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "SlotRouter.h"
#include "UI/AdaptiveLayout.h"
#include "UI/SlotLiveStats.h"
#include "UI/Theme.h"
#include "UI/licenses/LicenseManifest.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QLocale>
#include <QScreen>
#include <QSet>
#include <QStyleHints>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QWindow>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Pulls windows.h, so it stays last: no Win32 macro may reach the Qt headers.
#include "source/system/BluetoothRadioProbe.h"

#ifndef DISH_VERSION
#define DISH_VERSION "0.0.0"
#endif

namespace dish::qml {

namespace {

// reducer::UiLinkState is the Qt-free mirror of models::LinkState: same seven
// values in the same order, so the cast is the crossing.
reducer::UiLinkState toUiLinkState(models::LinkState s) {
    return static_cast<reducer::UiLinkState>(s);
}

// The tokens ConnectionListModel exposes, so a bind-chooser row and a
// Connections-page row cannot render differently.
QString dotColorToken(models::LinkState s) {
    switch (reducer::dotColorForState(toUiLinkState(s))) {
    case reducer::DotColor::Success:
        return QStringLiteral("success");
    case reducer::DotColor::Primary:
        return QStringLiteral("primary");
    case reducer::DotColor::Warning:
        return QStringLiteral("warning");
    case reducer::DotColor::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

QString glyphToken(models::LinkState s) {
    switch (reducer::glyphForConnection(reducer::ConnectionKind::Satellite, toUiLinkState(s))) {
    case reducer::ConnectionGlyph::SatelliteBase:
        return QStringLiteral("satelliteBase");
    case reducer::ConnectionGlyph::SatelliteConnected:
        return QStringLiteral("satelliteConnected");
    case reducer::ConnectionGlyph::SatelliteOff:
        return QStringLiteral("satelliteOff");
    }
    return {};
}

// ── Configure-controls token maps ────────────────────────────────────────────
// The strings match the JoystickRemap field names. An unknown one returns
// nullopt so the caller no-ops, letting a newer page name a target this build
// does not have.
std::optional<input::RemapTarget> remapTargetFromString(const QString& t) {
    using T = input::RemapTarget;
    static const std::map<QString, T> kMap{
        {QStringLiteral("a"), T::A},
        {QStringLiteral("b"), T::B},
        {QStringLiteral("x"), T::X},
        {QStringLiteral("y"), T::Y},
        {QStringLiteral("dpadUp"), T::DpadUp},
        {QStringLiteral("dpadDown"), T::DpadDown},
        {QStringLiteral("dpadLeft"), T::DpadLeft},
        {QStringLiteral("dpadRight"), T::DpadRight},
        {QStringLiteral("leftShoulder"), T::LeftShoulder},
        {QStringLiteral("rightShoulder"), T::RightShoulder},
        {QStringLiteral("back"), T::Back},
        {QStringLiteral("start"), T::Start},
        {QStringLiteral("leftThumb"), T::LeftThumb},
        {QStringLiteral("rightThumb"), T::RightThumb},
        {QStringLiteral("leftStickX"), T::LeftStickX},
        {QStringLiteral("leftStickY"), T::LeftStickY},
        {QStringLiteral("rightStickX"), T::RightStickX},
        {QStringLiteral("rightStickY"), T::RightStickY},
        {QStringLiteral("leftTrigger"), T::LeftTrigger},
        {QStringLiteral("rightTrigger"), T::RightTrigger},
    };
    const auto it = kMap.find(t);
    if (it == kMap.end()) { return std::nullopt; }
    return it->second;
}

// {kind:"axis"|"button", index:int}
QVariantMap triggerSourceToMap(const input::TriggerSource& src) {
    QVariantMap m;
    m[QStringLiteral("kind")] = src.kind == input::TriggerSourceKind::Button
                                    ? QStringLiteral("button")
                                    : QStringLiteral("axis");
    m[QStringLiteral("index")] = src.index;
    return m;
}

// ── Capability vocabulary → QML tokens ───────────────────────────────────────
// Lowercase tokens only: every user-facing word is composed in QML so the
// strings stay in the qsTr catalogues.

QString capFeatureToken(reducer::CapFeature f) {
    switch (f) {
    case reducer::CapFeature::Gamepad:
        return QStringLiteral("gamepad");
    case reducer::CapFeature::Triggers:
        return QStringLiteral("triggers");
    case reducer::CapFeature::Motion:
        return QStringLiteral("motion");
    case reducer::CapFeature::Touchpad:
        return QStringLiteral("touchpad");
    case reducer::CapFeature::Mouse:
        return QStringLiteral("mouse");
    case reducer::CapFeature::Rumble:
        return QStringLiteral("rumble");
    case reducer::CapFeature::TriggerRumble:
        return QStringLiteral("triggerRumble");
    case reducer::CapFeature::Lightbar:
        return QStringLiteral("lightbar");
    case reducer::CapFeature::TriggerEffects:
        return QStringLiteral("triggerEffects");
    case reducer::CapFeature::PlayerLeds:
        return QStringLiteral("playerLeds");
    case reducer::CapFeature::ExtendedButtons:
        return QStringLiteral("extendedButtons");
    case reducer::CapFeature::MicLed:
        return QStringLiteral("micLed");
    case reducer::CapFeature::Mic:
        return QStringLiteral("mic");
    case reducer::CapFeature::Speaker:
        return QStringLiteral("speaker");
    case reducer::CapFeature::HapticAudio:
        return QStringLiteral("hapticAudio");
    }
    return {};
}

QString capVerdictToken(reducer::CapVerdict v) {
    switch (v) {
    case reducer::CapVerdict::Available:
        return QStringLiteral("available");
    case reducer::CapVerdict::Unavailable:
        return QStringLiteral("unavailable");
    case reducer::CapVerdict::Pending:
        return QStringLiteral("pending");
    case reducer::CapVerdict::Off:
        return QStringLiteral("off");
    }
    return {};
}

QString capLayerToken(reducer::CapLayer l) {
    switch (l) {
    case reducer::CapLayer::Input:
        return QStringLiteral("input");
    case reducer::CapLayer::Link:
        return QStringLiteral("link");
    case reducer::CapLayer::Type:
        return QStringLiteral("type");
    case reducer::CapLayer::Host:
        return QStringLiteral("host");
    }
    return {};
}

QString applyStepToken(reducer::ApplyStepState s) {
    switch (s) {
    case reducer::ApplyStepState::Pending:
        return QStringLiteral("pending");
    case reducer::ApplyStepState::Active:
        return QStringLiteral("active");
    case reducer::ApplyStepState::Done:
        return QStringLiteral("done");
    case reducer::ApplyStepState::Failed:
        return QStringLiteral("failed");
    case reducer::ApplyStepState::Skipped:
        return QStringLiteral("skipped");
    }
    return {};
}

// PathClaimTimeout never reaches here: a claim that times out is a fallback
// (directFellBack), not a failure. The arm only keeps the switch total.
QString applyFailureToken(reducer::ApplyFailure f) {
    switch (f) {
    case reducer::ApplyFailure::SlotGone:
        return QStringLiteral("slotGone");
    case reducer::ApplyFailure::HostUnreachable:
    case reducer::ApplyFailure::PathClaimTimeout:
        return QStringLiteral("hostUnreachable");
    case reducer::ApplyFailure::BindRejected:
        return QStringLiteral("bindRejected");
    case reducer::ApplyFailure::HostFull:
        return QStringLiteral("hostFull");
    case reducer::ApplyFailure::BackendUnavailable:
        return QStringLiteral("backendUnavailable");
    case reducer::ApplyFailure::ReplugFailed:
        return QStringLiteral("replugFailed");
    case reducer::ApplyFailure::Cancelled:
        return QStringLiteral("cancelled");
    }
    return {};
}

// ── Updater vocabulary → QML tokens ──────────────────────────────────────────

QString updatePhaseToken(reducer::UpdatePhase phase) {
    switch (phase) {
    case reducer::UpdatePhase::Disabled:
        return QStringLiteral("disabled");
    case reducer::UpdatePhase::Idle:
        return QStringLiteral("idle");
    case reducer::UpdatePhase::Checking:
        return QStringLiteral("checking");
    case reducer::UpdatePhase::UpToDate:
        return QStringLiteral("upToDate");
    case reducer::UpdatePhase::Available:
        return QStringLiteral("available");
    case reducer::UpdatePhase::Downloading:
        return QStringLiteral("downloading");
    case reducer::UpdatePhase::Verifying:
        return QStringLiteral("verifying");
    case reducer::UpdatePhase::Ready:
        return QStringLiteral("ready");
    case reducer::UpdatePhase::Failed:
        return QStringLiteral("failed");
    }
    return {};
}

QString updateErrorTokenFor(reducer::UpdateError error) {
    switch (error) {
    case reducer::UpdateError::None:
        return {};
    case reducer::UpdateError::Offline:
        return QStringLiteral("offline");
    case reducer::UpdateError::Http:
        return QStringLiteral("http");
    case reducer::UpdateError::ManifestInvalid:
        return QStringLiteral("manifestInvalid");
    case reducer::UpdateError::Corrupt:
        return QStringLiteral("corrupt");
    case reducer::UpdateError::DiskFull:
        return QStringLiteral("diskFull");
    case reducer::UpdateError::Io:
        return QStringLiteral("io");
    case reducer::UpdateError::Stalled:
        return QStringLiteral("stalled");
    case reducer::UpdateError::ApplyFailed:
        return QStringLiteral("applyFailed");
    }
    return {};
}

QString updateNoticeToken(reducer::UpdateNotice notice) {
    switch (notice) {
    case reducer::UpdateNotice::Ready:
        return QStringLiteral("ready");
    case reducer::UpdateNotice::Available:
        return QStringLiteral("available");
    case reducer::UpdateNotice::Unsupported:
        return QStringLiteral("unsupported");
    case reducer::UpdateNotice::Updated:
        return QStringLiteral("updated");
    }
    return {};
}

// Where a portable copy is sent, and the fallback when a manifest carried no
// releaseNotesUrl (the field is advisory and may be dropped by validation).
constexpr const char* kReleasesPageUrl =
    "https://github.com/TinkerNorth/dish-windows/releases/latest";

// A raw-HID claim can hold the device for 20 s while Windows releases it; a REST
// round-trip that has not answered in 8 s means an unreachable host.
constexpr int kPathBudgetMs = 20'000;
constexpr int kBindBudgetMs = 8'000;
constexpr int kApplyTickMs = 250;

// The input inspector's poll: about thirty readings a second, the rate
// dish-android's inspector draws at.
constexpr int kInspectionPollMs = 33;
// "Capture this controller" asks the claim for what it kept this often, this many times.
constexpr int kCapturePollMs = 100;
constexpr int kCapturePolls = 20;

// The stick tests' clock. Monotonic, so a wall-clock step cannot end a capture.
std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QString moonlightHostLabel(dish::AppModel* model, const QString& hostId) {
    for (const auto& row : model->moonlight()->hostRows()) {
        if (row.id == hostId) { return row.name.isEmpty() ? row.ip : row.name; }
    }
    return hostId;
}

bool isMoonlightRowLive(const QString& sessionToken, const net::MoonlightHostRow& row) {
    return sessionToken == QLatin1String("live") || row.phaseToken == QLatin1String("streaming") ||
           row.phaseToken == QLatin1String("faltering");
}

QString normalizedMoonlightLinkState(bool isLive, const net::MoonlightHostRow& row) {
    if (isLive) { return QStringLiteral("connected"); }
    if (row.phaseToken == QLatin1String("launching")) { return QStringLiteral("connecting"); }
    return row.phaseToken;
}

// The pad facts a Moonlight arrival is declared from, read by the announcement
// and by the binding strip alike. An unknown slot has none.
struct MoonlightPadFacts {
    bool rumble = false;
    bool motion = false;
    bool touchpad = false;
    bool battery = false;
    bool lightbar = false;
};

MoonlightPadFacts moonlightPadFactsOf(const models::ControllerSlot* slot) {
    MoonlightPadFacts facts;
    if (slot == nullptr) { return facts; }
    facts.rumble = slot->capabilities.hasRumble;
    facts.motion = slot->capabilities.hasMotion;
    facts.touchpad = slot->capabilities.hasTouchpad;
    facts.lightbar = slot->capabilities.hasLightbar;
    // A pad reporting any level at all has a battery to report.
    facts.battery = slot->capabilities.batteryLevel != 0xFF;
    return facts;
}

// What a Moonlight binding's touchpad reads as: whether the pad's touches reach
// the host, from the host's pick, the pad, and the arrival the binding declares.
QString moonlightTouchpadRoutingOf(const models::ControllerSlot* slot, int devicePick,
                                   const std::optional<std::string>& hostPick) {
    const MoonlightPadFacts pad = moonlightPadFactsOf(slot);
    const auto arrival = moonlight::arrivalForBinding(devicePick, pad.rumble, pad.motion,
                                                      pad.touchpad, pad.battery, pad.lightbar);
    return touchpadChoiceForMoonlight(
        moonlight::touchReachesHost(hostPick, pad.touchpad, arrival.type));
}

// The support report's GET of one live session's snapshot; a link that could not be asked answers
// at once with nothing, so the collector is never left waiting for it.
void fetchSnapshotThrough(dish::AppModel* model, const QString& connectionKey, int timeoutMs,
                          const source::ConnectionSnapshotGateway::RawReply& reply) {
    const bool asked = model->wifi()->fetchConnectionDiagnostics(connectionKey, timeoutMs, reply);
    if (!asked) { reply(0, false, QByteArray()); }
}

} // namespace

AppViewModel::AppViewModel(dish::AppModel* model, QObject* parent)
    : QObject(parent), model_(model), slotModel_(this), connectionModel_(this), gamesModel_(this),
      launchersModel_(this) {
    gamesModel_.setGamesOnly(true);
    launchersModel_.setLaunchersOnly(true);
    QObject::connect(model_, &dish::AppModel::stateChanged, this, &AppViewModel::onStateChanged);
    QObject::connect(model_, &dish::AppModel::slotRatesChanged, this,
                     &AppViewModel::onSlotRatesChanged);
    QObject::connect(model_, &dish::AppModel::errorMessage, this, &AppViewModel::errorMessage);
    QObject::connect(model_->connections(), &composer::ConnectionCoordinator::connectionsChanged,
                     this, &AppViewModel::onConnectionsChanged);
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setSmtcTitle(tr("PC sound"));
        screen->setSettingsResolver([this](const QString& pcId, const QString& appId,
                                           const dish::screen::DisplayProbeInfo& display) {
            liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
            const auto resolved = resolveStreamSettingsFor(pcId, appId, display, false);
            activeLiveResolved_ = resolved;
            hasActiveLiveResolved_ = true;
            if (resolved.sessionMode == "desktop" || resolved.sessionMode == "game") {
                setSessionInputMode(QString::fromStdString(resolved.sessionMode));
            }
            return resolved;
        });
        QObject::connect(&connectionModel_, &ConnectionListModel::nonLatencyChanged, this,
                         &AppViewModel::screenStateChanged);
        QObject::connect(screen, &source::screen::ScreenSessionCoordinator::changed, this, [this] {
            if (!activeLibraryPcId_.isEmpty()) {
                syncLibraryModelsFor(activeLibraryPcId_, /*liveStateOnly=*/true);
            }
            emit screenStateChanged();
        });
        QObject::connect(screen, &source::screen::ScreenSessionCoordinator::statsChanged, this,
                         &AppViewModel::screenStatsChanged);
        QObject::connect(screen,
                         &source::screen::ScreenSessionCoordinator::raisePlayWindowRequested, this,
                         &AppViewModel::raisePlayWindowRequested);
        QObject::connect(
            screen, &source::screen::ScreenSessionCoordinator::autoBindCompleted, this,
            [this](const QString&, const QString& pcLabel, const QStringList& slotIds,
                   const QStringList& slotNames, bool pictureOpensHere) {
                if (!dish::screen::shouldShowAutoBindToast(
                        pictureOpensHere, static_cast<std::size_t>(slotIds.size()))) {
                    return;
                }
                const QString msg =
                    slotIds.size() == 1
                        ? tr("%1 bound to %2").arg(slotNames.first(), pcLabel)
                        : tr("%n controllers bound to %1", "", static_cast<int>(slotIds.size()))
                              .arg(pcLabel);
                postActionToast(msg, QStringLiteral("success"), tr("Undo"), [this, slotIds] {
                    for (const QString& id : slotIds) { unbindSlot(id); }
                });
            });
        QObject::connect(screen, &source::screen::ScreenSessionCoordinator::soundEndingNotice, this,
                         [this](const QString&, const QString&, int noticeKind) {
                             const auto notice =
                                 static_cast<dish::screen::SoundEndingNotice>(noticeKind);
                             QString msg;
                             QString severity = QStringLiteral("warning");
                             switch (notice) {
                             case dish::screen::SoundEndingNotice::AnotherDeviceTookSound:
                                 msg = tr("Another device took the sound");
                                 break;
                             case dish::screen::SoundEndingNotice::CouldNotPlaySound:
                                 msg = tr("Couldn't play the sound");
                                 severity = QStringLiteral("error");
                                 break;
                             case dish::screen::SoundEndingNotice::SoundConnectionLost:
                                 msg = tr("Sound connection lost");
                                 break;
                             case dish::screen::SoundEndingNotice::SoundStopped:
                                 msg = tr("Sound stopped");
                                 break;
                             case dish::screen::SoundEndingNotice::None:
                                 return;
                             }
                             postActionToast(msg, severity, QString(), {});
                         });
    }
    QObject::connect(model_, &dish::AppModel::rawJoystickInput, this,
                     &AppViewModel::onRawJoystickInput);

    QObject::connect(model_->wifi(), &net::WifiConnectionManager::discoveredChanged, this,
                     [this] { emit discoveredChanged(); });
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::scanningChanged, this,
                     [this] { emit scanningChanged(); });
    QObject::connect(model_, &dish::AppModel::discoveryActiveChanged, this, [this] {
        emit discoveryActiveChanged();
        const ConnectionTally tally = tallyConnections(model_->state().connections);
        const QString nextSummary = summaryTextFor(tally);
        if (nextSummary != summaryText_) {
            summaryText_ = nextSummary;
            emit stateChanged();
        }
    });
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::reversePairingChanged, this,
                     [this] { emit reversePairingChanged(); });
    QObject::connect(model_, &dish::AppModel::catalogStateChanged, this,
                     [this] { emit emulateStateChanged(); });

    // Moonlight (GameStream) subsystem: relay its host-list, scan, and pairing edges
    // to our own Qt NOTIFYs so QML views never reset host models on scan ticks.
    QObject::connect(model_->moonlight(), &net::MoonlightManager::hostsChanged, this, [this] {
        const int prevBound = boundSlotCount_;
        const int prevUnbound = unboundControllerCount_;
        publishSlotCounts(model_->state());
        emit moonlightHostsChanged();
        if (boundSlotCount_ != prevBound || unboundControllerCount_ != prevUnbound) {
            emit stateChanged();
        }
    });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::routesChanged, this, [this] {
        publishSlotCounts(model_->state());
        emit moonlightHostsChanged();
        emit stateChanged();
    });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::scanningChanged, this,
                     [this] { emit moonlightScanningChanged(); });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::pairingFinished, this,
                     [this](const QString& id, bool ok) { emit moonlightPairingFinished(id, ok); });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::appListReady, this,
                     [this](const QString& id, const QStringList& ids, const QStringList& titles) {
                         lastMoonlightAppsHostId_ = id;
                         QList<net::MoonlightApp> apps = model_->moonlight()->cachedAppsForHost(id);
                         if (apps.isEmpty()) {
                             apps.reserve(ids.size());
                             for (int i = 0; i < ids.size() && i < titles.size(); ++i) {
                                 apps.append(net::MoonlightApp{ids.at(i), titles.at(i), false});
                             }
                         }
                         moonlightAppsByHost_.insert(id, std::move(apps));
                         emit moonlightAppsChanged(id);
                         emit appLibraryChanged(id);
                         emit screenStateChanged();
                     });
    QObject::connect(
        model_->moonlight(), &net::MoonlightManager::sessionPhaseChanged, this,
        [this](const QString& id) {
            if (moonlightPlayOpen_ && id == moonlightPlayHostId_) {
                const auto phase = model_->moonlight()->sessionPhase(id);
                if (phase.has_value() && *phase == moonlight::SessionPhase::Streaming) {
                    moonlightSwitchingSettings_ = false;
                } else if (!phase.has_value() || *phase == moonlight::SessionPhase::Closed ||
                           *phase == moonlight::SessionPhase::Failed ||
                           *phase == moonlight::SessionPhase::Idle) {
                    moonlightPlayOpen_ = false;
                    moonlightSwitchingSettings_ = false;
                    moonlightPlayHostId_.clear();
                    liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
                    hasActiveLiveResolved_ = false;
                    reconcileGamepadUiPoll();
                }
                emit screenStateChanged();
            }
        });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::mediaSinkChanged, this, [this] {
        if (moonlightPlayOpen_) { emit screenStateChanged(); }
    });

    // The settings stores republish through StateSource Observables, not Qt
    // signals, so subscribe to turn a republish into our Qt NOTIFY.
    // emitCurrent=false: the getters read the initial values lazily.
    themeSub_ = model_->themeStore()->state().subscribe(
        [this](const source::ThemeMode&) { emit themeModeChanged(); }, false);
    crashSub_ = model_->crashStore()->state().subscribe(
        [this](bool) { emit crashReportingChanged(); }, false);
    backgroundSub_ = model_->backgroundStore()->state().subscribe(
        [this](const source::BackgroundPreferences&) { emit runInBackgroundChanged(); }, false);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::showWindowRequested,
                     this, &AppViewModel::showWindowRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::openDiagnosticsRequested, this,
                     &AppViewModel::openDiagnosticsRequested);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::openSettingsRequested,
                     this, &AppViewModel::openSettingsRequested);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::quitRequested, this,
                     &AppViewModel::quitRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::trayAvailabilityChanged, this,
                     [this](bool) { emit trayAvailableChanged(); });
    refreshStartWithWindows();
    onboardingSub_ = model_->onboardingStore()->state().subscribe(
        [this](const source::OnboardingState&) {
            const bool needed = !model_->onboardingStore()->welcomeCompleted();
            if (needed != onboardingNeeded_) {
                onboardingNeeded_ = needed;
                emit onboardingNeededChanged();
            }
        },
        false);
    onboardingNeeded_ = !model_->onboardingStore()->welcomeCompleted();

    // The updater publishes ONE slice; every update property reads this cache,
    // so the whole surface can never disagree with itself mid-frame.
    // emitCurrent=true: the initial phase already carries a quarantined
    // ApplyFailed when there is one.
    updateSub_ = model_->updates()->status().subscribe(
        [this](const reducer::UpdateStatus& status) {
            const bool prefsMoved = status.checksEnabled != update_.checksEnabled ||
                                    status.autoDownload != update_.autoDownload;
            update_ = status;
            emit updateChanged();
            if (prefsMoved) { emit updatePrefsChanged(); }
        },
        true);
    updatePrefsSub_ = model_->updatePreferenceStore()->state().subscribe(
        [this](const source::UpdatePreferences&) { emit updatePrefsChanged(); }, false);
    QObject::connect(model_->sleepCoordinator(), &composer::SleepCoordinator::pausedWhileLidClosed,
                     this, &AppViewModel::pausedWhileLidClosed);
    QObject::connect(model_->updates(), &update::UpdateCoordinator::notice, this,
                     [this](reducer::UpdateNotice notice, const QString& version) {
                         emit updateNotice(updateNoticeToken(notice), version);
                     });

    // The composer's derived intent, so the pill cannot claim a reach the
    // preferences no longer ask for.
    keepAwakeSub_ = model_->wakeState().subscribe(
        [this](const composer::WakeState& wake) {
            if (const QString token = keepAwakeReachToken(wake.reach); token != keepAwakeReach_) {
                keepAwakeReach_ = token;
                emit stateChanged();
            }
        },
        true);

    keepAwakePrefsSub_ = model_->keepAwakeStore()->state().subscribe(
        [this](const reducer::KeepAwakePreferences&) { emit keepAwakePrefsChanged(); }, false);

    QObject::connect(model_->featureSettings(), &FeatureSettings::changed, this, [this] {
        emit lightbarChanged();
        emit forwardedFeaturesChanged();
    });
    lightbarSwitchSub_ = model_->lightbarEnabledStore()->state().subscribe(
        [this](const source::LightbarEnabledMap&) {
            emit lightbarChanged();
            emit forwardedFeaturesChanged();
        },
        false);
    if (!uiPrefs_.deviceName().isEmpty()) { model_->wifi()->setDeviceName(uiPrefs_.deviceName()); }

    gamepadNav_.setLayoutPreference(uiPrefs_.layoutPreference());
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::handheldModeChanged, this,
                     [this] {
                         reconcileGamepadUiPoll();
                         emit handheldModeChanged();
                     });
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::layoutPreferenceChanged, this,
                     &AppViewModel::layoutPreferenceChanged);
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::modeToggleChordPressed, this,
                     &AppViewModel::toggleSessionInputMode);
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::guideChordPressed, this,
                     [this] { sendSpecialKey(QStringLiteral("guide")); });
    moonlightStatsTimer_ = new QTimer(this);
    moonlightStatsTimer_->setInterval(500); // 2 Hz isolated telemetry tick for Moonlight
    QObject::connect(moonlightStatsTimer_, &QTimer::timeout, this,
                     &AppViewModel::onMoonlightStatsTick);
    gamepadUiPollTimer_ = new QTimer(this);
    gamepadUiPollTimer_->setInterval(16); // ~60 Hz GUI-thread Seqlock poll (zero hot-path locks)
    QObject::connect(gamepadUiPollTimer_, &QTimer::timeout, this,
                     &AppViewModel::onGamepadUiPollTick);
    QObject::connect(this, &AppViewModel::stateChanged, this,
                     &AppViewModel::reconcileGamepadUiPoll);
    QObject::connect(this, &AppViewModel::screenStateChanged, this,
                     &AppViewModel::reconcileGamepadUiPoll);
    refreshHandheldDetection();
    reconcileGamepadUiPoll();

    // WifiConnection::idFor(server) is already the stable id the sheet knows, so
    // the rejected-PIN forward is verbatim.
    QObject::connect(model_, &dish::AppModel::pairingFailed, this,
                     [this](const QString& connectionId, const QString& reason) {
                         emit pairingFailed(connectionId, reason);
                     });

    // Only System follows the OS scheme; an explicit Light/Dark pick ignores it.
    if (auto* hints = QGuiApplication::styleHints()) {
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (model_->themeStore()->mode() != source::ThemeMode::System) { return; }
            ui::setActiveAppearance(ui::detectSystemAppearance());
            if (themeAppliedSink_) {
                themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark);
            }
            emit themeModeChanged();
        });
    }

    // ── Apply budgets ────────────────────────────────────────────────────────
    applyPathTimer_ = new QTimer(this);
    applyPathTimer_->setSingleShot(true);
    applyPathTimer_->setInterval(kPathBudgetMs);
    QObject::connect(applyPathTimer_, &QTimer::timeout, this,
                     [this] { dispatchApply(reducer::apply_event::PathTimedOut{}); });
    applyBindTimer_ = new QTimer(this);
    applyBindTimer_->setSingleShot(true);
    applyBindTimer_->setInterval(kBindBudgetMs);
    QObject::connect(applyBindTimer_, &QTimer::timeout, this,
                     [this] { dispatchApply(reducer::apply_event::BindTimedOut{}); });
    applyTickTimer_ = new QTimer(this);
    applyTickTimer_->setInterval(kApplyTickMs);
    QObject::connect(applyTickTimer_, &QTimer::timeout, this, &AppViewModel::onApplyTick);

    bluetoothProbeWatcher_ = new QFutureWatcher<std::pair<bool, bool>>(this);
    QObject::connect(bluetoothProbeWatcher_, &QFutureWatcherBase::finished, this,
                     &AppViewModel::onBluetoothProbeFinished);
    refreshBluetoothState();

    telemetryTimer_ = new QTimer(this);
    telemetryTimer_->setInterval(1'000);
    QObject::connect(telemetryTimer_, &QTimer::timeout, this, &AppViewModel::onTelemetryTick);

    // The recorder writes on the main thread, so the relay needs no hop.
    diagnosticsLogSub_ = model_->diagnosticsLog().subscribe(
        [this](const std::vector<reducer::DiagnosticsEvent>&) { emit diagnosticsLogChanged(); },
        false);
    controllerDbSub_ = model_->controllerDbStatus().subscribe(
        [this](const source::controllerdb::ControllerDbStatus&) { emit controllerDbChanged(); },
        false);
    controllerDbPrefsSub_ = model_->controllerDbPrefs()->state().subscribe(
        [this](const source::ControllerDbPreferences&) { emit controllerDbChanged(); }, false);
    outcomesSub_ = model_->padOutcomes()->state().subscribe(
        [this](const source::PadTestOutcomeMap&) { emit testOutcomesChanged(); }, false);
    QObject::connect(model_->bench(), &composer::FeedbackBenchCoordinator::benchChanged, this,
                     &AppViewModel::benchChanged);
    QObject::connect(model_->diagnosticsHandoff(), &source::DiagnosticsHandoff::handedOff, this,
                     &AppViewModel::diagnosticsMailHandedOff);
    snapshotGateway_ = std::make_unique<source::ConnectionSnapshotGateway>(
        [model = model_](const QString& key, int timeoutMs,
                         const source::ConnectionSnapshotGateway::RawReply& reply) {
            fetchSnapshotThrough(model, key, timeoutMs, reply);
        });
    snapshotCollector_ = std::make_unique<composer::HostSnapshotCollector>(*snapshotGateway_);
    // Idle until a page arms an inspection.
    inspectionTimer_ = new QTimer(this);
    inspectionTimer_->setInterval(kInspectionPollMs);
    QObject::connect(inspectionTimer_, &QTimer::timeout, this, &AppViewModel::onInspectionTick);
    // Idle until the report page asks for a capture.
    captureTimer_ = new QTimer(this);
    captureTimer_->setInterval(kCapturePollMs);
    QObject::connect(captureTimer_, &QTimer::timeout, this, &AppViewModel::onCaptureTick);

    cachedDisplayProbe_ = source::screen::probeTargetDisplay(nullptr);
    onStateChanged();
    onConnectionsChanged();
}

AppViewModel::~AppViewModel() {
    if (bluetoothProbeWatcher_ != nullptr) {
        QObject::disconnect(bluetoothProbeWatcher_, nullptr, this, nullptr);
        if (bluetoothProbeWatcher_->isRunning()) { bluetoothProbeWatcher_->waitForFinished(); }
    }
    if (!inspectedSlotId_.isEmpty()) { model_->setInputInspectionActive(false); }
}

// What the header strip reads off the connection list: how many are live, how many exist, and the
// name of the first live one, which is the label a single connection is shown by.
AppViewModel::ConnectionTally
AppViewModel::tallyConnections(const QList<models::ConnectionSummary>& conns) {
    ConnectionTally tally;
    for (const auto& c : conns) {
        if (c.live != models::LinkState::Connected) { continue; }
        ++tally.live;
        if (tally.firstLabel.isEmpty()) { tally.firstLabel = c.label; }
    }
    tally.total = static_cast<int>(conns.size());
    return tally;
}

// One live connection is shown by its own name rather than a count, because the count would say
// less than the label does.
QString AppViewModel::statusTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) { return tr("No connections yet"); }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    if (tally.live == 1) { return tally.firstLabel; }
    return tr("%n online", "", tally.live);
}

// The plural rides the TOTAL, matching Android's status_connected_of: "1 of 1 online" reads
// singular, "2 of 5 online" plural.
QString AppViewModel::summaryTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) {
        return model_->isDiscoveryActive() ? tr("Looking for PCs on your network…")
                                           : tr("Add a connection");
    }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    return tr("%1 of %n online", "", tally.total).arg(tally.live);
}

namespace {

// Over the slots that can carry a binding: a receiver's card is never the pad to set up.
QString defaultPadSlotIdFor(const QList<models::ControllerSlot>& slotList) {
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (!s.bindable) { continue; }
        candidates.push_back(&s);
        hostBuiltIn.push_back(s.hostBuiltIn);
    }
    const int index = reducer::defaultPadIndex(hostBuiltIn);
    return index < 0 ? QString() : candidates[static_cast<std::size_t>(index)]->id;
}

} // namespace

void AppViewModel::publishSlotCounts(const MainUiState& st) {
    slotCount_ = static_cast<int>(st.slotList.size());
    defaultPadSlotId_ = defaultPadSlotIdFor(st.slotList);
    int bound = 0;
    int unboundReady = 0;
    for (const auto& s : st.slotList) {
        const bool isBound =
            s.boundConnectionId.has_value() || !model_->moonlight()->boundHostFor(s.id).isEmpty();
        if (isBound) {
            ++bound;
        } else if (s.bindable && !s.waitingForController) {
            ++unboundReady;
        }
    }
    boundSlotCount_ = bound;
    unboundControllerCount_ = unboundReady;
    streamingSlotCount_ = composer::streamingSlotCount(st.slotList);
}

void AppViewModel::publishPairingTarget(const MainUiState& st) {
    pairingActive_ = st.pairingTarget.has_value();
    pairingServerName_ = pairingActive_ ? st.pairingTarget->name : QString();
    pairingServerId_ = pairingActive_ ? st.pairingTarget->id() : QString();
}

void AppViewModel::onStateChanged() {
    const auto& st = model_->state();
    syncKnownSlotIdentities();

    const ConnectionTally tally = tallyConnections(st.connections);
    onlineCount_ = tally.live;
    connectionCount_ = tally.total;
    firstOnlineName_ = tally.firstLabel;
    statusText_ = statusTextFor(tally);
    summaryText_ = summaryTextFor(tally);
    busy_ = st.busy;

    publishSlotCounts(st);
    publishPairingTarget(st);
    slotModel_.setState(st.slotList);

    // Best-effort: the sheet reads a rising online count as "a pair just landed".
    if (tally.live > lastOnlineCount_) { emit pairingSucceeded(); }
    lastOnlineCount_ = tally.live;

    // A device attach or detach also moves the slot list, so check whether
    // deadzone rows actually changed before notifying DeadzoneSettingsPage.
    emitDeadzonesIfChanged();

    // And a pad that has just appeared may already carry a standing Moonlight binding, which is
    // what starts its session.
    reattachMoonlightBindings();
    refreshHandheldDetection();

    emit stateChanged();
}

void AppViewModel::onSlotRatesChanged() {
    // 1 Hz live-rate patch only: updates SlotListModel roles in-place with zero
    // coarse stateChanged() or deadzonesChanged() fan-out.
    slotModel_.setState(model_->state().slotList);
    emit slotRatesChanged();
}

void AppViewModel::emitDeadzonesIfChanged() {
    const QVariantList next = deadzoneDevices();
    if (next == lastDeadzoneDevices_) { return; }
    lastDeadzoneDevices_ = next;
    emit deadzonesChanged();
}

void AppViewModel::onConnectionsChanged() {
    const auto rows = model_->connections()->connections().value();
    connectionModel_.setRows(rows);
    // The slot model's bound-satellite join reads the same derived rows.
    slotModel_.setConnectionRows(rows);

    // Keyed on the id SET of persisted/remembered rows rather than transient
    // mid-pair connections, so unpaired PCs stay in Found on network until
    // pairing persists a key, and per-second latency ticks never churn FOUND.
    QSet<QString> ids;
    ids.reserve(static_cast<qsizetype>(rows.size()));
    for (const auto& row : rows) {
        const QString id = QString::fromStdString(row.id);
        if (model_->wifi()->hasPersistedPairing(id)) { ids.insert(id); }
    }
    if (ids != connectionRowIds_) {
        connectionRowIds_ = std::move(ids);
        emit discoveredChanged();
    }
}

void AppViewModel::onTelemetryTick() {
    const auto snap = model_->processor()->drainTelemetry();
    if (snap.events == eventsPerSec_ && snap.sends == sendsPerSec_ &&
        snap.totalSent == totalSent_) {
        return;
    }
    eventsPerSec_ = snap.events;
    sendsPerSec_ = snap.sends;
    totalSent_ = snap.totalSent;
    emit telemetryChanged();
}

// Derived on read so no second cache can drift from discoveredServers().
int AppViewModel::foundCount() const { return static_cast<int>(discoveredServers().size()); }

bool AppViewModel::railCollapsed() const { return uiPrefs_.railCollapsed(); }

void AppViewModel::setRailCollapsed(bool collapsed) {
    if (uiPrefs_.railCollapsed() == collapsed) { return; }
    uiPrefs_.setRailCollapsed(collapsed);
    emit railCollapsedChanged();
}

double AppViewModel::uiScale() const { return uiPrefs_.uiScale(); }

void AppViewModel::setUiScale(double scale) {
    const double before = uiPrefs_.uiScale();
    uiPrefs_.setUiScale(scale);
    if (std::abs(uiPrefs_.uiScale() - before) >= 0.001) { emit uiScaleChanged(); }
}

QString AppViewModel::deviceName() const {
    const QString stored = uiPrefs_.deviceName();
    return stored.isEmpty() ? model_->wifi()->deviceName() : stored;
}

void AppViewModel::setDeviceName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed == deviceName()) { return; }
    uiPrefs_.setDeviceName(trimmed);
    if (!trimmed.isEmpty()) { model_->wifi()->setDeviceName(trimmed); }
    emit deviceNameChanged();
}

bool AppViewModel::lightbarFollowGame() const {
    return model_->featureSettings()->lightbarMode() == LightbarMode::FollowGame;
}

void AppViewModel::setLightbarFollowGame(bool followGame) {
    model_->featureSettings()->setLightbarMode(followGame ? LightbarMode::FollowGame
                                                          : LightbarMode::Off);
    emit lightbarChanged();
    emit forwardedFeaturesChanged();
}

bool AppViewModel::motionForwardingEnabled() const {
    return model_->featureSettings()->motionForwardingEnabled();
}

void AppViewModel::setMotionForwardingEnabled(bool enabled) {
    model_->featureSettings()->setMotionForwardingEnabled(enabled);
}

bool AppViewModel::rumbleForwardingEnabled() const {
    return model_->featureSettings()->rumbleForwardingEnabled();
}

void AppViewModel::setRumbleForwardingEnabled(bool enabled) {
    model_->featureSettings()->setRumbleForwardingEnabled(enabled);
}

bool AppViewModel::touchpadForwardingEnabled() const {
    return model_->featureSettings()->touchpadForwardingEnabled();
}

void AppViewModel::setTouchpadForwardingEnabled(bool enabled) {
    model_->featureSettings()->setTouchpadForwardingEnabled(enabled);
}

void AppViewModel::bindSlot(const QString& slotId, const QString& connectionId) {
    model_->hub()->bind(slotId, connectionId);
}

void AppViewModel::unbindSlot(const QString& slotId) {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    // The two paths keep separate routing tables and each one ignores a slot it
    // does not hold, so unbinding is asked of both rather than guessed at.
    if (!model_->moonlight()->boundHostFor(target).isEmpty()) {
        model_->moonlight()->unbindSlot(target);
    }
    // The intent goes with the routing: an unbound pad has no standing binding.
    model_->moonlight()->forgetBinding(target);
    model_->hub()->unbind(target);
    if (target != slotId) {
        model_->moonlight()->forgetBinding(slotId);
        model_->hub()->unbind(slotId);
    }
}

namespace {
int computeSdlUnitKey(dish::AppModel* model, const QString& slotId, int vendorId, int productId) {
    if (vendorId == 0 && productId == 0) { return 0; }
    int index = 0;
    for (const auto& d : model->bridge()->devices()) {
        if (d.bluetooth || d.vendorId != vendorId || d.productId != productId) { continue; }
        if (d.id == slotId) { return index; }
        ++index;
    }
    return -1;
}

// A synthetic slot's id packs its pad's model, so it parses; a receiver slot's
// pick is its model's, shared by the receiver's other slots. An SDL slot's id
// ("sdl:<iid>") does not parse, and falls back to the bridge device list.
// nullopt means neither yields an identity.
std::optional<std::pair<int, int>> resolveSlotVidPid(dish::AppModel* model, const QString& slotId) {
    if (const auto pad = reducer::parseDirectSlotId(slotId.toStdString())) {
        return std::make_pair(pad->vendorId, pad->productId);
    }
    for (const auto& d : model->bridge()->devices()) {
        if (d.id == slotId) {
            if (d.vendorId == 0 || d.productId == 0) { return std::nullopt; }
            return std::make_pair(d.vendorId, d.productId);
        }
    }
    return std::nullopt;
}
} // namespace

std::vector<reducer::SlotIdentityEntry> AppViewModel::buildSlotIdentities() const {
    const auto& st = model_->state();
    std::vector<reducer::SlotIdentityEntry> out;
    out.reserve(static_cast<std::size_t>(st.slotList.size()));
    std::map<std::pair<int, int>, int> fallbackUnitCount;
    for (const auto& s : st.slotList) {
        reducer::SlotIdentityEntry e;
        e.id = s.id.toStdString();
        e.vendorId = s.vendorId;
        e.productId = s.productId;
        e.usbDirect = s.usbDirect;
        e.bluetooth = s.bluetooth;
        e.bindable = s.bindable;
        if (s.boundConnectionId.has_value()) {
            e.boundConnectionId = s.boundConnectionId->toStdString();
        } else {
            const QString moonHost = model_->moonlight()->boundHostFor(s.id);
            if (!moonHost.isEmpty()) { e.boundConnectionId = moonHost.toStdString(); }
        }
        if (s.usbDirect) {
            if (const auto parsed = reducer::parseDirectSlotId(e.id)) { e.unitKey = parsed->unit; }
        } else if (!s.bluetooth && s.vendorId != 0 && s.productId != 0) {
            const int bridgeUnit = computeSdlUnitKey(model_, s.id, s.vendorId, s.productId);
            auto& seq = fallbackUnitCount[{s.vendorId, s.productId}];
            e.unitKey = bridgeUnit >= 0 ? bridgeUnit : seq;
            ++seq;
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::optional<reducer::SlotIdentityEntry>
AppViewModel::resolveKnownSlotTarget(const QString& slotId) const {
    const std::string key = slotId.toStdString();
    if (const auto it = lastKnownSlotIdentities_.find(key); it != lastKnownSlotIdentities_.end()) {
        return it->second;
    }
    for (const auto& d : model_->bridge()->devices()) {
        if (d.id != slotId) { continue; }
        if (d.vendorId == 0 && d.productId == 0) { return std::nullopt; }
        reducer::SlotIdentityEntry e;
        e.id = key;
        e.vendorId = d.vendorId;
        e.productId = d.productId;
        e.usbDirect = false;
        e.bluetooth = d.bluetooth;
        e.bindable = true;
        if (!d.bluetooth) {
            const int u = computeSdlUnitKey(model_, slotId, d.vendorId, d.productId);
            if (u >= 0) { e.unitKey = u; }
        }
        return e;
    }
    return std::nullopt;
}

QString AppViewModel::resolveLiveSlotIdInternal(const QString& slotId, bool requireBindable,
                                                bool preferDirectTwin) const {
    if (slotId.isEmpty()) { return {}; }
    const auto live = buildSlotIdentities();
    const std::string requested = slotId.toStdString();
    if (const auto rIt = retiredTwinRedirect_.find(requested); rIt != retiredTwinRedirect_.end()) {
        for (const auto& s : live) {
            if (s.id == rIt->second) {
                if (requireBindable && !s.bindable) { return {}; }
                return QString::fromStdString(s.id);
            }
        }
    }
    const auto known = resolveKnownSlotTarget(slotId);
    const std::string resolved =
        reducer::resolveLiveSlotId(requested, live, known, requireBindable, preferDirectTwin);
    return QString::fromStdString(resolved);
}

QString AppViewModel::resolveLiveSlotId(const QString& slotId) const {
    return resolveLiveSlotIdInternal(slotId, /*requireBindable=*/false, /*preferDirectTwin=*/false);
}

void AppViewModel::syncKnownSlotIdentities() {
    auto live = buildSlotIdentities();
    std::set<std::string> liveIds;
    for (const auto& e : live) { liveIds.insert(e.id); }

    const std::set<std::string> prevSet(prevLiveSlotIds_.begin(), prevLiveSlotIds_.end());
    std::vector<reducer::SlotIdentityEntry> liveWithPrior = live;
    for (auto& e : liveWithPrior) { e.existedPriorTick = (prevSet.count(e.id) != 0); }

    const source::SlotSwitchStores switchStores{
        *model_->motionEnabledStore(), *model_->rumbleEnabledStore(),
        *model_->lightbarEnabledStore(), *model_->micEnabledStore(),
        *model_->speakerEnabledStore()};

    for (const auto& prevId : prevLiveSlotIds_) {
        if (liveIds.count(prevId) != 0) { continue; }
        const auto it = lastKnownSlotIdentities_.find(prevId);
        if (it == lastKnownSlotIdentities_.end()) { continue; }
        const std::string nextId = reducer::resolveLiveSlotId(prevId, liveWithPrior, it->second);
        if (nextId.empty()) {
            lastKnownSlotIdentities_.erase(it);
            for (auto rIt = retiredTwinRedirect_.begin(); rIt != retiredTwinRedirect_.end();) {
                if (rIt->first == prevId || rIt->second == prevId) {
                    rIt = retiredTwinRedirect_.erase(rIt);
                } else {
                    ++rIt;
                }
            }
            continue;
        }
        retiredTwinRedirect_[prevId] = nextId;
        for (auto& kv : retiredTwinRedirect_) {
            if (kv.second == prevId) { kv.second = nextId; }
        }
        if (nextId != prevId && it->second.boundConnectionId.empty()) {
            source::carrySlotSwitches(switchStores, prevId, nextId);
        }
        if (nextId != prevId) {
            for (const auto& conn : model_->state().connections) {
                const std::string cid = conn.id.toStdString();
                if (const auto saved = model_->typeStore()->typeFor(cid, prevId)) {
                    model_->typeStore()->setType(cid, nextId, *saved);
                }
            }
        }
    }

    prevLiveSlotIds_.clear();
    prevLiveSlotIds_.reserve(live.size());
    for (const auto& e : live) {
        prevLiveSlotIds_.push_back(e.id);
        lastKnownSlotIdentities_[e.id] = e;
        retiredTwinRedirect_.erase(e.id);
    }
}

void AppViewModel::setSlotPath(const QString& slotId, const QString& choice) {
    auto* usb = model_->usbManager();
    if (usb == nullptr) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    std::optional<std::pair<int, int>> vidPid = resolveSlotVidPid(model_, target);
    if (!vidPid.has_value()) {
        if (const auto known = resolveKnownSlotTarget(slotId)) {
            if (known->vendorId != 0 || known->productId != 0) {
                vidPid = std::make_pair(known->vendorId, known->productId);
            }
        }
    }
    if (!vidPid.has_value()) { return; }
    const auto [vendorId, productId] = *vidPid;
    // "auto" clears the override and lets the resolution policy decide.
    if (choice == QLatin1String("auto")) {
        usb->clearChoice(vendorId, productId);
    } else if (choice == QLatin1String("direct")) {
        usb->setPathChoice(vendorId, productId, reducer::PathChoice::Direct);
    } else if (choice == QLatin1String("standard")) {
        usb->setPathChoice(vendorId, productId, reducer::PathChoice::Standard);
    }
    // An unrecognised string is ignored. A real pick triggers AppModel's rebuild,
    // which re-emits stateChanged, so the slot roles need no NOTIFY of their own.
}

QVariantList AppViewModel::availableConnectionsForSlot(const QString& slotId) const {
    const auto& st = model_->state();
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;

    // The holdover the picker keeps even while that connection is offline.
    std::optional<QString> boundConnectionId;
    for (const auto& s : st.slotList) {
        if (s.id == target) {
            boundConnectionId = s.boundConnectionId;
            break;
        }
    }

    // Candidates are the connections not bound to ANOTHER slot. This slot's own
    // binding stays in, because the reducer's holdover has to see it.
    QList<models::ConnectionSummary> candidates;
    for (const auto& c : st.connections) {
        const bool boundElsewhere =
            c.boundSlotId.has_value() && *c.boundSlotId != target && *c.boundSlotId != slotId;
        if (!boundElsewhere) { candidates.append(c); }
    }

    QVariantList out;
    for (const auto& c : reducer::connectionsVisibleInPicker(candidates, boundConnectionId)) {
        QVariantMap m;
        m[QStringLiteral("connectionId")] = c.id;
        m[QStringLiteral("label")] = c.label;
        m[QStringLiteral("dotColor")] = dotColorToken(c.live);
        m[QStringLiteral("glyph")] = glyphToken(c.live);
        out.append(m);
    }
    return out;
}

void AppViewModel::refreshEmulate(const QString& slotId) { model_->refreshCatalogForSlot(slotId); }

bool AppViewModel::emulateLoading() const {
    // Loading means "loading AND nothing to show": once types are cached, a
    // background revalidate shows them stale rather than a blank spinner.
    const auto& s = model_->catalogState();
    return s.isLoading() && !s.hasData();
}

QString AppViewModel::emulateError() const {
    // The core carries a reason code, never a string, so the localization
    // happens here at the UI edge. "" means there is no error to show.
    const auto& s = model_->catalogState();
    if (!s.isError() || !s.error.has_value()) { return {}; }
    switch (*s.error) {
    case source::CatalogError::Unreachable:
        return tr("Couldn’t reach the satellite to load controller types.");
    case source::CatalogError::ServerError:
        return tr("The satellite couldn’t provide controller types right now.");
    case source::CatalogError::Malformed:
        return tr("The satellite sent an unreadable controller-type list.");
    }
    return {};
}

bool AppViewModel::emulateStale() const { return model_->catalogState().stale; }

namespace {
QVariantList typeRows(const QList<composer::PickableType>& types) {
    QVariantList out;
    for (const auto& t : types) {
        QVariantMap m;
        m[QStringLiteral("type")] = t.type;
        m[QStringLiteral("slug")] = t.slug;
        m[QStringLiteral("name")] = t.name;
        m[QStringLiteral("shortName")] = t.shortName;
        m[QStringLiteral("description")] = t.description;
        m[QStringLiteral("known")] = t.known;
        out.append(m);
    }
    return out;
}
} // namespace

QVariantList AppViewModel::emulateTypes(const QString& slotId) const {
    return typeRows(model_->pickableTypesFor(slotId));
}

int AppViewModel::emulateCurrentType(const QString& slotId) const {
    return model_->currentTypeFor(slotId);
}

void AppViewModel::refreshEmulateForHost(const QString& connectionId) {
    model_->refreshCatalogForConnection(connectionId);
}

QVariantList AppViewModel::emulateTypesForHost(const QString& connectionId) const {
    return typeRows(model_->pickableTypesForConnection(connectionId));
}

int AppViewModel::emulateCurrentTypeForHost(const QString& connectionId,
                                            const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->currentTypeForConnection(connectionId, target);
}

void AppViewModel::setControllerType(const QString& slotId, int type) {
    model_->setSlotControllerType(slotId, type);
}

void AppViewModel::startDiscovery() { model_->wifi()->startDiscovery(); }

bool AppViewModel::isScanning() const { return model_->wifi()->isScanning(); }

bool AppViewModel::discoveryActive() const { return model_->isDiscoveryActive(); }

void AppViewModel::setPriorityDiscoveryActive(bool active) {
    model_->setPriorityDiscoveryActive(active);
}

void AppViewModel::rescanAll() { model_->rescanAll(); }

// ── Moonlight (GameStream) host surface ──────────────────────────────────────

QVariantList AppViewModel::moonlightHosts() const {
    QVariantList out;
    for (const auto& row : model_->moonlight()->hostRows()) {
        QVariantMap m;
        m[QStringLiteral("id")] = row.id;
        m[QStringLiteral("name")] = row.name;
        m[QStringLiteral("ip")] = row.ip;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("phase")] = row.phaseToken;
        m[QStringLiteral("appName")] = row.appName;
        m[QStringLiteral("deviceType")] = row.deviceType;
        // The link-tier cue, vended like every other token so the page never
        // decides a Moonlight host's rank on its own.
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
        out.append(m);
    }
    return out;
}

bool AppViewModel::moonlightScanning() const { return model_->moonlight()->isScanning(); }

void AppViewModel::startMoonlightDiscovery() { model_->moonlight()->startDiscovery(); }

void AppViewModel::addMoonlightHost(const QString& ip, const QString& name) {
    model_->moonlight()->addManualHost(ip, name);
}

void AppViewModel::pairMoonlightHost(const QString& id, const QString& pin) {
    model_->moonlight()->pairHost(id, pin);
}

void AppViewModel::cancelMoonlightPairing(const QString& id) {
    model_->moonlight()->cancelPairing(id);
}

void AppViewModel::connectMoonlightHost(const QString& id, const QString& appId) {
    model_->moonlight()->connectHost(id, appId);
}

void AppViewModel::disconnectMoonlightHost(const QString& id) {
    model_->moonlight()->disconnectHost(id);
}

void AppViewModel::forgetMoonlightHost(const QString& id) {
    if (artworkCache_ != nullptr) { artworkCache_->purgeConnection(id); }
    moonlightAppsByHost_.remove(id);
    playDestinations_.remove(id);
    model_->moonlight()->forgetHost(id);
}

void AppViewModel::refreshMoonlightApps(const QString& id) { model_->moonlight()->refreshApps(id); }

QVariantList AppViewModel::moonlightApps() const {
    return moonlightAppsFor(lastMoonlightAppsHostId_);
}

QVariantList AppViewModel::moonlightAppsFor(const QString& pcId) const {
    QVariantList out;
    if (pcId.isEmpty()) { return out; }
    QList<net::MoonlightApp> apps = moonlightAppsByHost_.value(pcId);
    if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
    out.reserve(apps.size());
    for (const auto& app : apps) {
        QVariantMap m;
        m[QStringLiteral("id")] = app.id;
        m[QStringLiteral("title")] = app.title;
        m[QStringLiteral("hdrSupported")] = app.hdrSupported;
        out.append(m);
    }
    return out;
}

void AppViewModel::setMoonlightApp(const QString& id, const QString& appId,
                                   const QString& appName) {
    model_->moonlight()->setHostApp(id, appId, appName);
}

int AppViewModel::moonlightDeviceType(const QString& id) const {
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == id) { return row.deviceType; }
    }
    // 0xFF, never 0: 0 is the wire's CONTROLLER_TYPE_UNKNOWN, and a caller that
    // matched this against the type list would find nothing there.
    return models::kMoonlightDeviceAuto;
}

void AppViewModel::setMoonlightDeviceType(const QString& id, int deviceType) {
    model_->moonlight()->setHostDeviceType(id, deviceType);
}

QString AppViewModel::bindMoonlightSlot(const QString& slotId, const QString& hostId,
                                        int controllerType) {
    // The pad's detected hardware decides the advertised CONTROLLER_ARRIVAL
    // capabilities, so the host is never told about a feature the pad lacks.
    const MoonlightPadFacts pad = moonlightPadFactsOf(slotById(slotId));
    return tokens::moonlightBindOutcomeToken(
        model_->moonlight()->bindSlot(slotId, hostId, controllerType, pad.rumble, pad.motion,
                                      pad.touchpad, pad.battery, pad.lightbar));
}

void AppViewModel::unbindMoonlightSlot(const QString& slotId) {
    model_->moonlight()->unbindSlot(slotId);
}

QString AppViewModel::moonlightBoundHostFor(const QString& slotId) const {
    return model_->moonlight()->boundHostFor(slotId);
}

bool AppViewModel::isMoonlightHost(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return false; }
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == connectionId) { return true; }
    }
    return false;
}

void AppViewModel::probeMoonlightHost(const QString& id) { model_->moonlight()->probeHost(id); }

QString AppViewModel::moonlightSessionState(const QString& id, const QString& slotId) const {
    return tokens::moonlightSessionToken(
        moonlight::sessionUiState(model_->moonlight()->sessionUiInputs(id, slotId)));
}

bool AppViewModel::moonlightSessionBlocksApply(const QString& id, const QString& slotId) const {
    return moonlight::sessionUiBlocksApply(
        moonlight::sessionUiState(model_->moonlight()->sessionUiInputs(id, slotId)));
}

bool AppViewModel::moonlightSessionIsProblem(const QString& id, const QString& slotId) const {
    return moonlight::sessionUiIsProblem(
        moonlight::sessionUiState(model_->moonlight()->sessionUiInputs(id, slotId)));
}

QString AppViewModel::moonlightTrust(const QString& id) const {
    return tokens::moonlightTrustToken(
        moonlight::trustFor(model_->moonlight()->sessionUiInputs(id, QString())));
}

QString AppViewModel::moonlightPairingPin() const { return net::generateMoonlightPin(); }

int AppViewModel::moonlightBoundSlotCount(const QString& id) const {
    return model_->moonlight()->boundSlotCount(id);
}

int AppViewModel::moonlightMaxControllers() const { return static_cast<int>(moonlight::kMaxPads); }

QString AppViewModel::moonlightRunningAppName(const QString& id) const {
    return model_->moonlight()->runningAppName(id);
}

QString AppViewModel::moonlightRefusalMessage(const QString& id) const {
    return model_->moonlight()->refusalMessage(id);
}

void AppViewModel::quitMoonlightApp(const QString& id) { model_->moonlight()->cancelHostApp(id); }

QVariantList AppViewModel::moonlightTypeOptions() const {
    const std::pair<int, const char*> options[] = {
        {models::kMoonlightDeviceAuto, "auto"},
        {models::kMoonlightDeviceXbox, "xbox"},
        {models::kMoonlightDevicePlayStation, "playstation"},
        {models::kMoonlightDeviceNintendo, "nintendo"},
    };
    QVariantList out;
    for (const auto& [type, token] : options) {
        QVariantMap m;
        m[QStringLiteral("type")] = type;
        m[QStringLiteral("token")] = QString::fromLatin1(token);
        out.append(m);
    }
    return out;
}

int AppViewModel::moonlightResolvedAutoType(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const models::ControllerSlot* slot = slotById(target);
    const bool hasMotion = slot != nullptr && slot->capabilities.hasMotion;
    return moonlight::resolveAutoArrivalType(hasMotion) == moonlight::kPadTypePlayStation
               ? models::kMoonlightDevicePlayStation
               : models::kMoonlightDeviceXbox;
}

int AppViewModel::moonlightBindingType(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const auto stored = model_->moonlight()->binding(target);
    return stored.has_value() ? stored->controllerType : models::kMoonlightDeviceAuto;
}

void AppViewModel::applyMoonlightBinding(const QString& slotId, const QString& hostId, int type) {
    // A slot can only drive one destination, and the two paths keep separate
    // tables, so leaving the satellite side is part of arriving here.
    model_->hub()->unbind(slotId);

    models::MoonlightBinding binding;
    binding.slotId = slotId;
    binding.hostId = hostId;
    binding.controllerType = type;
    if (const auto* slot = slotById(slotId)) { binding.padIdentity = slot->padIdentity; }
    model_->moonlight()->rememberBinding(binding);
    const QString refusal = bindMoonlightSlot(slotId, hostId, type);

    // Nothing here waits on the host. A binding is a durable intent and pairing
    // is remembered trust verified lazily, so the session is attempted when the
    // controller is used rather than when the binding is saved. What DOES decide
    // the answer is whether the pad was routed at all: a refusal reported as a
    // success is the shape of "I pressed bind and nothing happened".
    applyPathTimer_->stop();
    applyBindTimer_->stop();
    applyTickTimer_->stop();
    applyRollback_ = ApplyRollback{};
    apply_ = reducer::ApplyState{};
    emit applyChanged();
    emit applyFinished(refusal.isEmpty(), refusal, false);
}

void AppViewModel::reattachMoonlightBindings() {
    auto* moon = model_->moonlight();
    const auto standing = moon->bindings();
    if (standing.isEmpty()) { return; }
    QList<moonlight::PresentPad> present;
    QSet<QString> driving;
    for (const auto& slot : model_->state().slotList) {
        present.append({slot.id, slot.padIdentity, slot.bindable});
        if (!moon->boundHostFor(slot.id).isEmpty()) { driving.insert(slot.id); }
    }
    // A binding whose pad is not plugged in is left waiting for it, which is what a
    // binding does. Whatever a bind answers is already logged by the manager, and there
    // is nobody to tell: this runs off a device arriving, not off a button.
    for (const auto& item : moonlight::bindingsToReattach(standing, present, driving)) {
        models::MoonlightBinding binding = item.binding;
        if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
            moon->forgetBinding(binding.slotId);
            binding.slotId = item.slotId;
            binding.padIdentity = item.identity;
            moon->rememberBinding(binding);
        }
        bindMoonlightSlot(binding.slotId, binding.hostId, binding.controllerType);
    }
}

QVariantList AppViewModel::discoveredServers() const {
    // The one-spot rule: a satellite that has a persisted pairing (sharedKey or
    // remembered row) renders in Paired, so FOUND keeps unpaired PCs even while
    // a pairing attempt holds an in-memory WifiConnection (D-96 pairing continuity).
    QSet<QString> rowIds;
    for (const auto& row : model_->connections()->connections().value()) {
        const QString id = QString::fromStdString(row.id);
        if (model_->wifi()->hasPersistedPairing(id)) { rowIds.insert(id); }
    }
    QVariantList out;
    for (const auto& s :
         reducer::serversVisibleInFound(model_->wifi()->discoveredServers(), rowIds)) {
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("ip")] = s.ip;
        m[QStringLiteral("udpPort")] = s.udpPort;
        m[QStringLiteral("pairPort")] = s.pairPort;
        m[QStringLiteral("httpPort")] = s.httpPort;
        m[QStringLiteral("machineId")] = s.machineId;
        m[QStringLiteral("source")] = models::discoverySourceLabel(s.source);
        m[QStringLiteral("id")] = s.id();
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Satellite));
        out.append(m);
    }
    return out;
}

void AppViewModel::connectByServerId(const QString& serverId) {
    for (const auto& s : model_->wifi()->discoveredServers()) {
        if (s.id() == serverId) {
            model_->wifi()->connectTo(s);
            return;
        }
    }
}

void AppViewModel::reconnectConnection(const QString& connectionId) {
    model_->connections()->reconnectConnection(connectionId);
}

void AppViewModel::disconnectConnection(const QString& connectionId) {
    model_->connections()->disconnectConnection(connectionId);
}

void AppViewModel::forgetConnection(const QString& connectionId) {
    if (artworkCache_ != nullptr) { artworkCache_->purgeConnection(connectionId); }
    satelliteLibraries_.remove(connectionId);
    playDestinations_.remove(connectionId);
    model_->connections()->forgetConnection(connectionId);
}

void AppViewModel::pairByServerId(const QString& serverId, const QString& pin) {
    if (const auto target = model_->wifi()->resolveServerTarget(serverId)) {
        model_->wifi()->pairWithPin(*target, pin);
    }
}

bool AppViewModel::isPairingInFlight(const QString& serverId) const {
    return model_->wifi()->isPairingInFlight(serverId);
}

void AppViewModel::clearPairingTarget() { model_->clearPairingTarget(); }

// ── Reverse (host-initiated) pairing ─────────────────────────────────────────

QString AppViewModel::reversePairingPhase() const {
    return reversePairingPhaseToken(model_->wifi()->reversePairingPhase());
}

QString AppViewModel::reversePairingPin() const { return model_->wifi()->reversePairingPin(); }

QString AppViewModel::reversePairingServerName() const {
    return model_->wifi()->reversePairingServerName();
}

QString AppViewModel::reversePairingServerId() const {
    return model_->wifi()->reversePairingServerId();
}

int AppViewModel::reversePairingRemainingSec() const {
    return model_->wifi()->reversePairingRemainingSec();
}

int AppViewModel::reversePairingRetryAfterSec() const {
    return model_->wifi()->reversePairingRetryAfterSec();
}

void AppViewModel::requestReversePairing(const QString& serverId) {
    if (const auto target = model_->wifi()->resolveServerTarget(serverId)) {
        model_->wifi()->requestReversePairing(*target);
    }
}

void AppViewModel::cancelReversePairing() { model_->wifi()->cancelReversePairing(); }

void AppViewModel::abandonPairing(const QString& serverId) {
    model_->wifi()->abandonPairing(serverId);
}

// ── Settings: appearance + diagnostics ──────────────────────────────────────

int AppViewModel::themeMode() const { return themeModeToInt(model_->themeStore()->mode()); }

void AppViewModel::setThemeMode(int mode) {
    const source::ThemeMode next = themeModeFromInt(mode);
    // The ThemeController subscribes to this store and swaps the active palette,
    // so the palette is already current by the time the sink below runs. setMode
    // is distinct-until-changed and themeSub_ re-emits, so no emit here.
    model_->themeStore()->setMode(next);
    if (themeAppliedSink_) { themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark); }
}

bool AppViewModel::crashReportingEnabled() const { return model_->crashStore()->enabled(); }

void AppViewModel::setCrashReportingEnabled(bool enabled) {
    model_->crashStore()->setEnabled(enabled);
}

bool AppViewModel::runInBackground() const { return model_->backgroundStore()->runInBackground(); }

void AppViewModel::setRunInBackground(bool enabled) {
    model_->backgroundStore()->setRunInBackground(enabled);
}

bool AppViewModel::trayAvailable() const { return model_->background()->trayAvailable(); }

bool AppViewModel::startWithWindows() const { return startWithWindows_; }

bool AppViewModel::startWithWindowsBlocked() const { return startWithWindowsBlocked_; }

void AppViewModel::setStartWithWindows(bool enabled) {
    if (auto* gateway = model_->startupGateway()) { gateway->setEnabled(enabled); }
    refreshStartWithWindows();
}

void AppViewModel::refreshStartWithWindows() {
    bool nextEnabled = false;
    bool nextBlocked = false;
    if (auto* gateway = model_->startupGateway()) {
        const auto st = gateway->status();
        nextEnabled = st == source::StartupStatus::Enabled;
        nextBlocked = st == source::StartupStatus::BlockedByWindows;
    }
    if (nextEnabled == startWithWindows_ && nextBlocked == startWithWindowsBlocked_) { return; }
    startWithWindows_ = nextEnabled;
    startWithWindowsBlocked_ = nextBlocked;
    emit startWithWindowsChanged();
}

namespace {

QVariantMap deepLinkToVariantMap(const QString& rawUrl) {
    const auto parsed = net::parseDishDeepLink(rawUrl.toStdString());
    if (!parsed.has_value()) { return {}; }
    QVariantMap out;
    switch (parsed->target) {
    case net::DeepLinkTarget::Home:
        out[QStringLiteral("target")] = QStringLiteral("home");
        break;
    case net::DeepLinkTarget::BindingDetail:
        out[QStringLiteral("target")] = QStringLiteral("binding");
        break;
    case net::DeepLinkTarget::Controllers:
        out[QStringLiteral("target")] = QStringLiteral("controllers");
        break;
    case net::DeepLinkTarget::ControllerDetail:
        out[QStringLiteral("target")] = QStringLiteral("controller");
        break;
    case net::DeepLinkTarget::Connections:
        out[QStringLiteral("target")] = QStringLiteral("connections");
        break;
    case net::DeepLinkTarget::PcDetail:
        out[QStringLiteral("target")] = QStringLiteral("pc");
        break;
    case net::DeepLinkTarget::Settings:
        out[QStringLiteral("target")] = QStringLiteral("settings");
        break;
    case net::DeepLinkTarget::Diagnostics:
        out[QStringLiteral("target")] = QStringLiteral("diagnostics");
        break;
    case net::DeepLinkTarget::Setup:
        out[QStringLiteral("target")] = QStringLiteral("setup");
        break;
    case net::DeepLinkTarget::Scan:
        out[QStringLiteral("target")] = QStringLiteral("scan");
        break;
    case net::DeepLinkTarget::CustomConnection:
        out[QStringLiteral("target")] = QStringLiteral("customConnection");
        break;
    case net::DeepLinkTarget::PairRelay:
        out[QStringLiteral("target")] = QStringLiteral("pairRelay");
        break;
    }
    out[QStringLiteral("id")] = QString::fromStdString(parsed->id);
    out[QStringLiteral("transport")] = QString::fromStdString(parsed->transport);
    out[QStringLiteral("address")] = QString::fromStdString(parsed->address);
    out[QStringLiteral("name")] = QString::fromStdString(parsed->name);
    out[QStringLiteral("udpPort")] = parsed->udpPort;
    out[QStringLiteral("code")] = QString::fromStdString(parsed->code);
    out[QStringLiteral("host")] = QString::fromStdString(parsed->host);
    return out;
}

QString controllerActionToken(reducer::ControllerContextAction action) {
    switch (action) {
    case reducer::ControllerContextAction::Open:
        return QStringLiteral("open");
    case reducer::ControllerContextAction::SwitchToDirect:
        return QStringLiteral("switchToDirect");
    case reducer::ControllerContextAction::Bind:
        return QStringLiteral("bind");
    case reducer::ControllerContextAction::OpenBinding:
        return QStringLiteral("openBinding");
    case reducer::ControllerContextAction::Unbind:
        return QStringLiteral("unbind");
    }
    return {};
}

QString bindingActionToken(reducer::BindingContextAction action) {
    switch (action) {
    case reducer::BindingContextAction::Open:
        return QStringLiteral("open");
    case reducer::BindingContextAction::Pair:
        return QStringLiteral("pair");
    case reducer::BindingContextAction::Reconnect:
        return QStringLiteral("reconnect");
    case reducer::BindingContextAction::SwitchToDirect:
        return QStringLiteral("switchToDirect");
    case reducer::BindingContextAction::Allow:
        return QStringLiteral("allow");
    case reducer::BindingContextAction::SeeWhy:
        return QStringLiteral("seeWhy");
    case reducer::BindingContextAction::SeeAll:
        return QStringLiteral("seeAll");
    case reducer::BindingContextAction::BindElsewhere:
        return QStringLiteral("bindElsewhere");
    case reducer::BindingContextAction::TryAgain:
        return QStringLiteral("tryAgain");
    case reducer::BindingContextAction::EditBinding:
        return QStringLiteral("editBinding");
    case reducer::BindingContextAction::Unbind:
        return QStringLiteral("unbind");
    }
    return {};
}

reducer::BindingMenuFix bindingFixFromToken(const QString& token) {
    if (token == QLatin1String("pair")) { return reducer::BindingMenuFix::Pair; }
    if (token == QLatin1String("reconnect")) { return reducer::BindingMenuFix::Reconnect; }
    if (token == QLatin1String("switch") || token == QLatin1String("switchToDirect")) {
        return reducer::BindingMenuFix::SwitchToDirect;
    }
    if (token == QLatin1String("allow")) { return reducer::BindingMenuFix::Allow; }
    if (token == QLatin1String("seeWhy")) { return reducer::BindingMenuFix::SeeWhy; }
    if (token == QLatin1String("seeAll")) { return reducer::BindingMenuFix::SeeAll; }
    if (token == QLatin1String("bindElsewhere")) { return reducer::BindingMenuFix::BindElsewhere; }
    if (token == QLatin1String("tryAgain")) { return reducer::BindingMenuFix::TryAgain; }
    return reducer::BindingMenuFix::None;
}

QString pcActionToken(reducer::PcContextAction action) {
    switch (action) {
    case reducer::PcContextAction::Open:
        return QStringLiteral("open");
    case reducer::PcContextAction::Connect:
        return QStringLiteral("connect");
    case reducer::PcContextAction::Disconnect:
        return QStringLiteral("disconnect");
    case reducer::PcContextAction::Cancel:
        return QStringLiteral("cancel");
    case reducer::PcContextAction::Retry:
        return QStringLiteral("retry");
    case reducer::PcContextAction::Pair:
        return QStringLiteral("pair");
    case reducer::PcContextAction::PairAgain:
        return QStringLiteral("pairAgain");
    case reducer::PcContextAction::Forget:
        return QStringLiteral("forget");
    }
    return {};
}

} // namespace

void AppViewModel::setInitialDeepLink(const QString& deepLink) {
    pendingDeepLink_ = deepLinkToVariantMap(deepLink);
}

void AppViewModel::handleActivation(const QString& deepLink) {
    emit showWindowRequested();
    const QVariantMap route = deepLinkToVariantMap(deepLink);
    if (!route.isEmpty()) { emit deepLinkRequested(route); }
}

QVariantMap AppViewModel::takePendingDeepLink() {
    QVariantMap out = pendingDeepLink_;
    pendingDeepLink_.clear();
    return out;
}

QVariantMap AppViewModel::restoredWindowGeometry() const {
    const source::WindowGeometry saved = uiPrefs_.windowGeometry();
    std::vector<ui::ScreenWorkArea> screens;
    ui::ScreenWorkArea primary{};
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr) {
        const auto qtScreens = QGuiApplication::screens();
        screens.reserve(static_cast<std::size_t>(qtScreens.size()));
        for (const QScreen* s : qtScreens) {
            if (s == nullptr) { continue; }
            const QRect avail = s->availableGeometry();
            screens.push_back(
                ui::ScreenWorkArea{avail.x(), avail.y(), avail.width(), avail.height()});
        }
        if (const QScreen* prim = QGuiApplication::primaryScreen()) {
            const QRect avail = prim->availableGeometry();
            primary = ui::ScreenWorkArea{avail.x(), avail.y(), avail.width(), avail.height()};
        }
    }
    const ui::WindowRect savedRect =
        saved.valid ? ui::WindowRect{saved.x, saved.y, saved.width, saved.height}
                    : ui::WindowRect{};
    const ui::WindowRect clamped = ui::clampRestoredWindowRect(savedRect, screens, primary);
    QVariantMap out;
    out[QStringLiteral("hasSaved")] = saved.valid;
    out[QStringLiteral("x")] = clamped.x;
    out[QStringLiteral("y")] = clamped.y;
    out[QStringLiteral("width")] = clamped.width;
    out[QStringLiteral("height")] = clamped.height;
    out[QStringLiteral("maximized")] = saved.valid && saved.maximized;
    return out;
}

void AppViewModel::saveWindowGeometry(int x, int y, int width, int height, bool maximized) {
    if (width <= 0 || height <= 0) { return; }
    uiPrefs_.setWindowGeometry(source::WindowGeometry{true, x, y, width, height, maximized});
}

namespace {

QString cardStatusToken(dish::screen::CardStatus s) {
    switch (s) {
    case dish::screen::CardStatus::StoppedResponding:
        return QStringLiteral("stoppedResponding");
    case dish::screen::CardStatus::NotConnected:
        return QStringLiteral("notConnected");
    case dish::screen::CardStatus::Connecting:
        return QStringLiteral("connecting");
    case dish::screen::CardStatus::PcBusy:
        return QStringLiteral("pcBusy");
    case dish::screen::CardStatus::PcConnectionLost:
        return QStringLiteral("connectionLost");
    case dish::screen::CardStatus::Offline:
        return QStringLiteral("offline");
    case dish::screen::CardStatus::NeedsPairing:
        return QStringLiteral("needsPairing");
    case dish::screen::CardStatus::IdentityChanged:
        return QStringLiteral("identityChanged");
    case dish::screen::CardStatus::UpdateSatellite:
        return QStringLiteral("updateSatellite");
    case dish::screen::CardStatus::UpdateDish:
        return QStringLiteral("updateDish");
    case dish::screen::CardStatus::ScreenOffOnPc:
        return QStringLiteral("screenOffOnPc");
    case dish::screen::CardStatus::ScreenNotSupported:
        return QStringLiteral("screenNotSupported");
    case dish::screen::CardStatus::ScreenNotAvailable:
        return QStringLiteral("screenNotAvailable");
    case dish::screen::CardStatus::NeedsSatelliteForScreen:
        return QStringLiteral("needsSatelliteForScreen");
    case dish::screen::CardStatus::Starting:
        return QStringLiteral("starting");
    case dish::screen::CardStatus::ShowingHere:
        return QStringLiteral("showingHere");
    case dish::screen::CardStatus::OnCastTarget:
        return QStringLiteral("onCastTarget");
    case dish::screen::CardStatus::OnAnotherDevice:
        return QStringLiteral("onAnotherDevice");
    case dish::screen::CardStatus::CouldNotStart:
        return QStringLiteral("couldNotStart");
    case dish::screen::CardStatus::CouldNotShowScreen:
        return QStringLiteral("couldNotShowScreen");
    case dish::screen::CardStatus::CastTargetGone:
        return QStringLiteral("castTargetGone");
    case dish::screen::CardStatus::StreamConnectionLost:
        return QStringLiteral("streamConnectionLost");
    case dish::screen::CardStatus::Stopped:
        return QStringLiteral("stopped");
    case dish::screen::CardStatus::AppClosed:
        return QStringLiteral("appClosed");
    case dish::screen::CardStatus::Ready:
        return QStringLiteral("ready");
    }
    return QStringLiteral("ready");
}

QString cardMarkToken(dish::screen::CardMark m) {
    switch (m) {
    case dish::screen::CardMark::Triangle:
        return QStringLiteral("triangle");
    case dish::screen::CardMark::Ring:
        return QStringLiteral("ring");
    case dish::screen::CardMark::Spinner:
        return QStringLiteral("spinner");
    case dish::screen::CardMark::Dot:
        return QStringLiteral("dot");
    case dish::screen::CardMark::Cross:
        return QStringLiteral("cross");
    }
    return QStringLiteral("ring");
}

QString cardToneToken(dish::screen::CardTone t) {
    switch (t) {
    case dish::screen::CardTone::Muted:
        return QStringLiteral("muted");
    case dish::screen::CardTone::Primary:
        return QStringLiteral("primary");
    case dish::screen::CardTone::Success:
        return QStringLiteral("success");
    case dish::screen::CardTone::Warning:
        return QStringLiteral("warning");
    case dish::screen::CardTone::Error:
        return QStringLiteral("error");
    }
    return QStringLiteral("primary");
}

QString cardFixToken(dish::screen::CardFix f) {
    switch (f) {
    case dish::screen::CardFix::None:
        return {};
    case dish::screen::CardFix::TryAgain:
        return QStringLiteral("tryAgain");
    case dish::screen::CardFix::ReconnectNow:
        return QStringLiteral("reconnectNow");
    case dish::screen::CardFix::PairAgain:
        return QStringLiteral("pairAgain");
    case dish::screen::CardFix::PairAgainTonal:
        return QStringLiteral("pairAgainTonal");
    case dish::screen::CardFix::HowToUpdate:
        return QStringLiteral("howToUpdate");
    case dish::screen::CardFix::UpdateDish:
        return QStringLiteral("updateDish");
    }
    return {};
}

reducer::PlayMenuFix playMenuFixOf(dish::screen::CardFix f) {
    switch (f) {
    case dish::screen::CardFix::None:
        return reducer::PlayMenuFix::None;
    case dish::screen::CardFix::TryAgain:
        return reducer::PlayMenuFix::TryAgain;
    case dish::screen::CardFix::ReconnectNow:
        return reducer::PlayMenuFix::ReconnectNow;
    case dish::screen::CardFix::PairAgain:
    case dish::screen::CardFix::PairAgainTonal:
        return reducer::PlayMenuFix::PairAgain;
    case dish::screen::CardFix::HowToUpdate:
        return reducer::PlayMenuFix::HowToUpdate;
    case dish::screen::CardFix::UpdateDish:
        return reducer::PlayMenuFix::UpdateDish;
    }
    return reducer::PlayMenuFix::None;
}

QString playContextActionToken(reducer::PlayContextAction a) {
    switch (a) {
    case reducer::PlayContextAction::Open:
        return QStringLiteral("open");
    case reducer::PlayContextAction::ShowHere:
        return QStringLiteral("showHere");
    case reducer::PlayContextAction::SoundHere:
        return QStringLiteral("soundHere");
    case reducer::PlayContextAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case reducer::PlayContextAction::Stop:
        return QStringLiteral("stop");
    case reducer::PlayContextAction::ReconnectNow:
        return QStringLiteral("reconnectNow");
    case reducer::PlayContextAction::PairAgain:
        return QStringLiteral("pairAgain");
    case reducer::PlayContextAction::TryAgain:
        return QStringLiteral("tryAgain");
    case reducer::PlayContextAction::HowToUpdate:
        return QStringLiteral("howToUpdate");
    case reducer::PlayContextAction::UpdateDish:
        return QStringLiteral("updateDish");
    }
    return {};
}

QString screenSectionStateToken(dish::screen::ScreenSectionState s) {
    switch (s) {
    case dish::screen::ScreenSectionState::Allowed:
        return QStringLiteral("allowed");
    case dish::screen::ScreenSectionState::ScreenOffOnPc:
        return QStringLiteral("screenOffOnPc");
    case dish::screen::ScreenSectionState::ScreenNotSupported:
        return QStringLiteral("screenNotSupported");
    case dish::screen::ScreenSectionState::ScreenNotAvailable:
        return QStringLiteral("screenNotAvailable");
    case dish::screen::ScreenSectionState::NeedsSatelliteForScreen:
        return QStringLiteral("needsSatelliteForScreen");
    case dish::screen::ScreenSectionState::NotAvailable:
        return QStringLiteral("notAvailable");
    }
    return QStringLiteral("notAvailable");
}

QString pillSoundActionToken(dish::screen::PillSoundAction a) {
    switch (a) {
    case dish::screen::PillSoundAction::None:
        return QStringLiteral("none");
    case dish::screen::PillSoundAction::Mute:
        return QStringLiteral("mute");
    case dish::screen::PillSoundAction::Unmute:
        return QStringLiteral("unmute");
    case dish::screen::PillSoundAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case dish::screen::PillSoundAction::SoundHere:
        return QStringLiteral("soundHere");
    case dish::screen::PillSoundAction::SoundNotSupported:
        return QStringLiteral("soundNotSupported");
    }
    return QStringLiteral("none");
}

QString playEscapeActionToken(dish::screen::PlayEscapeAction a) {
    switch (a) {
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

dish::screen::TelemetryAudioState
telemetryAudioStateFor(const source::screen::PlayWindowSnapshot& snap) {
    if (!snap.hostSoundSupported) { return dish::screen::TelemetryAudioState::NoSound; }
    if (snap.userLocalSoundMuted) { return dish::screen::TelemetryAudioState::Off; }
    if (snap.audioOn == dish::screen::PlaceKind::Self &&
        snap.audioRoute != dish::screen::AudioRoute::None) {
        return dish::screen::TelemetryAudioState::On;
    }
    if (snap.audioRoute == dish::screen::AudioRoute::None) {
        return dish::screen::TelemetryAudioState::Off;
    }
    if (snap.audioOn == dish::screen::PlaceKind::Other ||
        snap.audioOn == dish::screen::PlaceKind::Cast) {
        return dish::screen::TelemetryAudioState::Elsewhere;
    }
    return dish::screen::TelemetryAudioState::Off;
}

QString telemetryAudioToken(dish::screen::TelemetryAudioState s) {
    switch (s) {
    case dish::screen::TelemetryAudioState::On:
        return QStringLiteral("on");
    case dish::screen::TelemetryAudioState::Off:
        return QStringLiteral("off");
    case dish::screen::TelemetryAudioState::Elsewhere:
        return QStringLiteral("elsewhere");
    case dish::screen::TelemetryAudioState::NoSound:
        return QStringLiteral("noSound");
    }
    return QStringLiteral("noSound");
}

QString appGlyphFor(const QString& id, const QString& kind) {
    if (kind == QLatin1String("desktop") || id == QLatin1String("desktop")) {
        return QStringLiteral("app-desktop");
    }
    if (kind == QLatin1String("steamBigPicture") || id == QLatin1String("steam-big-picture") ||
        id == QLatin1String("steamBigPicture")) {
        return QStringLiteral("app-big-picture");
    }
    if (kind == QLatin1String("playnite") || kind == QLatin1String("library") ||
        id == QLatin1String("playnite")) {
        return QStringLiteral("app-library");
    }
    return QStringLiteral("app-generic");
}

dish::screen::PcLinkStatus pcLinkStatusFor(const composer::ConnectionRow& row) {
    if (row.compat == reducer::ProtocolCompat::SatelliteUpdateRequired) {
        return dish::screen::PcLinkStatus::UpdateSatellite;
    }
    if (row.compat == reducer::ProtocolCompat::DishUpdateRequired) {
        return dish::screen::PcLinkStatus::UpdateDish;
    }
    if (row.identityChanged) { return dish::screen::PcLinkStatus::IdentityChanged; }
    if (row.serverBusy) { return dish::screen::PcLinkStatus::PcBusy; }
    switch (row.live) {
    case reducer::UiLinkState::Connected:
        return dish::screen::PcLinkStatus::Connected;
    case reducer::UiLinkState::Unstable:
        return dish::screen::PcLinkStatus::Faltering;
    case reducer::UiLinkState::Connecting:
        return dish::screen::PcLinkStatus::Connecting;
    case reducer::UiLinkState::Ready:
        return dish::screen::PcLinkStatus::NotConnected;
    case reducer::UiLinkState::Stale:
        return dish::screen::PcLinkStatus::NeedsPairing;
    case reducer::UiLinkState::Saved:
        if (row.lastCloseReason >= 0) { return dish::screen::PcLinkStatus::ConnectionLost; }
        return dish::screen::PcLinkStatus::Offline;
    case reducer::UiLinkState::Found:
        return dish::screen::PcLinkStatus::NeedsPairing;
    }
    return dish::screen::PcLinkStatus::Offline;
}

dish::screen::ScreenGrantInput screenGrantInputFor(const net::WifiConnection* conn) {
    dish::screen::ScreenGrantInput g;
    if (conn == nullptr) { return g; }
    g.protocolSpeaksScreen = conn->settledProtocolVersion() >= proto::kProtocolVersionScreen;
    g.hostScreenSupported = conn->hostScreenSupported();
    g.hostSoundSupported = conn->hostSoundSupported();
    g.grantAsked = conn->screenGrantAsked();
    g.granted = conn->screenGranted();
    g.denyReason = conn->screenDenyReason().toStdString();
    return g;
}

dish::screen::ScreenStateInput screenStateInputFor(const source::screen::PcScreenSnapshot& snap) {
    dish::screen::ScreenStateInput st;
    st.holdsViewer = snap.holdsViewer;
    st.localPictureEnding = snap.localPictureEnding;
    if (!snap.hasLiveState) { return st; }

    const models::ScreenStateDto& dto = snap.liveState;
    if (dto.app.has_value()) {
        st.currentAppId = dto.app->id.toStdString();
        st.currentAppState = dish::screen::parseAppRunState(dto.app->state.toStdString());
    }
    st.videoOn = dish::screen::parsePlaceKind(dto.video.on.toStdString());
    st.castTargetName = dto.video.name.toStdString();
    st.castSentBy = dish::screen::parseSentBy(dto.video.sentBy.toStdString());
    st.audioOn = dish::screen::parsePlaceKind(dto.audio.on.toStdString());
    st.audioRoute = dish::screen::parseAudioRoute(dto.audio.route.toStdString());
    if (dto.ended.has_value()) {
        st.hasEnded = true;
        st.endedWhat = dish::screen::parseEndedWhat(dto.ended->what.toStdString());
        st.endedReason = dish::screen::endReasonFromName(dto.ended->reason.toStdString());
    }
    return st;
}

QString pipelineDisplayToken(dish::screen::PipelineDisplayKind kind) {
    switch (kind) {
    case dish::screen::PipelineDisplayKind::VirtualDisplay:
        return QStringLiteral("virtualDisplay");
    case dish::screen::PipelineDisplayKind::PhysicalMonitor:
        return QStringLiteral("physicalMonitor");
    case dish::screen::PipelineDisplayKind::Unknown:
        break;
    }
    return {};
}

QString pipelineDynamicRangeToken(dish::screen::PipelineDynamicRange range) {
    switch (range) {
    case dish::screen::PipelineDynamicRange::Hdr10:
        return QStringLiteral("hdr10");
    case dish::screen::PipelineDynamicRange::Sdr:
        return QStringLiteral("sdr");
    case dish::screen::PipelineDynamicRange::Unknown:
        break;
    }
    return {};
}

QString pipelineSoundToken(dish::screen::PipelineSoundKind kind) {
    switch (kind) {
    case dish::screen::PipelineSoundKind::VirtualSound:
        return QStringLiteral("virtualSound");
    case dish::screen::PipelineSoundKind::SharedSpeakers:
        return QStringLiteral("sharedSpeakers");
    case dish::screen::PipelineSoundKind::Unknown:
        break;
    }
    return {};
}

dish::screen::HostPipelineInput hostPipelineInputFor(const net::WifiConnection* conn,
                                                     const source::screen::PcScreenSnapshot& snap,
                                                     bool hostSoundSupported) {
    dish::screen::HostPipelineInput in;
    in.capsHostSoundSupported = hostSoundSupported;
    if (conn != nullptr) {
        const auto& scr = conn->hostScreenCapabilities();
        const auto& snd = conn->hostSoundCapabilities();
        in.capsDisplayStrategyActive = scr.strategyActive.toStdString();
        in.capsDisplayStrategyConfigured = scr.strategyConfigured.toStdString();
        in.capsHdrMode = scr.hdrMode.toStdString();
        in.capsHdr10Supported = scr.hdr10Supported;
        in.capsHdrActive = scr.hdrActive;
        in.capsSoundStrategyActive = snd.strategyActive.toStdString();
        in.capsSoundStrategyConfigured = snd.strategyConfigured.toStdString();
        in.capsSoftwareEncoder = scr.softwareEncoder;
        in.hasHostMetadata = scr.hasStrategyMetadata || snd.hasStrategyMetadata;
    }
    if (snap.hasLiveState && snap.liveState.stream.has_value()) {
        const auto& stream = *snap.liveState.stream;
        if (stream.video.has_value()) {
            in.streamDisplayMode = stream.video->displayMode.toStdString();
            in.streamHdr = stream.video->hdr.toStdString();
        }
        if (stream.audio.has_value()) {
            in.streamSoundStrategy = stream.audio->soundStrategy.toStdString();
        }
        if (stream.telemetry.has_value()) {
            const auto& t = *stream.telemetry;
            if (!t.displayMode.isEmpty()) { in.streamDisplayMode = t.displayMode.toStdString(); }
            if (!t.strategyActive.isEmpty()) {
                in.streamStrategyActive = t.strategyActive.toStdString();
            }
            if (!t.hdr.isEmpty()) { in.streamHdr = t.hdr.toStdString(); }
            if (!t.soundStrategyActive.isEmpty()) {
                in.streamSoundStrategy = t.soundStrategyActive.toStdString();
            }
            if (t.hasSoftwareEncoder) { in.streamSoftwareEncoder = t.softwareEncoder; }
        }
    }
    return in;
}

QString buildArtProviderUrl(const QString& pcId, const QString& variant, const QString& appId,
                            const QString& etag) {
    if (pcId.isEmpty() || appId.isEmpty()) { return {}; }
    QString url = QStringLiteral("image://app-art/%1/%2/%3")
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(pcId)), variant,
                           QString::fromUtf8(QUrl::toPercentEncoding(appId)));
    if (!etag.isEmpty()) {
        url += QStringLiteral("?etag=") + QString::fromUtf8(QUrl::toPercentEncoding(etag));
    }
    return url;
}

QVariantList buildAppRows(const QString& pcId, const QList<models::ScreenAppDto>& apps,
                          const QString& currentAppId, bool pictureSelectedApp,
                          const QString& closingAppId, const QString& stillRunningAppId = QString(),
                          const QSet<QString>& customizedApps = {}) {
    QVariantList out;
    out.reserve(apps.size());
    for (const auto& app : apps) {
        const bool isDesktop =
            app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
        const bool isSelected =
            pictureSelectedApp && !currentAppId.isEmpty() && app.id == currentAppId;
        const bool isStillRunning = !isDesktop && app.running &&
                                    (app.closeState == QLatin1String("stillRunning") ||
                                     (!stillRunningAppId.isEmpty() && app.id == stillRunningAppId));
        const bool isClosing =
            !isStillRunning && (app.closing || (!closingAppId.isEmpty() && app.id == closingAppId));
        const bool hasCover = app.art.cover.available || app.hasArt;
        const QString coverEtag = !app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag;
        QVariantMap item;
        item[QStringLiteral("id")] = app.id;
        item[QStringLiteral("kind")] = app.kind;
        item[QStringLiteral("name")] = app.name;
        item[QStringLiteral("glyph")] = appGlyphFor(app.id, app.kind);
        item[QStringLiteral("source")] = app.source;
        item[QStringLiteral("category")] = app.category;
        item[QStringLiteral("running")] = !isDesktop && app.running;
        item[QStringLiteral("closing")] = isClosing;
        item[QStringLiteral("stillRunning")] = isStillRunning;
        item[QStringLiteral("closeState")] =
            isStillRunning ? QStringLiteral("stillRunning")
                           : (isClosing ? QStringLiteral("closing") : QString());
        item[QStringLiteral("selected")] = isSelected;
        item[QStringLiteral("isDesktop")] = isDesktop;
        item[QStringLiteral("canClose")] = !isDesktop && app.running && !isClosing;
        item[QStringLiteral("canForceClose")] = isStillRunning;
        item[QStringLiteral("hasArt")] = hasCover;
        item[QStringLiteral("artCoverUrl")] =
            hasCover ? buildArtProviderUrl(pcId, QStringLiteral("cover"), app.id, coverEtag)
                     : QString();
        item[QStringLiteral("hdrSupported")] = app.hdrSupported;
        item[QStringLiteral("hasCustomSettings")] = customizedApps.contains(app.id);
        item[QStringLiteral("fallbackMonogram")] = QString::fromStdString(
            dish::library::deterministicFallbackMonogram(app.name.toStdString()));
        item[QStringLiteral("fallbackAccentIndex")] =
            dish::library::deterministicFallbackAccentIndex(app.id.toStdString());
        out.append(item);
    }
    return out;
}

dish::screen::StreamSettingsOverrides overridesFromVariantMap(const QVariantMap& values) {
    dish::screen::StreamSettingsOverrides o;
    const auto readStr = [&](const char* key) -> std::optional<std::string> {
        const QString k = QLatin1String(key);
        if (!values.contains(k)) { return std::nullopt; }
        const QVariant v = values.value(k);
        if (v.isNull() || !v.isValid()) { return std::nullopt; }
        const QString s = v.toString().trimmed();
        if (s.isEmpty() || s == QLatin1String("inherit")) { return std::nullopt; }
        return s.toStdString();
    };
    const auto readInt = [&](const char* key) -> std::optional<int> {
        const QString k = QLatin1String(key);
        if (!values.contains(k)) { return std::nullopt; }
        const QVariant v = values.value(k);
        if (v.isNull() || !v.isValid()) { return std::nullopt; }
        if (v.typeId() == QMetaType::QString && v.toString() == QLatin1String("inherit")) {
            return std::nullopt;
        }
        const int n = v.toInt();
        if (n < 0) { return std::nullopt; }
        return n;
    };

    o.resolution = readStr("resolution");
    if (!o.resolution.has_value() && (values.contains(QStringLiteral("maxWidth")) ||
                                      values.contains(QStringLiteral("maxHeight")))) {
        const int mw = values.value(QStringLiteral("maxWidth"), 0).toInt();
        const int mh = values.value(QStringLiteral("maxHeight"), 0).toInt();
        if (mw > 0 || mh > 0) {
            o.resolution = dish::screen::resolutionTokenFromDimensions(mw, mh);
        } else {
            o.resolution = std::string("auto");
        }
    }
    o.refreshRateHz = readInt("refreshRateHz");
    if (!o.refreshRateHz.has_value() && values.contains(QStringLiteral("maxFps"))) {
        o.refreshRateHz = readInt("maxFps");
    }
    o.hdr = readStr("hdr");
    o.maxBitrateKbps = readInt("maxBitrateKbps");
    o.pacingMode = readStr("pacingMode");
    o.codec = readStr("codec");
    o.chroma = readStr("chroma");
    o.audioChannels = readInt("audioChannels");
    o.soundStrategy = readStr("soundStrategy");
    o.displayStrategy = readStr("displayStrategy");
    o.sessionMode = readStr("sessionMode");
    o.sanitizeInPlace();
    return o;
}

QVariantMap overridesToVariantMap(const dish::screen::StreamSettingsOverrides& o) {
    QVariantMap m;
    if (o.resolution.has_value()) {
        m[QStringLiteral("resolution")] = QString::fromStdString(*o.resolution);
    }
    if (o.refreshRateHz.has_value()) { m[QStringLiteral("refreshRateHz")] = *o.refreshRateHz; }
    if (o.hdr.has_value()) { m[QStringLiteral("hdr")] = QString::fromStdString(*o.hdr); }
    if (o.maxBitrateKbps.has_value()) { m[QStringLiteral("maxBitrateKbps")] = *o.maxBitrateKbps; }
    if (o.pacingMode.has_value()) {
        m[QStringLiteral("pacingMode")] = QString::fromStdString(*o.pacingMode);
    }
    if (o.codec.has_value()) { m[QStringLiteral("codec")] = QString::fromStdString(*o.codec); }
    if (o.chroma.has_value()) { m[QStringLiteral("chroma")] = QString::fromStdString(*o.chroma); }
    if (o.audioChannels.has_value()) { m[QStringLiteral("audioChannels")] = *o.audioChannels; }
    if (o.soundStrategy.has_value()) {
        m[QStringLiteral("soundStrategy")] = QString::fromStdString(*o.soundStrategy);
    }
    if (o.displayStrategy.has_value()) {
        m[QStringLiteral("displayStrategy")] = QString::fromStdString(*o.displayStrategy);
    }
    if (o.sessionMode.has_value()) {
        m[QStringLiteral("sessionMode")] = QString::fromStdString(*o.sessionMode);
    }
    return m;
}

QVariantMap resolvedToVariantMap(const dish::screen::ResolvedStreamSettings& r) {
    QVariantMap m;
    m[QStringLiteral("resolution")] = QString::fromStdString(r.resolution);
    m[QStringLiteral("maxWidth")] = (r.resolution == "auto") ? 0 : r.effectiveWidth;
    m[QStringLiteral("maxHeight")] = (r.resolution == "auto") ? 0 : r.effectiveHeight;
    m[QStringLiteral("effectiveWidth")] = r.effectiveWidth;
    m[QStringLiteral("effectiveHeight")] = r.effectiveHeight;
    m[QStringLiteral("refreshRateHz")] = r.refreshRateHz;
    m[QStringLiteral("maxFps")] = r.refreshRateHz;
    m[QStringLiteral("effectiveFps")] = r.effectiveFps;
    m[QStringLiteral("effectiveRefreshRateX100")] = r.effectiveRefreshRateX100;
    m[QStringLiteral("hdr")] = QString::fromStdString(r.hdr);
    m[QStringLiteral("effectiveHdr10")] = r.effectiveHdr10;
    m[QStringLiteral("maxBitrateKbps")] = r.maxBitrateKbps;
    m[QStringLiteral("effectiveMoonlightBitrateKbps")] = r.effectiveMoonlightBitrateKbps;
    m[QStringLiteral("effectiveSatelliteAutoStartMbps")] =
        r.effectiveSatelliteAutoBitrate.startMbps;
    m[QStringLiteral("effectiveSatelliteAutoCeilingMbps")] =
        r.effectiveSatelliteAutoBitrate.ceilingMbps;
    m[QStringLiteral("pacingMode")] = QString::fromStdString(r.pacingMode);
    m[QStringLiteral("effectivePacingMode")] = QString::fromStdString(r.effectivePacingMode);
    m[QStringLiteral("codec")] = QString::fromStdString(r.codec);
    m[QStringLiteral("chroma")] = QString::fromStdString(r.chroma);
    m[QStringLiteral("effectiveChroma")] = QString::fromStdString(r.effectiveChroma);
    m[QStringLiteral("audioChannels")] = r.audioChannels;
    m[QStringLiteral("effectiveAudioChannels")] = r.effectiveAudioChannels;
    m[QStringLiteral("soundStrategy")] = QString::fromStdString(r.soundStrategy);
    m[QStringLiteral("displayStrategy")] = QString::fromStdString(r.displayStrategy);
    m[QStringLiteral("sessionMode")] = QString::fromStdString(r.sessionMode);
    const auto srcStr = [](dish::screen::StreamSettingSource s) {
        const auto sv = dish::screen::streamSettingSourceName(s);
        return QString::fromLatin1(sv.data(), static_cast<qsizetype>(sv.size()));
    };
    m[QStringLiteral("resolutionSource")] = srcStr(r.resolutionSource);
    m[QStringLiteral("refreshRateSource")] = srcStr(r.refreshRateSource);
    m[QStringLiteral("hdrSource")] = srcStr(r.hdrSource);
    m[QStringLiteral("maxBitrateSource")] = srcStr(r.maxBitrateSource);
    m[QStringLiteral("pacingModeSource")] = srcStr(r.pacingModeSource);
    m[QStringLiteral("codecSource")] = srcStr(r.codecSource);
    m[QStringLiteral("chromaSource")] = srcStr(r.chromaSource);
    m[QStringLiteral("audioChannelsSource")] = srcStr(r.audioChannelsSource);
    m[QStringLiteral("soundStrategySource")] = srcStr(r.soundStrategySource);
    m[QStringLiteral("displayStrategySource")] = srcStr(r.displayStrategySource);
    m[QStringLiteral("sessionModeSource")] = srcStr(r.sessionModeSource);
    return m;
}

void attachHostCapsToVariantMap(QVariantMap& out, const dish::screen::HostStreamCapabilities& c) {
    out[QStringLiteral("supportsHdr")] = c.supportsHdr;
    out[QStringLiteral("supportsAv1")] = c.supportsAv1;
    out[QStringLiteral("supportsHevc")] = c.supportsHevc;
    out[QStringLiteral("supportsPyroWave")] = c.supportsPyroWave;
    out[QStringLiteral("supportsChroma444")] = c.supportsChroma444;
    out[QStringLiteral("supportsVirtualDisplay")] = c.supportsVirtualDisplay;
    out[QStringLiteral("virtualDisplayMaxWidth")] = c.virtualDisplayMaxWidth;
    out[QStringLiteral("virtualDisplayMaxHeight")] = c.virtualDisplayMaxHeight;
    out[QStringLiteral("virtualDisplayMaxRefreshHz")] = c.virtualDisplayMaxRefreshHz;
    out[QStringLiteral("physicalMaxRefreshHz")] = c.physicalMaxRefreshHz;
    out[QStringLiteral("liveReconfigureSupported")] = c.liveReconfigureSupported;
    out[QStringLiteral("maxAudioChannels")] = c.maxAudioChannels;
}

bool moonlightStreamOptionsDiffer(const net::MoonlightStreamOptions& a,
                                  const net::MoonlightStreamOptions& b) noexcept {
    return a.width != b.width || a.height != b.height || a.fps != b.fps ||
           a.refreshRateX100 != b.refreshRateX100 || a.bitrateKbps != b.bitrateKbps ||
           a.audioChannels != b.audioChannels || a.hdr10 != b.hdr10 || a.chroma444 != b.chroma444 ||
           a.virtualDisplay != b.virtualDisplay || a.doubleRefresh != b.doubleRefresh ||
           a.preferredCodec != b.preferredCodec;
}

QString libraryAppActionToken(reducer::LibraryAppContextAction action) {
    switch (action) {
    case reducer::LibraryAppContextAction::Play:
        return QStringLiteral("play");
    case reducer::LibraryAppContextAction::GameSettings:
        return QStringLiteral("gameSettings");
    case reducer::LibraryAppContextAction::CloseApp:
        return QStringLiteral("closeApp");
    case reducer::LibraryAppContextAction::ForceClose:
        return QStringLiteral("forceClose");
    }
    return QStringLiteral("play");
}

QString formatLastPlayedRelative(qint64 epochSec) {
    if (epochSec <= 0) { return {}; }
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(epochSec);
    if (!dt.isValid()) { return {}; }
    return QLocale::system().toString(dt.date(), QLocale::ShortFormat);
}

QVariantMap libraryEntryToVariantMap(const QString& pcId, const dish::library::LibraryAppEntry& e) {
    const QString appId = QString::fromStdString(e.id);
    const QString name = QString::fromStdString(e.name);
    const bool isDesktop = (e.id == "desktop" || e.kind == "desktop" || e.category == "desktop");
    QStringList genreList;
    genreList.reserve(static_cast<qsizetype>(e.genres.size()));
    for (const auto& g : e.genres) { genreList.append(QString::fromStdString(g)); }

    QVariantMap m;
    m[QStringLiteral("id")] = appId;
    m[QStringLiteral("name")] = name;
    m[QStringLiteral("sortTitle")] = QString::fromStdString(e.sortTitle);
    m[QStringLiteral("kind")] = QString::fromStdString(e.kind);
    m[QStringLiteral("glyph")] = appGlyphFor(appId, QString::fromStdString(e.kind));
    m[QStringLiteral("source")] = QString::fromStdString(e.source);
    m[QStringLiteral("category")] = QString::fromStdString(e.category);
    m[QStringLiteral("running")] = !isDesktop && e.running;
    m[QStringLiteral("closing")] = e.closing;
    m[QStringLiteral("stillRunning")] = e.stillRunning;
    m[QStringLiteral("closable")] = !isDesktop && e.closable;
    m[QStringLiteral("canClose")] = !isDesktop && e.running && e.closable && !e.closing;
    m[QStringLiteral("canForceClose")] = !isDesktop && e.stillRunning;
    m[QStringLiteral("isDesktop")] = isDesktop;
    m[QStringLiteral("installed")] = e.installed;
    m[QStringLiteral("favorite")] = e.favorite;
    m[QStringLiteral("hdrSupported")] = e.hdrSupported;
    m[QStringLiteral("hasCustomSettings")] = e.hasCustomSettings;
    m[QStringLiteral("lastPlayedEpochSec")] = static_cast<qlonglong>(e.lastPlayedEpochSec);
    m[QStringLiteral("lastPlayedText")] = formatLastPlayedRelative(e.lastPlayedEpochSec);
    m[QStringLiteral("playtimeMinutes")] = static_cast<int>(e.playtimeMinutes);
    m[QStringLiteral("playtimeText")] =
        QString::fromStdString(dish::library::formatPlaytimeMinutes(e.playtimeMinutes));
    m[QStringLiteral("sizeOnDiskBytes")] = static_cast<qulonglong>(e.sizeOnDiskBytes);
    m[QStringLiteral("sizeText")] =
        QString::fromStdString(dish::library::formatInstallSizeBytes(e.sizeOnDiskBytes));
    m[QStringLiteral("releaseYear")] = e.releaseYear;
    m[QStringLiteral("genres")] = genreList;
    m[QStringLiteral("hasCoverArt")] = e.hasCoverArt;
    m[QStringLiteral("artCoverUrl")] =
        e.hasCoverArt ? buildArtProviderUrl(pcId, QStringLiteral("cover"), appId,
                                            QString::fromStdString(e.coverEtag))
                      : QString();
    m[QStringLiteral("hasHeroArt")] = e.hasHeroArt;
    m[QStringLiteral("artHeroUrl")] = e.hasHeroArt
                                          ? buildArtProviderUrl(pcId, QStringLiteral("hero"), appId,
                                                                QString::fromStdString(e.heroEtag))
                                          : QString();
    m[QStringLiteral("hasLogoArt")] = e.hasLogoArt;
    m[QStringLiteral("artLogoUrl")] = e.hasLogoArt
                                          ? buildArtProviderUrl(pcId, QStringLiteral("logo"), appId,
                                                                QString::fromStdString(e.logoEtag))
                                          : QString();
    m[QStringLiteral("hasIconArt")] = e.hasIconArt;
    m[QStringLiteral("artIconUrl")] = e.hasIconArt
                                          ? buildArtProviderUrl(pcId, QStringLiteral("icon"), appId,
                                                                QString::fromStdString(e.iconEtag))
                                          : QString();
    m[QStringLiteral("fallbackMonogram")] =
        QString::fromStdString(dish::library::deterministicFallbackMonogram(e.name));
    m[QStringLiteral("fallbackAccentIndex")] =
        dish::library::deterministicFallbackAccentIndex(e.id);
    m[QStringLiteral("sessionModeHint")] = QString::fromStdString(e.sessionModeHint);
    return m;
}

} // namespace

QVariantMap AppViewModel::restoredPlayWindowGeometry(int hostX, int hostY, int hostW,
                                                     int hostH) const {
    const source::WindowGeometry saved = uiPrefs_.playWindowGeometry();
    std::vector<dish::screen::PlayScreenWorkArea> screens;
    dish::screen::PlayScreenWorkArea hostWork{};
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr) {
        const QPoint hostCenter(hostX + (hostW / 2), hostY + (hostH / 2));
        const auto qtScreens = QGuiApplication::screens();
        screens.reserve(static_cast<std::size_t>(qtScreens.size()));
        for (const QScreen* s : qtScreens) {
            if (s == nullptr) { continue; }
            const QRect avail = s->availableGeometry();
            const dish::screen::PlayScreenWorkArea area{avail.x(), avail.y(), avail.width(),
                                                        avail.height()};
            screens.push_back(area);
            if (!hostWork.valid() && hostW > 0 && hostH > 0 && s->geometry().contains(hostCenter)) {
                hostWork = area;
            }
        }
        if (!hostWork.valid()) {
            if (const QScreen* prim = QGuiApplication::primaryScreen(); prim != nullptr) {
                const QRect avail = prim->availableGeometry();
                hostWork = dish::screen::PlayScreenWorkArea{avail.x(), avail.y(), avail.width(),
                                                            avail.height()};
            }
        }
    }
    const dish::screen::PlayWindowRect savedRect =
        saved.valid ? dish::screen::PlayWindowRect{saved.x, saved.y, saved.width, saved.height}
                    : dish::screen::PlayWindowRect{};
    const dish::screen::PlayWindowRect clamped =
        dish::screen::clampPlayWindowRect(savedRect, screens, hostWork);
    QVariantMap out;
    out[QStringLiteral("hasSaved")] = saved.valid;
    out[QStringLiteral("x")] = clamped.x;
    out[QStringLiteral("y")] = clamped.y;
    out[QStringLiteral("width")] = clamped.width;
    out[QStringLiteral("height")] = clamped.height;
    return out;
}

void AppViewModel::savePlayWindowGeometry(int x, int y, int width, int height) {
    if (width <= 0 || height <= 0) { return; }
    uiPrefs_.setPlayWindowGeometry(source::WindowGeometry{true, x, y, width, height, false});
}

bool AppViewModel::playWindowOpen() const {
    if (moonlightPlayOpen_) { return true; }
    const auto* screen = model_->screenCoordinator();
    return screen != nullptr && screen->playWindowOpen();
}

bool AppViewModel::hasActiveScreenOrSound() const {
    return model_->hasActiveScreenOrSound() || moonlightPlayOpen_;
}

bool AppViewModel::playTelemetryHudEnabled() const { return uiPrefs_.playTelemetryHudEnabled(); }

void AppViewModel::setPlayTelemetryHudEnabled(bool enabled) {
    setTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
}

QString AppViewModel::telemetryHudMode() const { return uiPrefs_.telemetryHudMode(); }

void AppViewModel::setTelemetryHudMode(const QString& mode) {
    const QString prev = uiPrefs_.telemetryHudMode();
    const bool prevEnabled = uiPrefs_.playTelemetryHudEnabled();
    uiPrefs_.setTelemetryHudMode(mode);
    if (uiPrefs_.telemetryHudMode() != prev) { emit telemetryHudModeChanged(); }
    if (uiPrefs_.playTelemetryHudEnabled() != prevEnabled) {
        emit playTelemetryHudEnabledChanged();
    }
    emit screenStateChanged();
}

QString AppViewModel::layoutPreference() const { return uiPrefs_.layoutPreference(); }

void AppViewModel::setLayoutPreference(const QString& pref) {
    const QString prev = uiPrefs_.layoutPreference();
    uiPrefs_.setLayoutPreference(pref);
    gamepadNav_.setLayoutPreference(uiPrefs_.layoutPreference());
    refreshHandheldDetection();
    if (uiPrefs_.layoutPreference() != prev) { emit layoutPreferenceChanged(); }
}

bool AppViewModel::handheldMode() const { return gamepadNav_.handheldMode(); }

void AppViewModel::setForceHandheld(bool force) {
    if (forceHandheld_ == force) { return; }
    forceHandheld_ = force;
    refreshHandheldDetection();
}

void AppViewModel::refreshHandheldDetection() {
    reducer::HandheldDetectionInputs in{};
    in.userPreference = reducer::parseLayoutPreference(uiPrefs_.layoutPreference().toStdString());
    in.cliForceHandheld = forceHandheld_;
    in.dmiProductName = model_->machine().model.toStdString();
    for (const auto& s : model_->state().slotList) {
        if (reducer::isHostBuiltInPad(s.vendorId, s.productId)) {
            in.hasBuiltInPad = true;
            gamepadNav_.setActiveControllerIdentity(s.vendorId, s.productId);
            break;
        }
    }
    if (!in.hasBuiltInPad && !model_->state().slotList.isEmpty()) {
        const auto& first = model_->state().slotList.first();
        gamepadNav_.setActiveControllerIdentity(first.vendorId, first.productId);
    }
    if (const auto* screen = QGuiApplication::primaryScreen(); screen != nullptr) {
        const QSize px = screen->size();
        const qreal dpr = screen->devicePixelRatio();
        in.primaryScreenWidthPx = static_cast<int>(px.width() * dpr);
        in.primaryScreenHeightPx = static_cast<int>(px.height() * dpr);
        const QSizeF physMm = screen->physicalSize();
        if (physMm.width() > 10.0 && physMm.height() > 10.0) {
            const double diagMm =
                std::sqrt(physMm.width() * physMm.width() + physMm.height() * physMm.height());
            in.primaryScreenDiagonalInches = diagMm / 25.4;
        }
    }
    gamepadNav_.updateDetection(in);
    reconcileGamepadUiPoll();
}

void AppViewModel::reconcileGamepadUiPoll() {
    if (gamepadUiPollTimer_ == nullptr) { return; }
    const bool hasPads = !model_->state().slotList.isEmpty();
    const bool needPoll = hasPads && (handheldMode() || playWindowOpen());
    if (needPoll && !gamepadUiPollTimer_->isActive()) {
        lastGamepadPollUs_ = 0ULL;
        gamepadUiPollTimer_->start();
    } else if (!needPoll && gamepadUiPollTimer_->isActive()) {
        gamepadUiPollTimer_->stop();
        lastGamepadPollUs_ = 0ULL;
    }
}

void AppViewModel::onGamepadUiPollTick() {
    const auto& slotList = model_->state().slotList;
    if (slotList.isEmpty()) {
        reconcileGamepadUiPoll();
        return;
    }
    const auto* proc = model_->processor();
    if (proc == nullptr) { return; }
    const auto insp = proc->inspect(slotList.first().id.toStdString());
    if (!insp.wire.has_value()) { return; }

    const auto nowUs =
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch())
                                       .count());
    const auto& w = *insp.wire;
    const bool playOpen = playWindowOpen();
    // Bypass GamepadNavBridge whenever Play is unobstructed (both Game Mode and
    // Desktop Mode, where ControllerVirtualMouse owns stick/button input) so
    // synthetic Arrow/Return keys never double-fire into ScreenPlayWindow.
    gamepadNav_.setStreamingUnobstructedGameMode(playOpen && !playChromeInteractive_);
    gamepadNav_.processButtons(w.wButtons, w.lx, w.ly, nowUs, w.extButtons);

    if (playOpen && !playChromeInteractive_ &&
        sessionInputMode_ == dish::screen::SessionInputMode::Desktop) {
        const double dtSec =
            (lastGamepadPollUs_ > 0ULL && nowUs > lastGamepadPollUs_)
                ? std::clamp(static_cast<double>(nowUs - lastGamepadPollUs_) * 1e-6, 0.001, 0.05)
                : 0.016;
        const auto btns = static_cast<unsigned int>(w.wButtons);
        dish::screen::VirtualMouseInput vmIn{};
        vmIn.lsX = w.lx;
        vmIn.lsY = w.ly;
        vmIn.rsX = w.rx;
        vmIn.rsY = w.ry;
        vmIn.lt = w.lt;
        vmIn.rt = w.rt;
        vmIn.btnA = (btns & moonlight::kBtnA) != 0U;
        vmIn.btnB = (btns & moonlight::kBtnB) != 0U;
        vmIn.btnX = (btns & moonlight::kBtnX) != 0U;
        vmIn.btnY = (btns & moonlight::kBtnY) != 0U;
        vmIn.swapSticks = virtualMouseSwapSticks_;
        const auto out =
            virtualMouse_.step(vmIn, dtSec, static_cast<std::uint32_t>(nowUs & 0xFFFFFFFFULL));
        if (out.emitPointerAbs) {
            const auto flags = static_cast<unsigned int>(out.pointerAbs.flags);
            sendDesktopPointerAbs(
                static_cast<double>(out.pointerAbs.normX) / 65535.0,
                static_cast<double>(out.pointerAbs.normY) / 65535.0,
                static_cast<int>(out.pointerAbs.buttons), static_cast<int>(out.pointerAbs.wheelV),
                static_cast<int>(out.pointerAbs.wheelH),
                (flags & static_cast<unsigned int>(proto7::kPtrAbsFlagHasMove)) != 0U,
                (flags & static_cast<unsigned int>(proto7::kPtrAbsFlagHasButtons)) != 0U,
                (flags & static_cast<unsigned int>(proto7::kPtrAbsFlagHasScroll)) != 0U);
        }
        if (out.toggleOsk) { emit virtualKeyboardToggleRequested(); }
    }
    lastGamepadPollUs_ = nowUs;
}

QString AppViewModel::clipboardSyncMode() const { return uiPrefs_.clipboardSyncMode(); }

void AppViewModel::setClipboardSyncMode(const QString& mode) {
    const QString prev = uiPrefs_.clipboardSyncMode();
    uiPrefs_.setClipboardSyncMode(mode);
    if (uiPrefs_.clipboardSyncMode() != prev) { emit clipboardSyncModeChanged(); }
}

QString AppViewModel::sessionInputMode() const {
    const std::string_view token = dish::screen::sessionInputModeName(sessionInputMode_);
    return QString::fromLatin1(token.data(), static_cast<qsizetype>(token.size()));
}

void AppViewModel::setSessionInputMode(const QString& mode) {
    const auto next = dish::screen::parseSessionInputMode(mode.toStdString());
    if (sessionInputMode_ == next) { return; }
    sessionInputMode_ = next;
    if (next == dish::screen::SessionInputMode::Desktop && pointerLocked_) {
        pointerLocked_ = false;
        emit pointerLockedChanged();
    }
    // Notify active Satellite host over Protocol 7 UDP 0x0020 (MSG_SESSION_MODE).
    if (const auto* screen = model_->screenCoordinator(); screen != nullptr) {
        const auto snap = screen->playWindowSnapshot();
        if (snap.open && !snap.pcId.isEmpty()) {
            if (auto* conn = model_->wifi()->get(snap.pcId);
                conn != nullptr && conn->client() != nullptr) {
                proto7::SessionModeMessage msg{};
                msg.mode = next == dish::screen::SessionInputMode::Game
                               ? proto7::SessionModeWire::Game
                               : proto7::SessionModeWire::Desktop;
                msg.reason = proto7::SessionModeReason::UserOverride;
                conn->client()->sendSessionMode(msg);
            }
        }
    }
    emit sessionInputModeChanged();
    emit screenStateChanged();
}

void AppViewModel::toggleSessionInputMode() {
    setSessionInputMode(sessionInputMode_ == dish::screen::SessionInputMode::Game
                            ? QStringLiteral("desktop")
                            : QStringLiteral("game"));
}

void AppViewModel::setPointerLocked(bool locked) {
    if (pointerLocked_ == locked) { return; }
    pointerLocked_ = locked;
    emit pointerLockedChanged();
    emit screenStateChanged();
}

void AppViewModel::setPlayChromeInteractive(bool interactive) {
    if (playChromeInteractive_ == interactive) { return; }
    playChromeInteractive_ = interactive;
    if (auto* proc = model_->processor(); proc != nullptr) {
        proc->setRemoteGamepadPaused(interactive);
    }
    if (interactive) { virtualMouse_.reset(); }
    emit playChromeInteractiveChanged();
}

void AppViewModel::setVirtualMouseSwapSticks(bool swapped) {
    if (virtualMouseSwapSticks_ == swapped) { return; }
    virtualMouseSwapSticks_ = swapped;
    emit virtualMouseSwapSticksChanged();
}

void AppViewModel::setArtworkCache(std::shared_ptr<source::library::AppArtworkCache> cache) {
    artworkCache_ = std::move(cache);
}

void AppViewModel::sendSpecialKey(const QString& token) {
    std::uint16_t hid = 0U;
    std::uint8_t mods = 0U;
    if (token == QLatin1String("altTab")) {
        hid = 0x2BU;
        mods = proto7::kModLAlt;
    } else if (token == QLatin1String("win")) {
        hid = 0xE3U;
        mods = proto7::kModLMeta;
    } else if (token == QLatin1String("ctrlAltDel")) {
        hid = 0x4CU;
        mods = static_cast<std::uint8_t>(static_cast<unsigned int>(proto7::kModLCtrl) |
                                         static_cast<unsigned int>(proto7::kModLAlt));
    } else if (token == QLatin1String("esc")) {
        hid = 0x29U;
    } else if (token == QLatin1String("showDesktop")) {
        hid = 0x07U;
        mods = proto7::kModLMeta;
    } else if (token == QLatin1String("altF4")) {
        hid = 0x3DU;
        mods = proto7::kModLAlt;
    } else if (token == QLatin1String("ctrlShiftEsc")) {
        hid = 0x29U;
        mods = static_cast<std::uint8_t>(static_cast<unsigned int>(proto7::kModLCtrl) |
                                         static_cast<unsigned int>(proto7::kModLShift));
    } else if (token == QLatin1String("guide")) {
        // Send Win+G (Game Bar / Steam Guide hook on Windows hosts).
        hid = 0x0AU;
        mods = proto7::kModLMeta;
    } else if (token == QLatin1String("backspace")) {
        hid = 0x2AU;
    } else if (token == QLatin1String("enter")) {
        hid = 0x28U;
    } else if (token == QLatin1String("tab")) {
        hid = 0x2BU;
    } else if (token == QLatin1String("space")) {
        hid = 0x2CU;
    } else if (token == QLatin1String("delete")) {
        hid = 0x4CU;
    } else if (token == QLatin1String("home")) {
        hid = 0x4AU;
    } else if (token == QLatin1String("end")) {
        hid = 0x4DU;
    } else if (token == QLatin1String("right")) {
        hid = 0x4FU;
    } else if (token == QLatin1String("left")) {
        hid = 0x50U;
    } else if (token == QLatin1String("down")) {
        hid = 0x51U;
    } else if (token == QLatin1String("up")) {
        hid = 0x52U;
    } else if (token == QLatin1String("ctrl")) {
        hid = 0xE0U;
        mods = proto7::kModLCtrl;
    } else if (token == QLatin1String("alt")) {
        hid = 0xE2U;
        mods = proto7::kModLAlt;
    } else {
        return;
    }

    if (moonlightPlayOpen_) {
        if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            const std::uint16_t vk = moonlight::usbHidToWin32Vk(hid);
            if (vk != 0U) {
                unsigned int mlMods = 0U;
                const auto m = static_cast<unsigned int>(mods);
                if ((m & static_cast<unsigned int>(proto7::kModLCtrl)) != 0U) {
                    mlMods |= static_cast<unsigned int>(moonlight::kModCtrl);
                }
                if ((m & static_cast<unsigned int>(proto7::kModLShift)) != 0U) {
                    mlMods |= static_cast<unsigned int>(moonlight::kModShift);
                }
                if ((m & static_cast<unsigned int>(proto7::kModLAlt)) != 0U) {
                    mlMods |= static_cast<unsigned int>(moonlight::kModAlt);
                }
                if ((m & static_cast<unsigned int>(proto7::kModLMeta)) != 0U) {
                    mlMods |= static_cast<unsigned int>(moonlight::kModMeta);
                }
                ctrl->sendKeyboardEvent(true, vk, static_cast<std::uint8_t>(mlMods), 0U);
                ctrl->sendKeyboardEvent(false, vk, 0U, 0U);
            }
        }
        return;
    }

    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr) { return; }
    const auto snap = screen->playWindowSnapshot();
    if (!snap.open || snap.pcId.isEmpty()) { return; }
    auto* conn = model_->wifi()->get(snap.pcId);
    if (conn == nullptr || conn->client() == nullptr) { return; }
    proto7::KeyboardEvent down{};
    down.seq = ++kbdSeq_;
    down.hidUsage = hid;
    down.modifiers = mods;
    down.flags = proto7::kKeyFlagDown;
    conn->client()->sendKeyboard(down);
    proto7::KeyboardEvent up = down;
    up.seq = ++kbdSeq_;
    up.modifiers = 0U;
    up.flags = 0U;
    conn->client()->sendKeyboard(up);
}

void AppViewModel::sendVirtualKeyboardText(const QString& text) {
    if (text.isEmpty()) { return; }
    const QByteArray utf8 = text.toUtf8();
    if (moonlightPlayOpen_) {
        if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            std::size_t off = 0U;
            const auto total = static_cast<std::size_t>(utf8.size());
            while (off < total) {
                const std::size_t chunk = std::min(total - off, moonlight::kUtf8TextMaxBytes);
                ctrl->sendUtf8Text(reinterpret_cast<const std::uint8_t*>(utf8.constData() + off),
                                   chunk);
                off += chunk;
            }
        }
        return;
    }
    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr) { return; }
    const auto snap = screen->playWindowSnapshot();
    if (!snap.open || snap.pcId.isEmpty()) { return; }
    if (auto* conn = model_->wifi()->get(snap.pcId); conn != nullptr && conn->client() != nullptr) {
        conn->client()->sendText(++kbdSeq_, reinterpret_cast<const std::uint8_t*>(utf8.constData()),
                                 static_cast<std::size_t>(utf8.size()));
    }
}

void AppViewModel::sendDesktopPointerAbs(double normX, double normY, int buttons, int wheelV,
                                         int wheelH, bool hasMove, bool hasButtons,
                                         bool hasScroll) {
    const auto clampedBtns = static_cast<std::uint8_t>(static_cast<unsigned int>(buttons) & 0x1FU);
    const auto wv = static_cast<std::int16_t>(std::clamp(wheelV, -32768, 32767));
    const auto wh = static_cast<std::int16_t>(std::clamp(wheelH, -32768, 32767));
    if (moonlightPlayOpen_) {
        if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            if (hasMove) {
                const auto mx =
                    static_cast<std::int16_t>(std::lround(std::clamp(normX, 0.0, 1.0) * 32767.0));
                const auto my =
                    static_cast<std::int16_t>(std::lround(std::clamp(normY, 0.0, 1.0) * 32767.0));
                ctrl->sendMouseMoveAbs(mx, my, 32767, 32767);
            }
            if (hasButtons) {
                constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 5> kBtnMap{{
                    {proto7::kPtrBtnLeft, moonlight::kMouseBtnLeft},
                    {proto7::kPtrBtnRight, moonlight::kMouseBtnRight},
                    {proto7::kPtrBtnMiddle, moonlight::kMouseBtnMiddle},
                    {proto7::kPtrBtnX1, moonlight::kMouseBtnX1},
                    {proto7::kPtrBtnX2, moonlight::kMouseBtnX2},
                }};
                for (const auto& [p7Bit, mlBtn] : kBtnMap) {
                    const bool wasDown = (static_cast<unsigned int>(mlAbsButtons_) & p7Bit) != 0U;
                    const bool isDown = (static_cast<unsigned int>(clampedBtns) & p7Bit) != 0U;
                    if (wasDown != isDown) { ctrl->sendMouseButton(isDown, mlBtn); }
                }
                mlAbsButtons_ = clampedBtns;
            }
            if (hasScroll) {
                if (wv != 0) { ctrl->sendMouseScrollV(wv); }
                if (wh != 0) { ctrl->sendMouseScrollH(wh); }
            }
        }
        return;
    }
    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr) { return; }
    const auto snap = screen->playWindowSnapshot();
    if (!snap.open || snap.pcId.isEmpty()) { return; }
    if (auto* conn = model_->wifi()->get(snap.pcId); conn != nullptr && conn->client() != nullptr) {
        proto7::PointerAbsEvent ev{};
        ev.seq = ++absPtrSeq_;
        ev.normX = static_cast<std::uint16_t>(std::lround(std::clamp(normX, 0.0, 1.0) * 65535.0));
        ev.normY = static_cast<std::uint16_t>(std::lround(std::clamp(normY, 0.0, 1.0) * 65535.0));
        ev.buttons = clampedBtns;
        ev.flags = static_cast<std::uint8_t>(
            (hasMove ? static_cast<unsigned int>(proto7::kPtrAbsFlagHasMove) : 0U) |
            (hasButtons ? static_cast<unsigned int>(proto7::kPtrAbsFlagHasButtons) : 0U) |
            (hasScroll ? static_cast<unsigned int>(proto7::kPtrAbsFlagHasScroll) : 0U));
        ev.wheelV = wv;
        ev.wheelH = wh;
        conn->client()->sendPointerAbs(ev);
    }
}

void AppViewModel::syncClipboardNow() {
    const QClipboard* cb = QGuiApplication::clipboard();
    if (cb == nullptr) { return; }
    const QString text = cb->text();
    if (text.isEmpty()) { return; }
    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr) { return; }
    const auto snap = screen->playWindowSnapshot();
    if (!snap.open || snap.pcId.isEmpty()) { return; }
    if (auto* conn = model_->wifi()->get(snap.pcId); conn != nullptr && conn->client() != nullptr) {
        const QByteArray utf8 = text.toUtf8();
        const std::size_t chunkBytes =
            std::min<std::size_t>(static_cast<std::size_t>(utf8.size()),
                                  static_cast<std::size_t>(proto::kClipboardMaxChunkBytes));
        proto7::ClipboardChunk chunk{};
        chunk.transferId = ++kbdSeq_;
        chunk.chunkIdx = 0U;
        chunk.chunkTotal = 1U;
        chunk.bytes = reinterpret_cast<const std::uint8_t*>(utf8.constData());
        chunk.length = chunkBytes;
        conn->client()->sendClipboardChunk(chunk);
    }
}

QVariantList AppViewModel::allAppsForPc(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    const QVariantMap lib =
        appLibraryView(pcId, QString(), QStringLiteral("all"), QStringLiteral("default"));
    QVariantList out = lib.value(QStringLiteral("pinnedTop")).toList();
    out.append(lib.value(QStringLiteral("posters")).toList());
    return out;
}

QString AppViewModel::macAddressForPc(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    for (const auto& rem : model_->wifi()->remembered()) {
        if (rem.id == pcId && !rem.macAddress.isEmpty()) { return rem.macAddress; }
    }
    if (const auto moon = model_->moonlight()->rememberedHostInfo(pcId);
        moon.has_value() && !moon->macAddress.isEmpty()) {
        return moon->macAddress;
    }
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == pcId && !row.macAddress.isEmpty()) { return row.macAddress; }
    }
    return {};
}

bool AppViewModel::canWakePc(const QString& pcId) const {
    return dish::net::parseMacAddress(macAddressForPc(pcId).toStdString()).has_value();
}

bool AppViewModel::wakePc(const QString& pcId) {
    const QString mac = macAddressForPc(pcId);
    if (mac.isEmpty()) { return false; }
    QString lastIp;
    for (const auto& rem : model_->wifi()->remembered()) {
        if (rem.id == pcId) {
            lastIp = rem.ip;
            break;
        }
    }
    if (lastIp.isEmpty()) {
        if (const auto moon = model_->moonlight()->rememberedHostInfo(pcId); moon.has_value()) {
            lastIp = moon->ip;
        }
    }
    const bool sent = dish::source::net::WakeOnLanSender::sendMagicPacket(mac.toStdString(),
                                                                          lastIp.toStdString());
    if (sent) {
        if (isMoonlightHost(pcId)) {
            model_->moonlight()->probeHost(pcId);
        } else {
            reconnectConnection(pcId);
        }
    }
    return sent;
}

void AppViewModel::putPcToSleep(const QString& pcId) {
    if (pcId.isEmpty() || isMoonlightHost(pcId)) { return; }
    model_->wifi()->requestHostSleep(pcId, [this](int httpStatus, bool reachable, const QString&) {
        if (!reachable || httpStatus < 200 || httpStatus >= 300) {
            emit errorMessage(tr("Could not put the PC to sleep."));
        }
    });
}

dish::screen::HostStreamCapabilities AppViewModel::hostCapabilitiesFor(const QString& pcId) const {
    dish::screen::HostStreamCapabilities caps{};
    const bool client444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    if (pcId.isEmpty()) {
        caps.supportsChroma444 = client444;
        return caps;
    }
    if (isMoonlightHost(pcId)) {
        caps.isMoonlight = true;
        if (const auto info = model_->moonlight()->rememberedHostInfo(pcId); info.has_value()) {
            caps.supportsVirtualDisplay = info->supportsVirtualDisplay;
            caps.supportsAv1 = (info->codecModeSupport &
                                (moonlight::kCodecMaskAv1 | moonlight::kCodecMaskAv1Main10)) != 0U;
            caps.supportsHevc =
                (info->codecModeSupport == 0U) ||
                ((info->codecModeSupport &
                  (moonlight::kCodecMaskHevc | moonlight::kCodecMaskHevcMain10)) != 0U);
            caps.supportsHdr = (info->codecModeSupport == 0U) ||
                               ((info->codecModeSupport & (moonlight::kCodecMaskHevcMain10 |
                                                           moonlight::kCodecMaskAv1Main10)) != 0U);
            caps.supportsChroma444 =
                client444 &&
                ((info->codecModeSupport &
                  (moonlight::kCodecMaskHevc444 | moonlight::kCodecMaskHevc444_10 |
                   moonlight::kCodecMaskAv1_444 | moonlight::kCodecMaskAv1_444_10)) != 0U);
        }
        return caps;
    }
    if (const auto* conn = model_->wifi()->get(pcId); conn != nullptr) {
        const auto& scr = conn->hostScreenCapabilities();
        caps.supportsHdr = !scr.hasStrategyMetadata || scr.hdr10Supported;
        caps.supportsVirtualDisplay =
            !scr.hasStrategyMetadata ||
            (scr.virtualDisplayDriver.has_value() && scr.virtualDisplayDriver->installed);
        if (!scr.codecs.isEmpty()) {
            caps.supportsAv1 = scr.codecs.contains(QLatin1String("av1"));
            caps.supportsHevc = scr.codecs.contains(QLatin1String("hevc"));
            caps.supportsPyroWave = scr.pyrowave || scr.codecs.contains(QLatin1String("pyrowave"));
        } else if (scr.hasD103Capabilities) {
            caps.supportsPyroWave = scr.pyrowave;
        }
        caps.supportsChroma444 = client444 && scr.chroma444;
        caps.virtualDisplayMaxWidth = scr.virtualDisplayMaxWidth;
        caps.virtualDisplayMaxHeight = scr.virtualDisplayMaxHeight;
        caps.virtualDisplayMaxRefreshHz = scr.virtualDisplayMaxRefreshHz;
        caps.physicalMaxRefreshHz = scr.physicalMaxRefreshHz;
        if (scr.hasLiveReconfigureField) {
            caps.liveReconfigureSupported = scr.liveReconfigureSupported;
        }
        if (scr.maxAudioChannels > 0) {
            caps.maxAudioChannels = dish::screen::clampAudioChannelCount(scr.maxAudioChannels);
        }
    }
    return caps;
}

dish::screen::ResolvedStreamSettings
AppViewModel::resolveStreamSettingsFor(const QString& pcId, const QString& appId,
                                       const dish::screen::DisplayProbeInfo& display,
                                       bool includeLiveOverrides) const {
    const auto global = globalStreamSettingsStore_.load();
    const auto perPc = perPcStreamSettingsStore_.overridesFor(pcId);
    const auto perGame = perGameStreamSettingsStore_.overridesFor(pcId, appId);
    const auto live =
        includeLiveOverrides ? liveSessionOverrides_ : dish::screen::StreamSettingsOverrides{};
    return dish::screen::resolveStreamSettings(global, perPc, perGame, live, display,
                                               hostCapabilitiesFor(pcId));
}

net::MoonlightStreamOptions AppViewModel::buildMoonlightStreamOptions(
    const QString& pcId, const dish::screen::ResolvedStreamSettings& resolved) const {
    net::MoonlightStreamOptions opts{};
    opts.decodeMedia = true;
    opts.width = resolved.effectiveWidth;
    opts.height = resolved.effectiveHeight;
    opts.fps = resolved.effectiveFps;
    opts.refreshRateX100 = resolved.effectiveRefreshRateX100;
    opts.bitrateKbps = resolved.effectiveMoonlightBitrateKbps;
    opts.audioChannels = resolved.effectiveAudioChannels;
    opts.hdr10 = resolved.effectiveHdr10;
    opts.chroma444 = (resolved.effectiveChroma == "444");
    opts.preferredCodec = resolved.codec;
    if (resolved.displayStrategy == "physical") {
        opts.virtualDisplay = false;
    } else if (resolved.displayStrategy == "virtual") {
        opts.virtualDisplay = true;
    } else {
        const auto info = model_->moonlight()->rememberedHostInfo(pcId);
        opts.virtualDisplay = info.has_value() && info->supportsVirtualDisplay;
    }
    return opts;
}

QString AppViewModel::autoDisplaySummary() const {
    return QString::fromStdString(dish::screen::formatAutoDisplaySummary(cachedDisplayProbe_));
}

void AppViewModel::refreshDisplayProbe() {
    void* hwnd = model_->screenCoordinator() != nullptr
                     ? model_->screenCoordinator()->targetPlayWindow()
                     : nullptr;
    const auto next = source::screen::probeTargetDisplay(hwnd);
    if (next != cachedDisplayProbe_) {
        cachedDisplayProbe_ = next;
        emit displayProbeChanged();
        emit streamSettingsChanged();
    }
}

QVariantMap AppViewModel::globalStreamSettings() const {
    const auto overrides = globalStreamSettingsStore_.load();
    dish::screen::HostStreamCapabilities defaultCaps{};
    defaultCaps.supportsChroma444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    const auto resolved = dish::screen::resolveStreamSettings(overrides, {}, {}, {},
                                                              cachedDisplayProbe_, defaultCaps);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, defaultCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(overrides);
    out[QStringLiteral("hasOverrides")] = !overrides.isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    return out;
}

void AppViewModel::saveGlobalStreamSettings(const QVariantMap& values) {
    auto overrides = overridesFromVariantMap(values);
    overrides.stripRedundantAutoInPlace();
    globalStreamSettingsStore_.save(overrides);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::resetGlobalStreamSettings() {
    globalStreamSettingsStore_.reset();
    emit streamSettingsChanged();
    emit screenStateChanged();
}

QVariantMap AppViewModel::perPcStreamSettings(const QString& pcId) const {
    const auto global = globalStreamSettingsStore_.load();
    const auto perPc = perPcStreamSettingsStore_.overridesFor(pcId);
    const auto hostCaps = hostCapabilitiesFor(pcId);
    const auto inherited =
        dish::screen::resolveStreamSettings(global, {}, {}, {}, cachedDisplayProbe_, hostCaps);
    const auto resolved =
        dish::screen::resolveStreamSettings(global, perPc, {}, {}, cachedDisplayProbe_, hostCaps);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(perPc);
    out[QStringLiteral("inherited")] = resolvedToVariantMap(inherited);
    out[QStringLiteral("hasOverrides")] = !perPc.isEmpty();
    out[QStringLiteral("isAllAuto")] = perPc.isEmpty() && global.isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    return out;
}

void AppViewModel::savePerPcStreamSettings(const QString& pcId, const QVariantMap& values) {
    if (pcId.isEmpty()) { return; }
    perPcStreamSettingsStore_.saveOverrides(pcId, overridesFromVariantMap(values));
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::resetPerPcStreamSettings(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    perPcStreamSettingsStore_.resetOverrides(pcId);
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

QVariantMap AppViewModel::perGameStreamSettings(const QString& pcId, const QString& appId) const {
    const auto global = globalStreamSettingsStore_.load();
    const auto perPc = perPcStreamSettingsStore_.overridesFor(pcId);
    const auto perGame = perGameStreamSettingsStore_.overridesFor(pcId, appId);
    const auto hostCaps = hostCapabilitiesFor(pcId);
    const auto inherited =
        dish::screen::resolveStreamSettings(global, perPc, {}, {}, cachedDisplayProbe_, hostCaps);
    const auto resolved = dish::screen::resolveStreamSettings(global, perPc, perGame, {},
                                                              cachedDisplayProbe_, hostCaps);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(perGame);
    out[QStringLiteral("inherited")] = resolvedToVariantMap(inherited);
    out[QStringLiteral("hasOverrides")] = !perGame.isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    return out;
}

void AppViewModel::savePerGameStreamSettings(const QString& pcId, const QString& appId,
                                             const QVariantMap& values) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    perGameStreamSettingsStore_.saveOverrides(pcId, appId, overridesFromVariantMap(values));
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::resetPerGameStreamSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    perGameStreamSettingsStore_.resetOverrides(pcId, appId);
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

QVariantMap AppViewModel::liveStreamSettings(const QString& pcId, const QString& appId) const {
    const auto hostCaps = hostCapabilitiesFor(pcId);
    const auto resolved = resolveStreamSettingsFor(pcId, appId, cachedDisplayProbe_, true);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, hostCaps);
    out[QStringLiteral("liveOverrides")] = overridesToVariantMap(liveSessionOverrides_);
    out[QStringLiteral("hasLiveOverrides")] = !liveSessionOverrides_.isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    out[QStringLiteral("isMoonlight")] = isMoonlightHost(pcId);
    out[QStringLiteral("isAllAuto")] =
        liveSessionOverrides_.isEmpty() &&
        perGameStreamSettingsStore_.overridesFor(pcId, appId).isEmpty() &&
        perPcStreamSettingsStore_.overridesFor(pcId).isEmpty() &&
        globalStreamSettingsStore_.load().isEmpty();
    return out;
}

void AppViewModel::applyLiveStreamSettings(const QString& pcId, const QString& appId,
                                           const QVariantMap& values) {
    if (pcId.isEmpty()) { return; }
    void* hwnd = model_->screenCoordinator() != nullptr
                     ? model_->screenCoordinator()->targetPlayWindow()
                     : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    cachedDisplayProbe_ = display;

    const auto prev = hasActiveLiveResolved_ ? activeLiveResolved_
                                             : resolveStreamSettingsFor(pcId, appId, display, true);
    if (values.isEmpty()) {
        liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
    } else {
        // Merge ONLY the explicitly edited knobs into liveSessionOverrides_ so
        // untouched knobs keep inheriting from Per-Game -> Per-PC -> Global.
        liveSessionOverrides_.mergeFrom(overridesFromVariantMap(values));
    }
    const auto next = resolveStreamSettingsFor(pcId, appId, display, true);
    const auto path = dish::screen::classifyLiveSettingsChange(prev, next);
    activeLiveResolved_ = next;
    hasActiveLiveResolved_ = true;

    if (next.sessionMode == "game" || next.sessionMode == "desktop") {
        setSessionInputMode(QString::fromStdString(next.sessionMode));
    }

    if (isMoonlightHost(pcId)) {
        if (moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) {
            const auto prevOpts = buildMoonlightStreamOptions(pcId, prev);
            const auto nextOpts = buildMoonlightStreamOptions(pcId, next);
            if (moonlightStreamOptionsDiffer(prevOpts, nextOpts)) {
                moonlightSwitchingSettings_ = true;
                const QString targetApp = appId.isEmpty() ? moonlightPlayAppId_ : appId;
                model_->moonlight()->reconfigureActiveMedia(pcId, targetApp, nextOpts);
            }
        }
    } else if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        const auto hostCaps = hostCapabilitiesFor(pcId);
        if (path == dish::screen::LiveApplyPath::FastPath1) {
            // Fast Path 1 (bitrate, pacing, soundStrategy) always applies live.
            screen->applyLiveQuickSettings(pcId, next, path);
        } else if (path == dish::screen::LiveApplyPath::FastPath2 ||
                   path == dish::screen::LiveApplyPath::FastPath3) {
            if (hostCaps.liveReconfigureSupported) {
                screen->applyLiveQuickSettings(pcId, next, path);
            } else {
                screen->setReconfigureNotice(pcId, tr("Applies on next launch."));
            }
        }
    }

    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::promoteLiveSettingsToGame(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty() || liveSessionOverrides_.isEmpty()) { return; }
    // Merge ONLY the knobs explicitly edited in this live session so untouched
    // knobs continue inheriting cleanly from Per-PC / Global / Auto.
    auto existing = perGameStreamSettingsStore_.overridesFor(pcId, appId);
    existing.mergeFrom(liveSessionOverrides_);
    perGameStreamSettingsStore_.saveOverrides(pcId, appId, existing);
    liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::promoteLiveSettingsToPc(const QString& pcId) {
    if (pcId.isEmpty() || liveSessionOverrides_.isEmpty()) { return; }
    // Merge ONLY the knobs explicitly edited in this live session so untouched
    // knobs continue inheriting cleanly from Global / Auto.
    auto existing = perPcStreamSettingsStore_.overridesFor(pcId);
    existing.mergeFrom(liveSessionOverrides_);
    perPcStreamSettingsStore_.saveOverrides(pcId, existing);
    liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::promoteLiveAudioSettingsToGame(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    dish::screen::StreamSettingsOverrides audioOnly;
    audioOnly.audioChannels = liveSessionOverrides_.audioChannels;
    audioOnly.soundStrategy = liveSessionOverrides_.soundStrategy;
    if (audioOnly.isEmpty()) { return; }
    auto existing = perGameStreamSettingsStore_.overridesFor(pcId, appId);
    existing.mergeFrom(audioOnly);
    perGameStreamSettingsStore_.saveOverrides(pcId, appId, existing);
    liveSessionOverrides_.audioChannels.reset();
    liveSessionOverrides_.soundStrategy.reset();
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::promoteLiveAudioSettingsToPc(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    dish::screen::StreamSettingsOverrides audioOnly;
    audioOnly.audioChannels = liveSessionOverrides_.audioChannels;
    audioOnly.soundStrategy = liveSessionOverrides_.soundStrategy;
    if (audioOnly.isEmpty()) { return; }
    auto existing = perPcStreamSettingsStore_.overridesFor(pcId);
    existing.mergeFrom(audioOnly);
    perPcStreamSettingsStore_.saveOverrides(pcId, existing);
    liveSessionOverrides_.audioChannels.reset();
    liveSessionOverrides_.soundStrategy.reset();
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::refreshAppLibrary(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    if (isMoonlightHost(pcId)) {
        model_->moonlight()->refreshApps(pcId);
        return;
    }
    if (libraryFetchInFlight_.value(pcId, false)) { return; }
    libraryFetchInFlight_.insert(pcId, true);
    const QString etag = satelliteLibraries_.value(pcId).etag;
    const QStringList langs = QLocale::system().uiLanguages();
    const QString acceptLang = (!langs.isEmpty() && !langs.first().trimmed().isEmpty())
                                   ? langs.first().trimmed()
                                   : QStringLiteral("en");
    QPointer<AppViewModel> self(this);
    const bool sent = model_->wifi()->fetchScreenLibrary(
        pcId, acceptLang, etag, [self, pcId](const models::ScreenLibraryDto& lib) {
            if (self == nullptr) { return; }
            self->libraryFetchInFlight_.insert(pcId, false);
            if (lib.reachable && lib.httpStatus == 200) {
                self->satelliteLibraries_.insert(pcId, lib);
                if (self->artworkCache_ != nullptr) {
                    self->artworkCache_->saveLibraryMetadata(pcId, lib.apps);
                }
            } else if (lib.notModified && self->satelliteLibraries_.contains(pcId)) {
                auto cached = self->satelliteLibraries_.value(pcId);
                cached.scanning = false;
                if (!lib.etag.isEmpty()) { cached.etag = lib.etag; }
                self->satelliteLibraries_.insert(pcId, cached);
            }
            self->syncLibraryModelsFor(pcId, /*liveStateOnly=*/false);
            emit self->appLibraryChanged(pcId);
            emit self->screenStateChanged();
        });
    if (!sent) {
        libraryFetchInFlight_.insert(pcId, false);
        if (!satelliteLibraries_.contains(pcId) && artworkCache_ != nullptr) {
            const auto offlineApps = artworkCache_->loadLibraryMetadata(pcId);
            if (!offlineApps.isEmpty()) {
                models::ScreenLibraryDto cached;
                cached.apps = offlineApps;
                satelliteLibraries_.insert(pcId, std::move(cached));
                syncLibraryModelsFor(pcId, /*liveStateOnly=*/false);
            }
        }
    } else {
        emit appLibraryChanged(pcId);
    }
}

void AppViewModel::bindLibraryPc(const QString& pcId) {
    activeLibraryPcId_ = pcId;
    if (!pcId.isEmpty() && !isMoonlightHost(pcId) && !satelliteLibraries_.contains(pcId) &&
        artworkCache_ != nullptr) {
        const auto offlineApps = artworkCache_->loadLibraryMetadata(pcId);
        if (!offlineApps.isEmpty()) {
            models::ScreenLibraryDto cached;
            cached.apps = offlineApps;
            satelliteLibraries_.insert(pcId, std::move(cached));
        }
    }
    syncLibraryModelsFor(pcId, /*liveStateOnly=*/false);
}

void AppViewModel::toggleAppFavorite(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    bool nextFav = false;
    if (satelliteLibraries_.contains(pcId)) {
        auto lib = satelliteLibraries_.value(pcId);
        for (auto& app : lib.apps) {
            if (app.id == appId) {
                app.favorite = !app.favorite;
                nextFav = app.favorite;
                break;
            }
        }
        satelliteLibraries_.insert(pcId, lib);
        if (artworkCache_ != nullptr) { artworkCache_->saveLibraryMetadata(pcId, lib.apps); }
    }
    if (activeLibraryPcId_ == pcId) {
        gamesModel_.setFavorite(appId, nextFav);
        launchersModel_.setFavorite(appId, nextFav);
    }
    emit appLibraryChanged(pcId);
}

void AppViewModel::syncLibraryModelsFor(const QString& pcId, bool liveStateOnly) {
    if (pcId.isEmpty() || pcId != activeLibraryPcId_) { return; }
    if (liveStateOnly) {
        QString activeAppId;
        bool activeStarting = false;
        QString closingId;
        QString stillRunningId;
        if (isMoonlightHost(pcId)) {
            if (moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) {
                activeAppId = moonlightPlayAppId_;
            }
        } else if (const auto* screen = model_->screenCoordinator(); screen != nullptr) {
            const auto snap = screen->snapshotFor(pcId);
            if (snap.hasLiveState && snap.liveState.app.has_value()) {
                activeAppId = snap.liveState.app->id;
                activeStarting = snap.liveState.app->state == QLatin1String("starting");
            }
            if (snap.closingApp) { closingId = snap.closingAppId; }
            if (snap.appStillRunning) { stillRunningId = snap.stillRunningAppId; }
        }
        gamesModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
        launchersModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
        return;
    }

    QList<models::ScreenAppDto> merged;
    if (isMoonlightHost(pcId)) {
        QList<net::MoonlightApp> apps = moonlightAppsByHost_.value(pcId);
        if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
        const QString runningName = model_->moonlight()->runningAppName(pcId);
        const bool isLive = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId;
        merged.reserve(apps.size());
        for (const auto& app : apps) {
            models::ScreenAppDto dto;
            dto.id = app.id;
            dto.name = app.title.isEmpty() ? app.id : app.title;
            const QString lowerTitle = dto.name.toLower();
            const bool isDesk = lowerTitle == QLatin1String("desktop") ||
                                lowerTitle == QLatin1String("virtual display");
            const bool isLauncher = lowerTitle.contains(QLatin1String("big picture")) ||
                                    lowerTitle.contains(QLatin1String("playnite"));
            dto.kind =
                isDesk ? QStringLiteral("desktop")
                       : (isLauncher ? QStringLiteral("steamBigPicture") : QStringLiteral("game"));
            dto.category = isDesk
                               ? QStringLiteral("desktop")
                               : (isLauncher ? QStringLiteral("launcher") : QStringLiteral("game"));
            dto.source = QStringLiteral("moonlight");
            dto.running = isLive && (moonlightPlayAppId_ == app.id ||
                                     (!runningName.isEmpty() && runningName == app.title));
            dto.closable = !isDesk;
            dto.installed = true;
            dto.hdrSupported = app.hdrSupported;
            dto.hasArt = true;
            dto.art.cover.available = true;
            dto.art.cover.aspect = QStringLiteral("2:3");
            merged.append(std::move(dto));
        }
    } else if (const auto* screen = model_->screenCoordinator(); screen != nullptr) {
        const auto snap = screen->snapshotFor(pcId);
        QHash<QString, models::ScreenAppDto> byId;
        QStringList order;
        if (satelliteLibraries_.contains(pcId)) {
            for (const auto& app : satelliteLibraries_.value(pcId).apps) {
                if (app.id.isEmpty()) { continue; }
                if (!byId.contains(app.id)) { order.append(app.id); }
                byId.insert(app.id, app);
            }
        }
        const QList<models::ScreenAppDto>& screenApps =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        for (const auto& liveApp : screenApps) {
            if (liveApp.id.isEmpty()) { continue; }
            if (byId.contains(liveApp.id)) {
                auto& dst = byId[liveApp.id];
                dst.running = liveApp.running;
                dst.closing = liveApp.closing;
                dst.stillRunning = liveApp.stillRunning;
                if (!liveApp.closeState.isEmpty()) { dst.closeState = liveApp.closeState; }
            } else {
                order.append(liveApp.id);
                byId.insert(liveApp.id, liveApp);
            }
        }
        merged.reserve(order.size());
        for (const QString& id : order) { merged.append(byId.value(id)); }
    }
    const QSet<QString> customIds = perGameStreamSettingsStore_.customizedAppIdsForPc(pcId);
    gamesModel_.setCustomSettingsAppIds(customIds);
    launchersModel_.setCustomSettingsAppIds(customIds);
    gamesModel_.setApps(pcId, merged);
    launchersModel_.setApps(pcId, merged);
}

bool AppViewModel::isAppLibraryScanning(const QString& pcId) const {
    if (pcId.isEmpty()) { return false; }
    if (isMoonlightHost(pcId)) {
        return model_->moonlight()->sessionUiInputs(pcId, QString()).appsInFlight;
    }
    return libraryFetchInFlight_.value(pcId, false) || satelliteLibraries_.value(pcId).scanning;
}

QVariantMap AppViewModel::appLibraryView(const QString& pcId, const QString& searchQuery,
                                         const QString& filterChip, const QString& sortMode) const {
    QVariantMap out;
    out[QStringLiteral("scanning")] = isAppLibraryScanning(pcId);
    out[QStringLiteral("totalCount")] = 0;
    out[QStringLiteral("availableSources")] = QStringList{};
    out[QStringLiteral("pinnedTop")] = QVariantList{};
    out[QStringLiteral("posters")] = QVariantList{};
    if (pcId.isEmpty()) { return out; }

    const QSet<QString> customIds = perGameStreamSettingsStore_.customizedAppIdsForPc(pcId);
    std::vector<dish::library::LibraryAppEntry> rawEntries;

    if (isMoonlightHost(pcId)) {
        QList<net::MoonlightApp> apps = moonlightAppsByHost_.value(pcId);
        if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
        const QString runningName = model_->moonlight()->runningAppName(pcId);
        const bool isLive = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId;
        rawEntries.reserve(static_cast<std::size_t>(apps.size()));
        for (const auto& app : apps) {
            dish::library::LibraryAppEntry e;
            e.id = app.id.toStdString();
            e.name = app.title.isEmpty() ? app.id.toStdString() : app.title.toStdString();
            const QString lowerTitle = app.title.toLower();
            const bool isDesk = (lowerTitle == QLatin1String("desktop") ||
                                 lowerTitle == QLatin1String("virtual display"));
            const bool isLauncher = lowerTitle.contains(QLatin1String("big picture")) ||
                                    lowerTitle.contains(QLatin1String("playnite"));
            e.kind = isDesk ? "desktop" : (isLauncher ? "steamBigPicture" : "game");
            e.category = isDesk ? "desktop" : (isLauncher ? "launcher" : "game");
            e.source = "moonlight";
            e.running = isLive && (moonlightPlayAppId_ == app.id ||
                                   (!runningName.isEmpty() && runningName == app.title));
            e.closable = !isDesk;
            e.installed = true;
            e.hdrSupported = app.hdrSupported;
            e.hasCustomSettings = customIds.contains(app.id);
            e.hasCoverArt = true; // Moonlight /appasset fetched on demand with fallback
            rawEntries.push_back(std::move(e));
        }
    } else if (const auto* screen = model_->screenCoordinator(); screen != nullptr) {
        const auto snap = screen->snapshotFor(pcId);
        QHash<QString, models::ScreenAppDto> mergedById;
        QStringList order;
        const auto addApps = [&](const QList<models::ScreenAppDto>& list) {
            for (const auto& app : list) {
                if (app.id.isEmpty()) { continue; }
                if (!mergedById.contains(app.id)) { order.append(app.id); }
                mergedById.insert(app.id, app);
            }
        };
        if (satelliteLibraries_.contains(pcId)) { addApps(satelliteLibraries_.value(pcId).apps); }
        // Live /api/screen state overlays running/closing status and any apps not yet in /library.
        const QList<models::ScreenAppDto>& screenApps =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        for (const auto& liveApp : screenApps) {
            if (liveApp.id.isEmpty()) { continue; }
            if (mergedById.contains(liveApp.id)) {
                auto& dst = mergedById[liveApp.id];
                dst.running = liveApp.running;
                dst.closing = liveApp.closing;
                dst.stillRunning = liveApp.stillRunning;
                if (!liveApp.closeState.isEmpty()) { dst.closeState = liveApp.closeState; }
            } else {
                order.append(liveApp.id);
                mergedById.insert(liveApp.id, liveApp);
            }
        }

        const QString closingAppId = snap.closingApp ? snap.closingAppId : QString();
        const QString stillRunningAppId = snap.appStillRunning ? snap.stillRunningAppId : QString();
        rawEntries.reserve(static_cast<std::size_t>(order.size()));
        for (const QString& appId : order) {
            const models::ScreenAppDto& app = mergedById[appId];
            dish::library::LibraryAppEntry e;
            e.id = app.id.toStdString();
            e.name = app.name.isEmpty() ? app.id.toStdString() : app.name.toStdString();
            e.sortTitle = app.sortTitle.toStdString();
            e.kind = app.kind.toStdString();
            e.source = app.source.toStdString();
            e.category = app.category.toStdString();
            e.running = app.running;
            e.stillRunning = app.stillRunning || app.closeState == QLatin1String("stillRunning") ||
                             (!stillRunningAppId.isEmpty() && app.id == stillRunningAppId);
            e.closing = !e.stillRunning &&
                        (app.closing || (!closingAppId.isEmpty() && app.id == closingAppId));
            e.closable = app.closable;
            e.installed = app.installed;
            e.favorite = app.favorite;
            e.hidden = app.hidden;
            e.hdrSupported = app.hdrSupported;
            e.hasCustomSettings = customIds.contains(app.id);
            e.lastPlayedEpochSec = app.lastPlayedEpochSec;
            e.playtimeMinutes = static_cast<std::uint32_t>(std::max(0, app.playtimeMinutes));
            e.sizeOnDiskBytes =
                static_cast<std::uint64_t>(std::max<qint64>(0, app.sizeOnDiskBytes));
            e.releaseYear = app.releaseYear;
            for (const auto& g : app.genres) { e.genres.push_back(g.toStdString()); }
            e.hasCoverArt = app.art.cover.available || app.hasArt;
            e.coverEtag =
                (!app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag).toStdString();
            e.hasHeroArt = app.art.hero.available;
            e.heroEtag = app.art.hero.etag.toStdString();
            e.hasLogoArt = app.art.logo.available;
            e.logoEtag = app.art.logo.etag.toStdString();
            e.hasIconArt = app.art.icon.available;
            e.iconEtag = app.art.icon.etag.toStdString();
            e.sessionModeHint = app.sessionModeHint.toStdString();
            rawEntries.push_back(std::move(e));
        }
    }

    const auto sources = dish::library::collectAvailableSourceChips(rawEntries);
    QStringList sourceList;
    sourceList.reserve(static_cast<qsizetype>(sources.size()));
    for (const auto& s : sources) { sourceList.append(QString::fromStdString(s)); }

    const auto filtered = dish::library::filterAndSortLibrary(
        rawEntries, searchQuery.trimmed().toStdString(), filterChip.toStdString(),
        dish::library::parseLibrarySortMode(sortMode.toStdString()));

    QVariantList pinnedRows;
    pinnedRows.reserve(static_cast<qsizetype>(filtered.pinnedTop.size()));
    for (const auto& e : filtered.pinnedTop) {
        pinnedRows.append(libraryEntryToVariantMap(pcId, e));
    }
    QVariantList posterRows;
    posterRows.reserve(static_cast<qsizetype>(filtered.posters.size()));
    for (const auto& e : filtered.posters) { posterRows.append(libraryEntryToVariantMap(pcId, e)); }

    out[QStringLiteral("totalCount")] = static_cast<int>(rawEntries.size());
    out[QStringLiteral("availableSources")] = sourceList;
    out[QStringLiteral("pinnedTop")] = pinnedRows;
    out[QStringLiteral("posters")] = posterRows;
    return out;
}

QVariantList AppViewModel::libraryAppContextMenuItems(bool running, bool closable,
                                                      bool stillRunning, bool isDesktop) const {
    reducer::LibraryAppMenuState st;
    st.running = running;
    st.closable = closable;
    st.stillRunning = stillRunning;
    st.isDesktop = isDesktop;
    const auto items = reducer::deriveLibraryAppContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = libraryAppActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantMap AppViewModel::streamQuickSettings(const QString& pcId) const {
    const QString appId =
        moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
            ? moonlightPlayAppId_
            : (model_->screenCoordinator() != nullptr &&
                       model_->screenCoordinator()->playWindowSnapshot().pcId == pcId
                   ? model_->screenCoordinator()->playWindowSnapshot().appId
                   : QString());
    return liveStreamSettings(pcId, appId);
}

void AppViewModel::saveStreamQuickSettings(const QString& pcId, const QVariantMap& values) {
    const QString appId =
        moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
            ? moonlightPlayAppId_
            : (model_->screenCoordinator() != nullptr &&
                       model_->screenCoordinator()->playWindowSnapshot().pcId == pcId
                   ? model_->screenCoordinator()->playWindowSnapshot().appId
                   : QString());
    applyLiveStreamSettings(pcId, appId, values);
}

void AppViewModel::resetStreamQuickSettings(const QString& pcId) {
    liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
    perPcStreamSettingsStore_.resetOverrides(pcId);
    const QString appId =
        moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
            ? moonlightPlayAppId_
            : (model_->screenCoordinator() != nullptr &&
                       model_->screenCoordinator()->playWindowSnapshot().pcId == pcId
                   ? model_->screenCoordinator()->playWindowSnapshot().appId
                   : QString());
    if (playWindowOpen()) { applyLiveStreamSettings(pcId, appId, QVariantMap{}); }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

QString AppViewModel::activeFramePacingMode() const {
    QString pcId;
    QString appId;
    if (moonlightPlayOpen_ && !moonlightPlayHostId_.isEmpty()) {
        pcId = moonlightPlayHostId_;
        appId = moonlightPlayAppId_;
    } else if (const auto* screen = model_->screenCoordinator(); screen != nullptr) {
        const auto snap = screen->playWindowSnapshot();
        if (snap.open && !snap.pcId.isEmpty()) {
            pcId = snap.pcId;
            appId = snap.appId;
        }
    }
    if (pcId.isEmpty()) { return QStringLiteral("auto"); }
    const auto resolved = resolveStreamSettingsFor(pcId, appId, cachedDisplayProbe_, true);
    return QString::fromStdString(resolved.pacingMode);
}

QString AppViewModel::pcWebUiUrl(const QString& pcId) const {
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == pcId && !row.ip.isEmpty()) {
            return QStringLiteral("https://%1:47990").arg(row.ip);
        }
    }
    return {};
}

void AppViewModel::openPcWebUi(const QString& pcId) {
    const QString url = pcWebUiUrl(pcId);
    if (!url.isEmpty()) { openExternalUrl(url); }
}

void AppViewModel::pairMoonlightHostWithOtp(const QString& id, const QString& otp,
                                            const QString& passphrase) {
    model_->moonlight()->pairHostWithOtp(id, otp, passphrase);
}

bool AppViewModel::addCustomConnectionAuto(const QString& address, const QString& name,
                                           const QString& protocolOverride, int udpPort) {
    const auto parsed = dish::net::parseAddressTarget(address.toStdString());
    if (!parsed.valid) {
        emit customConnectionFinished(false, QStringLiteral("auto"), QString(), QString(), false,
                                      tr("Enter an IP address or host name."));
        return false;
    }

    auto overrideEnum = dish::net::ExplicitProtocolChoice::Auto;
    if (protocolOverride == QLatin1String("satellite")) {
        overrideEnum = dish::net::ExplicitProtocolChoice::Satellite;
    } else if (protocolOverride == QLatin1String("moonlight") ||
               protocolOverride == QLatin1String("gamestream")) {
        overrideEnum = dish::net::ExplicitProtocolChoice::GameStream;
    } else if (protocolOverride == QLatin1String("punktfunk")) {
        overrideEnum = dish::net::ExplicitProtocolChoice::Punktfunk;
    }

    const auto plan = dish::net::buildAutoProbePlan(parsed, overrideEnum);
    if (plan.size() == 1U) {
        const auto kind = plan.front().protocol;
        if (kind == dish::net::HostProtocolKind::GameStream ||
            kind == dish::net::HostProtocolKind::Punktfunk) {
            return addCustomConnection(QStringLiteral("moonlight"), address, name, udpPort);
        }
        return addCustomConnection(QStringLiteral("satellite"), address, name, udpPort);
    }

    // Parallel < 800 ms LAN (or 2500 ms WAN) auto-probe across Satellite + GameStream/Punktfunk.
    cancelCustomConnection();
    const std::uint64_t gen = ++customConnGeneration_;
    customConnectionBusy_ = true;
    emit customConnectionChanged();

    struct ParallelProbeState {
        bool satDone = false;
        bool moonDone = false;
        bool finished = false;
        net::WifiConnectionManager::CustomSatelliteResult satRes;
        net::MoonlightManager::CustomMoonlightResult moonRes;
    };
    auto st = std::make_shared<ParallelProbeState>();

    auto settle = [this, gen, st]() {
        if (gen != customConnGeneration_ || st->finished) { return; }
        // Satellite always wins immediately on success (priority 1).
        if (st->satDone && st->satRes.ok) {
            st->finished = true;
            model_->moonlight()->cancelCustomProbe();
            customConnectionBusy_ = false;
            emit customConnectionChanged();
            emit customConnectionFinished(true, QStringLiteral("satellite"), st->satRes.serverId,
                                          st->satRes.serverLabel, st->satRes.needsPairing,
                                          QString());
            return;
        }
        // If Satellite already failed and GameStream succeeded, pick GameStream immediately.
        if (st->satDone && !st->satRes.ok && st->moonDone && st->moonRes.ok) {
            st->finished = true;
            customConnectionBusy_ = false;
            emit customConnectionChanged();
            emit customConnectionFinished(true, QStringLiteral("moonlight"), st->moonRes.hostId,
                                          st->moonRes.hostLabel, st->moonRes.needsPairing,
                                          QString());
            return;
        }
        if (st->satDone && st->moonDone) {
            st->finished = true;
            customConnectionBusy_ = false;
            emit customConnectionChanged();
            if (st->moonRes.ok) {
                emit customConnectionFinished(true, QStringLiteral("moonlight"), st->moonRes.hostId,
                                              st->moonRes.hostLabel, st->moonRes.needsPairing,
                                              QString());
            } else {
                emit customConnectionFinished(
                    false, QStringLiteral("auto"), QString(), QString(), false,
                    tr("Could not reach Dish Satellite, Sunshine, Apollo, or Punktfunk at that "
                       "address."));
            }
        }
    };

    model_->wifi()->connectCustomAddress(
        address, name,
        [st, settle](const net::WifiConnectionManager::CustomSatelliteResult& res) {
            st->satDone = true;
            st->satRes = res;
            settle();
        },
        udpPort);

    model_->moonlight()->probeCustomHost(
        address, name, [st, settle](const net::MoonlightManager::CustomMoonlightResult& res) {
            st->moonDone = true;
            st->moonRes = res;
            settle();
        });
    return true;
}

QString AppViewModel::resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                              bool isFullScreen) const {
    return playEscapeActionToken(
        dish::screen::resolvePlayEscape(confirmOpen, overlayOpen, isFullScreen));
}

QVariantMap AppViewModel::playWindowState() const {
    QVariantMap out;
    if (moonlightPlayOpen_ && !moonlightPlayHostId_.isEmpty()) {
        out[QStringLiteral("open")] = true;
        out[QStringLiteral("pcId")] = moonlightPlayHostId_;
        QString pcLabel = moonlightPlayHostId_;
        if (const auto info = model_->moonlight()->rememberedHostInfo(moonlightPlayHostId_);
            info.has_value()) {
            pcLabel = info->name.isEmpty() ? info->ip : info->name;
        }
        out[QStringLiteral("pcLabel")] = pcLabel;
        out[QStringLiteral("appId")] = moonlightPlayAppId_;
        out[QStringLiteral("appKind")] = QStringLiteral("game");
        out[QStringLiteral("appName")] =
            moonlightPlayAppName_.isEmpty() ? pcLabel : moonlightPlayAppName_;

        const auto* session = model_->moonlight()->activeMediaSession();
        const auto phase = model_->moonlight()->sessionPhase(moonlightPlayHostId_);
        const bool isLive = phase.has_value() && (*phase == moonlight::SessionPhase::Streaming ||
                                                  *phase == moonlight::SessionPhase::Faltering);
        const auto* sink = model_->moonlight()->activeMediaVideoSink();
        const bool hasFrame = sink != nullptr && sink->hasFrame();
        const int vidW = hasFrame ? static_cast<int>(sink->videoWidth())
                                  : (session != nullptr ? session->activeAnnounce().width : 0);
        const int vidH = hasFrame ? static_cast<int>(sink->videoHeight())
                                  : (session != nullptr ? session->activeAnnounce().height : 0);
        const int vidFps = session != nullptr ? session->activeAnnounce().fps : 60;
        const bool hdrActive =
            hasFrame ? sink->isHdr10() : (session != nullptr && session->activeAnnounce().hdr10);
        const std::uint32_t decodeUs =
            (session != nullptr && session->mediaCounters() != nullptr)
                ? static_cast<std::uint32_t>(
                      session->mediaCounters()->decode10us.load(std::memory_order_relaxed)) *
                      10U
                : 0U;
        const QString codec = session != nullptr
                                  ? QString::fromStdString(session->activeVideoCodec())
                                  : QStringLiteral("h264");

        out[QStringLiteral("appStarting")] = !isLive || !hasFrame;
        out[QStringLiteral("hasFirstFrame")] = hasFrame;
        out[QStringLiteral("viewerStalled")] =
            phase.has_value() && *phase == moonlight::SessionPhase::Faltering;
        out[QStringLiteral("cannotCapture")] = false;
        out[QStringLiteral("closingApp")] = false;
        out[QStringLiteral("stillRunningTransient")] = false;
        out[QStringLiteral("appStillRunning")] = false;
        out[QStringLiteral("stillRunningAppId")] = QString();
        out[QStringLiteral("stillRunningAppName")] = QString();
        out[QStringLiteral("soundFailedTransient")] = false;
        out[QStringLiteral("soundOffTransient")] = false;
        out[QStringLiteral("applyingSettings")] = false;
        out[QStringLiteral("switchingSettings")] = moonlightSwitchingSettings_;
        out[QStringLiteral("mutedLocally")] = moonlightSoundMuted_;
        out[QStringLiteral("hostSoundSupported")] = true;
        out[QStringLiteral("isSatellite")] = false;
        const QString soundTok =
            moonlightSoundMuted_ ? QStringLiteral("unmute") : QStringLiteral("mute");
        out[QStringLiteral("pillSoundAction")] = soundTok;
        out[QStringLiteral("soundAction")] = soundTok;
        out[QStringLiteral("showCloseApp")] = true;
        out[QStringLiteral("pictureFigures")] = QString::fromStdString(
            dish::screen::formatPictureFigures(vidW, vidH, vidFps, decodeUs));
        out[QStringLiteral("hdrActive")] = hdrActive;

        dish::screen::TelemetryHudInput hudIn{};
        hudIn.width = vidW;
        hudIn.height = vidH;
        hudIn.fps = vidFps;
        hudIn.codec = codec.toStdString();
        hudIn.captureStrategy = "gamestream";
        hudIn.decodeUs = decodeUs;
        hudIn.latencyUs = decodeUs;
        hudIn.audio = moonlightSoundMuted_ ? dish::screen::TelemetryAudioState::Off
                                           : dish::screen::TelemetryAudioState::On;
        const auto hudLines = dish::screen::formatTelemetryHud(hudIn);

        out[QStringLiteral("videoWidth")] = vidW;
        out[QStringLiteral("videoHeight")] = vidH;
        out[QStringLiteral("videoFps")] = vidFps;
        out[QStringLiteral("codec")] = codec;
        out[QStringLiteral("captureStrategy")] = QStringLiteral("gamestream");
        out[QStringLiteral("latencyUs")] = static_cast<qulonglong>(decodeUs);
        out[QStringLiteral("roundTripUs")] = static_cast<qulonglong>(0ULL);
        out[QStringLiteral("decodeUs")] = static_cast<qulonglong>(decodeUs);
        out[QStringLiteral("bitsPerSecond")] = static_cast<qulonglong>(0ULL);
        out[QStringLiteral("hasLossSample")] = false;
        out[QStringLiteral("lossPercent")] = 0.0;
        out[QStringLiteral("audioTelemetryState")] =
            moonlightSoundMuted_ ? QStringLiteral("muted") : QStringLiteral("on");
        out[QStringLiteral("telemetryLine1")] = QString::fromStdString(hudLines.resolutionFps);
        out[QStringLiteral("telemetryLine2")] = QString::fromStdString(hudLines.codecStrategy);
        out[QStringLiteral("telemetryLine3")] = QString::fromStdString(hudLines.latency);
        out[QStringLiteral("telemetryLine4")] = QString::fromStdString(hudLines.bitrateLossAudio);
        out[QStringLiteral("telemetryCompact")] =
            QStringLiteral("%1 · %2").arg(QString::fromStdString(hudLines.resolutionFps),
                                          QString::fromStdString(hudLines.latency));
        out[QStringLiteral("telemetryHudMode")] = uiPrefs_.telemetryHudMode();
        out[QStringLiteral("sessionInputMode")] = sessionInputMode();
        out[QStringLiteral("pointerLocked")] = pointerLocked_;
        out[QStringLiteral("framePacingMode")] = activeFramePacingMode();
        out[QStringLiteral("switchableApps")] = allAppsForPc(moonlightPlayHostId_);
        out[QStringLiteral("canSyncClipboard")] =
            uiPrefs_.clipboardSyncMode() != QLatin1String("off");
        out[QStringLiteral("reconfigureNotice")] = QString();
        out[QStringLiteral("multiStream")] = false;
        out[QStringLiteral("myRole")] = QStringLiteral("admin");
        out[QStringLiteral("myStreamId")] = QString();
        out[QStringLiteral("myInputPolicy")] = QStringLiteral("interactive");
        out[QStringLiteral("myInputPolicyLabel")] =
            models::inputPolicyDisplayLabel(QStringLiteral("interactive"));
        out[QStringLiteral("activeViewerCount")] = 1;
        {
            dish::screen::StreamDiagnosticInput diagIn{};
            diagIn.viewerStalled =
                phase.has_value() && *phase == moonlight::SessionPhase::Faltering;
            const auto diag = dish::screen::classifyStreamDiagnostic(diagIn);
            out[QStringLiteral("diagnosticCode")] =
                QString::fromLatin1(diag.code.data(), static_cast<qsizetype>(diag.code.size()));
            out[QStringLiteral("diagnosticAction")] = static_cast<int>(diag.primaryAction);
        }
        return out;
    }

    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr) {
        out[QStringLiteral("open")] = false;
        return out;
    }
    const auto snap = screen->playWindowSnapshot();
    out[QStringLiteral("open")] = snap.open;
    out[QStringLiteral("pcId")] = snap.pcId;
    QString pcLabel = snap.pcId;
    if (const auto* conn = model_->wifi()->get(snap.pcId); conn != nullptr) {
        pcLabel = conn->server().name.isEmpty() ? conn->server().ip : conn->server().name;
    }
    out[QStringLiteral("pcLabel")] = pcLabel;
    out[QStringLiteral("appId")] = snap.appId;
    out[QStringLiteral("appKind")] = snap.appKind;
    out[QStringLiteral("appName")] = snap.appName;
    out[QStringLiteral("appStarting")] = snap.appStarting;
    out[QStringLiteral("hasFirstFrame")] = snap.hasFirstFrame;
    out[QStringLiteral("viewerStalled")] = snap.viewerStalled;
    out[QStringLiteral("cannotCapture")] = snap.cannotCapture;
    out[QStringLiteral("closingApp")] = snap.closingApp;
    out[QStringLiteral("stillRunningTransient")] = snap.stillRunningTransient;
    out[QStringLiteral("appStillRunning")] = snap.appStillRunning;
    out[QStringLiteral("stillRunningAppId")] = snap.stillRunningAppId;
    out[QStringLiteral("stillRunningAppName")] = snap.stillRunningAppName;
    out[QStringLiteral("soundFailedTransient")] = snap.soundFailedTransient;
    out[QStringLiteral("soundOffTransient")] = snap.soundOffTransient;
    out[QStringLiteral("applyingSettings")] = snap.applyingSettings;
    out[QStringLiteral("switchingSettings")] = snap.switchingSettings;
    out[QStringLiteral("reconfigureNotice")] = snap.reconfigureNotice;
    out[QStringLiteral("mutedLocally")] = snap.mutedLocally || snap.userLocalSoundMuted;
    out[QStringLiteral("userLocalSoundMuted")] = snap.userLocalSoundMuted;
    out[QStringLiteral("hostSoundSupported")] = snap.hostSoundSupported;
    out[QStringLiteral("isSatellite")] = true;
    out[QStringLiteral("audioReceiving")] = snap.audioReceiving;
    out[QStringLiteral("soundPlaying")] = snap.soundPlaying;
    out[QStringLiteral("soundChannels")] = snap.soundChannels;
    const int effChannels = snap.soundChannels > 0 ? snap.soundChannels : 2;
    const int defaultOpusKbps =
        effChannels >= 8 ? 320 : (effChannels >= 6 ? 256 : (effChannels == 1 ? 80 : 128));
    out[QStringLiteral("soundBitrateKbps")] =
        snap.soundBitrateKbps > 0 ? snap.soundBitrateKbps : defaultOpusKbps;
    out[QStringLiteral("soundStrategyActive")] = snap.soundStrategyActive;
    out[QStringLiteral("soundStrategyLockedByHost")] = snap.soundStrategyLockedByHost;
    out[QStringLiteral("hostSoundPeriodMs")] = snap.hostSoundPeriodMs;
    out[QStringLiteral("soundWaitingFrames")] = snap.soundWaitingFrames;
    out[QStringLiteral("soundWantedFrames")] = snap.soundWantedFrames;
    out[QStringLiteral("soundEnginePeriodFrames")] = snap.soundEnginePeriodFrames;
    out[QStringLiteral("soundUsedAudioClient3")] = snap.soundUsedAudioClient3;
    out[QStringLiteral("soundUnderruns")] = snap.soundUnderruns;
    out[QStringLiteral("audioPlace")] = snap.audioPlace;
    out[QStringLiteral("audioCastName")] = snap.audioCastName;
    out[QStringLiteral("audioRoute")] =
        snap.audioRoute == dish::screen::AudioRoute::None
            ? QStringLiteral("none")
            : (snap.audioRoute == dish::screen::AudioRoute::Device ? QStringLiteral("device")
                                                                   : QStringLiteral("picture"));
    const auto menu = dish::screen::derivePlayPillMenu(
        snap.audioRoute, snap.audioOn, snap.hostSoundSupported, /*isFullScreen=*/false,
        snap.appId.toStdString(), snap.appKind.toStdString(), snap.mutedLocally);
    const QString soundTok = pillSoundActionToken(menu.soundAction);
    out[QStringLiteral("pillSoundAction")] = soundTok;
    out[QStringLiteral("soundAction")] = QStringLiteral("audioStream");
    out[QStringLiteral("showCloseApp")] = menu.showCloseApp;
    out[QStringLiteral("pictureFigures")] =
        QString::fromStdString(dish::screen::formatPictureFigures(snap.videoWidth, snap.videoHeight,
                                                                  snap.videoFps, snap.latencyUs));
    out[QStringLiteral("hdrActive")] = snap.hdrActive;

    const auto audioTelemetry = telemetryAudioStateFor(snap);
    dish::screen::TelemetryHudInput hudIn{};
    hudIn.width = snap.videoWidth;
    hudIn.height = snap.videoHeight;
    hudIn.fps = snap.videoFps;
    hudIn.codec = snap.codec.toStdString();
    hudIn.captureStrategy = snap.captureStrategy.toStdString();
    hudIn.latencyUs = snap.latencyUs;
    hudIn.roundTripUs = snap.roundTripUs;
    hudIn.decodeUs = snap.decodeUs;
    hudIn.bitsPerSecond = snap.bitsPerSecond;
    hudIn.hasLossSample = snap.hasLossSample;
    hudIn.lossPercent = snap.lossPercent;
    hudIn.audio = audioTelemetry;
    const auto hudLines = dish::screen::formatTelemetryHud(hudIn);

    out[QStringLiteral("videoWidth")] = snap.videoWidth;
    out[QStringLiteral("videoHeight")] = snap.videoHeight;
    out[QStringLiteral("videoFps")] = snap.videoFps;
    out[QStringLiteral("codec")] = snap.codec;
    out[QStringLiteral("captureStrategy")] = snap.captureStrategy;
    out[QStringLiteral("latencyUs")] = static_cast<qulonglong>(snap.latencyUs);
    out[QStringLiteral("roundTripUs")] = static_cast<qulonglong>(snap.roundTripUs);
    out[QStringLiteral("decodeUs")] = static_cast<qulonglong>(snap.decodeUs);
    out[QStringLiteral("bitsPerSecond")] = static_cast<qulonglong>(snap.bitsPerSecond);
    out[QStringLiteral("hasLossSample")] = snap.hasLossSample;
    out[QStringLiteral("lossPercent")] = snap.lossPercent;
    out[QStringLiteral("audioTelemetryState")] = telemetryAudioToken(audioTelemetry);
    out[QStringLiteral("telemetryLine1")] = QString::fromStdString(hudLines.resolutionFps);
    out[QStringLiteral("telemetryLine2")] = QString::fromStdString(hudLines.codecStrategy);
    out[QStringLiteral("telemetryLine3")] = QString::fromStdString(hudLines.latency);
    out[QStringLiteral("telemetryLine4")] = QString::fromStdString(hudLines.bitrateLossAudio);
    out[QStringLiteral("telemetryCompact")] = QStringLiteral("%1 · %2").arg(
        QString::fromStdString(hudLines.resolutionFps), QString::fromStdString(hudLines.latency));
    out[QStringLiteral("telemetryHudMode")] = uiPrefs_.telemetryHudMode();
    out[QStringLiteral("sessionInputMode")] = sessionInputMode();
    out[QStringLiteral("pointerLocked")] = pointerLocked_;
    out[QStringLiteral("framePacingMode")] = activeFramePacingMode();
    out[QStringLiteral("switchableApps")] = allAppsForPc(snap.pcId);
    out[QStringLiteral("canSyncClipboard")] = uiPrefs_.clipboardSyncMode() != QLatin1String("off");
    out[QStringLiteral("multiStream")] = snap.multiStream;
    out[QStringLiteral("myRole")] = snap.myRole.isEmpty() ? QStringLiteral("admin") : snap.myRole;
    out[QStringLiteral("myStreamId")] = snap.myStreamId;
    out[QStringLiteral("myInputPolicy")] =
        snap.myInputPolicy.isEmpty() ? QStringLiteral("interactive") : snap.myInputPolicy;
    out[QStringLiteral("myInputPolicyLabel")] =
        models::inputPolicyDisplayLabel(out[QStringLiteral("myInputPolicy")].toString());
    out[QStringLiteral("activeViewerCount")] = snap.activeViewerCount;
    {
        dish::screen::StreamDiagnosticInput diagIn{};
        diagIn.cannotCapture = snap.cannotCapture;
        diagIn.viewerStalled = snap.viewerStalled;
        diagIn.lossPercent = snap.hasLossSample ? snap.lossPercent : 0.0;
        const auto diag = dish::screen::classifyStreamDiagnostic(diagIn);
        out[QStringLiteral("diagnosticCode")] =
            QString::fromLatin1(diag.code.data(), static_cast<qsizetype>(diag.code.size()));
        out[QStringLiteral("diagnosticAction")] = static_cast<int>(diag.primaryAction);
    }
    return out;
}

QVariantMap AppViewModel::screenStatsFor(const QString& pcId) const {
    const QVariantMap st = playWindowState();
    if (!pcId.isEmpty() && st.value(QStringLiteral("pcId")).toString() != pcId) { return {}; }
    QVariantMap out;
    for (const char* key : {"videoWidth",
                            "videoHeight",
                            "videoFps",
                            "codec",
                            "captureStrategy",
                            "latencyUs",
                            "roundTripUs",
                            "decodeUs",
                            "bitsPerSecond",
                            "hasLossSample",
                            "lossPercent",
                            "audioTelemetryState",
                            "telemetryLine1",
                            "telemetryLine2",
                            "telemetryLine3",
                            "telemetryLine4",
                            "telemetryCompact",
                            "pictureFigures",
                            "soundPlaying",
                            "soundChannels",
                            "soundBitrateKbps",
                            "soundStrategyActive",
                            "soundWaitingFrames",
                            "soundWantedFrames",
                            "soundEnginePeriodFrames",
                            "soundUsedAudioClient3",
                            "soundUnderruns",
                            "hdrActive"}) {
        const QString k = QString::fromLatin1(key);
        out[k] = st.value(k);
    }
    return out;
}

void AppViewModel::onMoonlightStatsTick() {
    if (!moonlightPlayOpen_ || moonlightPlayHostId_.isEmpty()) {
        reconcileMoonlightStatsTimer();
        return;
    }
    const auto* sink = model_->moonlight()->activeMediaVideoSink();
    const bool hasFrame = sink != nullptr && sink->hasFrame();
    if (hasFrame && !moonlightHadFirstFrame_) {
        moonlightHadFirstFrame_ = true;
        // Clear appStarting on the first decoded Moonlight video frame.
        emit screenStateChanged();
    }
    emit screenStatsChanged();
}

void AppViewModel::reconcileMoonlightStatsTimer() {
    if (moonlightStatsTimer_ == nullptr) { return; }
    if (moonlightPlayOpen_) {
        if (!moonlightStatsTimer_->isActive()) { moonlightStatsTimer_->start(); }
    } else if (moonlightStatsTimer_->isActive()) {
        moonlightStatsTimer_->stop();
    }
}

QVariantList AppViewModel::playCards() const {
    QVariantList out;
    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr) { return out; }

    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        const QString pcId = QString::fromStdString(r.id);
        if (!screen->isVisibleInSession(pcId)) { continue; }
        const auto* conn = model_->wifi()->get(pcId);
        const auto snap = screen->snapshotFor(pcId);
        const auto linkStatus = pcLinkStatusFor(r);
        const auto grant = screenGrantInputFor(conn);
        const auto stIn = screenStateInputFor(snap);
        const auto decision = dish::screen::derivePlayCard(
            linkStatus, grant, stIn, snap.pendingAppId.has_value(), /*isTv=*/false);

        const QList<models::ScreenAppDto>& appsSrc =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        const QString currentAppId = snap.hasLiveState && snap.liveState.app.has_value()
                                         ? snap.liveState.app->id
                                         : QString();
        const QString closingAppId = snap.closingApp ? snap.closingAppId : QString();
        const QString stillRunningAppId = snap.appStillRunning ? snap.stillRunningAppId : QString();

        reducer::PlayMenuState menuState;
        menuState.fix = playMenuFixOf(decision.fix);
        const bool picElsewhere = stIn.videoOn == dish::screen::PlaceKind::Cast ||
                                  stIn.videoOn == dish::screen::PlaceKind::Other;
        menuState.pictureElsewhere =
            picElsewhere && linkStatus == dish::screen::PcLinkStatus::Connected && grant.granted;
        menuState.faltering = linkStatus == dish::screen::PcLinkStatus::Faltering;
        menuState.showSoundHere = decision.showSoundHere;
        menuState.soundHereEnabled = decision.soundHereEnabled;
        menuState.soundOff = decision.soundOff;
        menuState.hostSoundSupported = grant.hostSoundSupported;
        menuState.showStop = decision.showStop;
        menuState.stopEnabled = decision.stopEnabled;

        QVariantList menuItems;
        for (const auto& mi : reducer::derivePlayContextMenu(menuState)) {
            QVariantMap row;
            row[QStringLiteral("id")] = playContextActionToken(mi.action);
            row[QStringLiteral("group")] = static_cast<int>(mi.group);
            row[QStringLiteral("destructive")] = mi.destructive;
            menuItems.append(row);
        }

        QVariantMap card;
        card[QStringLiteral("id")] = pcId;
        card[QStringLiteral("label")] = QString::fromStdString(r.label);
        card[QStringLiteral("ip")] = QString::fromStdString(r.ip);
        card[QStringLiteral("udpPort")] = r.udpPort;
        card[QStringLiteral("status")] = cardStatusToken(decision.status);
        card[QStringLiteral("mark")] = cardMarkToken(decision.mark);
        card[QStringLiteral("tone")] = cardToneToken(decision.tone);
        card[QStringLiteral("fix")] = cardFixToken(decision.fix);
        card[QStringLiteral("castTargetName")] = QString::fromStdString(decision.castTargetName);
        card[QStringLiteral("tilesEnabled")] = decision.tilesEnabled;
        card[QStringLiteral("showSoundHere")] = decision.showSoundHere;
        card[QStringLiteral("soundHereOn")] = decision.soundHereOn;
        card[QStringLiteral("soundHereEnabled")] = decision.soundHereEnabled;
        card[QStringLiteral("soundNotSupported")] = decision.soundNotSupported;
        card[QStringLiteral("soundOff")] = decision.soundOff;
        card[QStringLiteral("showStop")] = decision.showStop;
        card[QStringLiteral("stopEnabled")] = decision.stopEnabled;
        card[QStringLiteral("pictureSelectedApp")] = decision.pictureSelectedApp;
        card[QStringLiteral("currentAppId")] = currentAppId;
        card[QStringLiteral("videoOn")] =
            snap.hasLiveState ? snap.liveState.video.on : QStringLiteral("none");
        card[QStringLiteral("audioOn")] =
            snap.hasLiveState ? snap.liveState.audio.on : QStringLiteral("none");
        card[QStringLiteral("audioRoute")] =
            snap.hasLiveState ? snap.liveState.audio.route : QStringLiteral("picture");
        card[QStringLiteral("castingLive")] =
            snap.hasLiveState && snap.liveState.video.on == QLatin1String("cast");
        card[QStringLiteral("castTargetId")] =
            snap.hasLiveState ? snap.liveState.video.target : QString();
        card[QStringLiteral("overlayMode")] = snap.tvOverlayMode;
        const QVariantMap dest = playDestinationFor(pcId);
        card[QStringLiteral("playDestinationKind")] = dest.value(QStringLiteral("kind"));
        card[QStringLiteral("playDestinationTargetId")] = dest.value(QStringLiteral("targetId"));
        card[QStringLiteral("playDestinationLabel")] = dest.value(QStringLiteral("label"));
        card[QStringLiteral("activeControllerCount")] = hostBoundSlotCount(pcId);
        card[QStringLiteral("maxControllers")] = hostSlotCapacityFor(pcId);
        card[QStringLiteral("multiStream")] = snap.hasLiveState && snap.liveState.multiStream;
        card[QStringLiteral("activeViewerCount")] =
            snap.hasLiveState ? std::max<int>(1, static_cast<int>(snap.liveState.streams.size()))
                              : 0;
        card[QStringLiteral("myRole")] = snap.hasLiveState ? snap.liveState.myRole : QString();
        QString otherViewerName;
        if (snap.hasLiveState) {
            for (const auto& s : snap.liveState.streams) {
                if (!s.isSelf && !s.deviceName.isEmpty()) {
                    otherViewerName = s.deviceName;
                    break;
                }
            }
        }
        card[QStringLiteral("otherActiveViewerName")] = otherViewerName;
        card[QStringLiteral("protocolKind")] = QStringLiteral("satellite");
        card[QStringLiteral("vendorToken")] = QStringLiteral("satellite");
        card[QStringLiteral("vendorDisplayName")] = QStringLiteral("Dish Satellite");
        card[QStringLiteral("canWake")] = canWakePc(pcId);
        card[QStringLiteral("apps")] = buildAppRows(
            pcId, appsSrc, currentAppId, decision.pictureSelectedApp, closingAppId,
            stillRunningAppId, perGameStreamSettingsStore_.customizedAppIdsForPc(pcId));
        card[QStringLiteral("contextMenuItems")] = menuItems;
        out.append(card);
    }

    // D-98: Promote paired/discovered Sunshine, Apollo, Vibepollo, Wolf, and
    // Punktfunk hosts to first-class Play Cards on Home (deduplicated against
    // Satellite PCs sharing the same LAN IP or MAC address).
    QSet<QString> satIps;
    QSet<QString> satMacs;
    for (const auto& r : satRows) {
        if (!r.ip.empty()) { satIps.insert(QString::fromStdString(r.ip)); }
        const QString mac = macAddressForPc(QString::fromStdString(r.id)).toUpper();
        if (!mac.isEmpty()) { satMacs.insert(mac); }
    }
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (!row.paired) { continue; }
        const QString mac = row.macAddress.toUpper();
        if ((!row.ip.isEmpty() && satIps.contains(row.ip)) ||
            (!mac.isEmpty() && satMacs.contains(mac))) {
            continue;
        }
        const QString sessionToken = moonlightSessionState(row.id, QString());
        const bool isLive = isMoonlightRowLive(sessionToken, row);
        const auto vendorEnum =
            dish::moonlight::parseVendorWireToken(row.vendorToken.toStdString());
        const QString vendorDisplay =
            QString::fromUtf8(dish::moonlight::vendorDisplayName(vendorEnum).data());

        // Populate Home PlayCard tiles strictly from real cached Moonlight app IDs
        // (never synthesizing an invalid appId like "desktop" that Sunshine rejects).
        QVariantList appRows;
        const QSet<QString> customApps = perGameStreamSettingsStore_.customizedAppIdsForPc(row.id);
        QList<net::MoonlightApp> cached = moonlightAppsByHost_.value(row.id);
        if (cached.isEmpty()) { cached = model_->moonlight()->cachedAppsForHost(row.id); }
        const auto hostInfo = model_->moonlight()->rememberedHostInfo(row.id);
        const QString preferredAppId = hostInfo.has_value() ? hostInfo->lastAppId : QString();
        auto makeMoonlightTile = [&](const QString& id, const QString& title, bool hdr) {
            const bool isDesk = title.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
            const bool isRunningHere =
                isLive && ((moonlightPlayOpen_ && moonlightPlayHostId_ == row.id &&
                            moonlightPlayAppId_ == id) ||
                           (!preferredAppId.isEmpty() && preferredAppId == id));
            QVariantMap appRow;
            appRow[QStringLiteral("id")] = id;
            appRow[QStringLiteral("name")] = title.isEmpty() ? id : title;
            appRow[QStringLiteral("kind")] =
                isDesk ? QStringLiteral("desktop") : QStringLiteral("game");
            appRow[QStringLiteral("glyph")] =
                appGlyphFor(id, isDesk ? QStringLiteral("desktop") : QStringLiteral("game"));
            appRow[QStringLiteral("running")] = isRunningHere;
            appRow[QStringLiteral("selected")] = isRunningHere;
            appRow[QStringLiteral("closing")] = false;
            appRow[QStringLiteral("stillRunning")] = false;
            appRow[QStringLiteral("closable")] = isRunningHere && !isDesk;
            appRow[QStringLiteral("isDesktop")] = isDesk;
            appRow[QStringLiteral("hasArt")] = true;
            appRow[QStringLiteral("artCoverUrl")] =
                buildArtProviderUrl(row.id, QStringLiteral("cover"), id, QString());
            appRow[QStringLiteral("hdrSupported")] = hdr;
            appRow[QStringLiteral("hasCustomSettings")] = customApps.contains(id);
            appRow[QStringLiteral("fallbackMonogram")] = QString::fromStdString(
                dish::library::deterministicFallbackMonogram(title.toStdString()));
            appRow[QStringLiteral("fallbackAccentIndex")] =
                dish::library::deterministicFallbackAccentIndex(id.toStdString());
            return appRow;
        };

        if (!cached.isEmpty()) {
            // Put active / last-launched app first, followed by remaining cached apps.
            for (const auto& a : cached) {
                if (!preferredAppId.isEmpty() && a.id == preferredAppId) {
                    appRows.append(makeMoonlightTile(a.id, a.title, a.hdrSupported));
                    break;
                }
            }
            for (const auto& a : cached) {
                if (!preferredAppId.isEmpty() && a.id == preferredAppId) { continue; }
                appRows.append(makeMoonlightTile(a.id, a.title, a.hdrSupported));
            }
        } else if (hostInfo.has_value() && !hostInfo->lastAppId.isEmpty()) {
            appRows.append(makeMoonlightTile(
                hostInfo->lastAppId,
                hostInfo->lastAppName.isEmpty() ? hostInfo->lastAppId : hostInfo->lastAppName,
                false));
        }

        QVariantMap card;
        card[QStringLiteral("id")] = row.id;
        card[QStringLiteral("label")] = row.name.isEmpty() ? row.ip : row.name;
        card[QStringLiteral("ip")] = row.ip;
        card[QStringLiteral("udpPort")] = 47989;
        card[QStringLiteral("protocolKind")] = QStringLiteral("moonlight");
        card[QStringLiteral("vendorToken")] =
            row.vendorToken.isEmpty() ? QStringLiteral("sunshine") : row.vendorToken;
        card[QStringLiteral("vendorDisplayName")] = vendorDisplay;
        card[QStringLiteral("status")] =
            isLive ? QStringLiteral("showingHere")
                   : (row.discovered ? QStringLiteral("ready") : QStringLiteral("offline"));
        card[QStringLiteral("mark")] =
            isLive ? QStringLiteral("live")
                   : (row.discovered ? QStringLiteral("ready") : QStringLiteral("offline"));
        card[QStringLiteral("tone")] =
            isLive ? QStringLiteral("success")
                   : (row.discovered ? QStringLiteral("primary") : QStringLiteral("muted"));
        card[QStringLiteral("fix")] = QString();
        card[QStringLiteral("castTargetName")] = QString();
        card[QStringLiteral("tilesEnabled")] = true;
        card[QStringLiteral("showSoundHere")] = false;
        card[QStringLiteral("soundHereOn")] = false;
        card[QStringLiteral("soundHereEnabled")] = false;
        card[QStringLiteral("soundNotSupported")] = false;
        card[QStringLiteral("soundOff")] = false;
        card[QStringLiteral("showStop")] = isLive;
        card[QStringLiteral("stopEnabled")] = isLive;
        card[QStringLiteral("pictureSelectedApp")] = isLive;
        card[QStringLiteral("currentAppId")] = isLive ? row.appName : QString();
        card[QStringLiteral("videoOn")] = isLive ? QStringLiteral("self") : QStringLiteral("none");
        card[QStringLiteral("castingLive")] = false;
        card[QStringLiteral("playDestinationKind")] = QStringLiteral("this_device");
        card[QStringLiteral("playDestinationTargetId")] = QString();
        card[QStringLiteral("playDestinationLabel")] = tr("This PC");
        card[QStringLiteral("activeControllerCount")] = hostBoundSlotCount(row.id);
        card[QStringLiteral("maxControllers")] = hostSlotCapacityFor(row.id);
        card[QStringLiteral("multiStream")] = false;
        card[QStringLiteral("canWake")] = canWakePc(row.id);
        card[QStringLiteral("apps")] = appRows;
        card[QStringLiteral("contextMenuItems")] = QVariantList{};
        out.append(card);
    }
    return out;
}

QVariantMap AppViewModel::pcScreenDetail(const QString& pcId) const {
    QVariantMap out;
    out[QStringLiteral("visible")] = false;
    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr || pcId.isEmpty() || isMoonlightHost(pcId)) { return out; }

    const auto satRows = model_->connections()->connections().value();
    const composer::ConnectionRow* matched = nullptr;
    for (const auto& r : satRows) {
        if (QString::fromStdString(r.id) == pcId) {
            matched = &r;
            break;
        }
    }
    if (matched == nullptr || matched->live == reducer::UiLinkState::Found ||
        !model_->wifi()->hasPersistedPairing(pcId)) {
        return out;
    }

    const auto* conn = model_->wifi()->get(pcId);
    const auto snap = screen->snapshotFor(pcId);
    const auto linkStatus = pcLinkStatusFor(*matched);
    const auto grant = screenGrantInputFor(conn);
    const auto stIn = screenStateInputFor(snap);
    const auto cardDec = dish::screen::derivePlayCard(
        linkStatus, grant, stIn, snap.pendingAppId.has_value(), /*isTv=*/false);
    const auto secDec =
        dish::screen::deriveScreenSection(linkStatus, grant, !snap.rememberedApps.isEmpty(),
                                          snap.pendingAppId.has_value(), cardDec.status);

    const QList<models::ScreenAppDto>& appsSrc = snap.hasLiveState && !snap.liveState.apps.isEmpty()
                                                     ? snap.liveState.apps
                                                     : snap.rememberedApps;
    const QString currentAppId =
        snap.hasLiveState && snap.liveState.app.has_value() ? snap.liveState.app->id : QString();
    const QString closingAppId = snap.closingApp ? snap.closingAppId : QString();
    const QString stillRunningAppId = snap.appStillRunning ? snap.stillRunningAppId : QString();

    QVariantList targets;
    targets.reserve(snap.castTargets.size());
    for (const auto& t : snap.castTargets) {
        QVariantMap row;
        row[QStringLiteral("id")] = t.id;
        row[QStringLiteral("kind")] = t.kind;
        row[QStringLiteral("name")] = t.name;
        row[QStringLiteral("model")] = t.model;
        targets.append(row);
    }

    const auto playSnap = screen->playWindowSnapshot();
    const bool showingHere = playSnap.open && playSnap.pcId == pcId;

    out[QStringLiteral("visible")] = true;
    out[QStringLiteral("sectionState")] = screenSectionStateToken(secDec.state);
    out[QStringLiteral("showFullControls")] = secDec.showFullControls;
    out[QStringLiteral("showRememberedApps")] = secDec.showRememberedApps;
    out[QStringLiteral("showPendingStart")] = secDec.showPendingStart;
    out[QStringLiteral("showStatusUnderAllowed")] = secDec.showStatusUnderAllowed;
    out[QStringLiteral("cardStatus")] = cardStatusToken(cardDec.status);
    out[QStringLiteral("cardMark")] = cardMarkToken(cardDec.mark);
    out[QStringLiteral("cardTone")] = cardToneToken(cardDec.tone);
    out[QStringLiteral("castTargetName")] =
        snap.hasLiveState ? snap.liveState.video.name : QString();
    out[QStringLiteral("castTargetId")] =
        snap.hasLiveState ? snap.liveState.video.target : QString();
    out[QStringLiteral("castSentBy")] = snap.hasLiveState ? snap.liveState.video.sentBy : QString();
    out[QStringLiteral("videoOn")] =
        snap.hasLiveState ? snap.liveState.video.on : QStringLiteral("none");
    out[QStringLiteral("audioOn")] =
        snap.hasLiveState ? snap.liveState.audio.on : QStringLiteral("none");
    out[QStringLiteral("audioRoute")] =
        snap.hasLiveState ? snap.liveState.audio.route : QStringLiteral("picture");
    out[QStringLiteral("hostSoundSupported")] = grant.hostSoundSupported;
    out[QStringLiteral("showingHere")] = showingHere;
    out[QStringLiteral("pictureFigures")] =
        showingHere
            ? QString::fromStdString(dish::screen::formatPictureFigures(
                  playSnap.videoWidth, playSnap.videoHeight, playSnap.videoFps, playSnap.latencyUs))
            : QString();
    const auto pipelineDec = dish::screen::deriveHostPipeline(
        hostPipelineInputFor(conn, snap, grant.hostSoundSupported));
    out[QStringLiteral("hostPipelineVisible")] = pipelineDec.visible;
    out[QStringLiteral("hostPipelineDisplay")] = pipelineDisplayToken(pipelineDec.displayKind);
    out[QStringLiteral("hostPipelineHdr")] = pipelineDynamicRangeToken(pipelineDec.dynamicRange);
    out[QStringLiteral("hostPipelineSound")] = pipelineSoundToken(pipelineDec.soundKind);
    out[QStringLiteral("hostPipelineSoftwareEncoder")] = pipelineDec.softwareEncoder;
    out[QStringLiteral("apps")] =
        buildAppRows(pcId, appsSrc, currentAppId, cardDec.pictureSelectedApp, closingAppId,
                     stillRunningAppId, perGameStreamSettingsStore_.customizedAppIdsForPc(pcId));
    out[QStringLiteral("castTargets")] = targets;
    out[QStringLiteral("castSearching")] = snap.castTargetsSearching;
    return out;
}

void AppViewModel::playScreenApp(const QString& pcId, const QString& appId) {
    if (isMoonlightHost(pcId)) {
        // Concurrent Sat/ML guard: stop active Satellite picture AND non-pinned
        // Satellite audio cleanly before launching Moonlight media.
        if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
            if (screen->playWindowOpen()) { screen->closePlayWindow(); }
            if (!screen->soundAlonePcId().isEmpty()) { screen->stopBackgroundSound(); }
        }
        void* hwnd = model_->screenCoordinator() != nullptr
                         ? model_->screenCoordinator()->targetPlayWindow()
                         : nullptr;
        cachedDisplayProbe_ = source::screen::probeTargetDisplay(hwnd);
        liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
        const auto resolved = resolveStreamSettingsFor(pcId, appId, cachedDisplayProbe_, false);
        activeLiveResolved_ = resolved;
        hasActiveLiveResolved_ = true;
        if (resolved.sessionMode == "desktop" || resolved.sessionMode == "game") {
            setSessionInputMode(QString::fromStdString(resolved.sessionMode));
        }

        const net::MoonlightStreamOptions opts = buildMoonlightStreamOptions(pcId, resolved);

        QString appTitle;
        QList<net::MoonlightApp> apps = moonlightAppsByHost_.value(pcId);
        if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
        for (const auto& a : apps) {
            if (a.id == appId) {
                appTitle = a.title;
                break;
            }
        }
        if (appTitle.isEmpty()) { appTitle = model_->moonlight()->runningAppName(pcId); }
        if (appTitle.isEmpty()) { appTitle = appId; }

        moonlightPlayOpen_ = true;
        moonlightHadFirstFrame_ = false;
        moonlightSwitchingSettings_ = false;
        moonlightPlayHostId_ = pcId;
        moonlightPlayAppId_ = appId;
        moonlightPlayAppName_ = std::move(appTitle);
        moonlightSoundMuted_ = false;
        mlAbsButtons_ = 0U;

        model_->moonlight()->connectHostWithOptions(pcId, appId, opts);
        reconcileMoonlightStatsTimer();
        reconcileGamepadUiPoll();
        emit screenStateChanged();
        emit raisePlayWindowRequested();
        return;
    }
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        const auto dest = playDestinations_.value(pcId);
        if (dest.kind == QLatin1String("cast") && !dest.targetId.isEmpty()) {
            screen->playAppOnCast(pcId, appId, dest.targetId);
        } else {
            screen->playApp(pcId, appId);
        }
    }
}

void AppViewModel::showScreenHere(const QString& pcId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) { screen->showHere(pcId); }
}

void AppViewModel::showScreenOnCast(const QString& pcId, const QString& targetId) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->showOnCast(pcId, targetId);
    }
}

void AppViewModel::stopScreenPicture(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        if (moonlightPlayHostId_ == pcId) {
            moonlightPlayOpen_ = false;
            moonlightHadFirstFrame_ = false;
            moonlightPlayHostId_.clear();
            reconcileMoonlightStatsTimer();
            reconcileGamepadUiPoll();
            emit screenStateChanged();
        }
        disconnectMoonlightHost(pcId);
        return;
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->stopPicture(pcId);
    }
}

void AppViewModel::closePlayWindow() {
    liveSessionOverrides_ = dish::screen::StreamSettingsOverrides{};
    hasActiveLiveResolved_ = false;
    moonlightSwitchingSettings_ = false;
    if (moonlightPlayOpen_) {
        const QString hostId = moonlightPlayHostId_;
        moonlightPlayOpen_ = false;
        moonlightHadFirstFrame_ = false;
        moonlightPlayHostId_.clear();
        moonlightPlayAppId_.clear();
        moonlightPlayAppName_.clear();
        if (!hostId.isEmpty()) { model_->moonlight()->disconnectHost(hostId); }
        reconcileMoonlightStatsTimer();
        reconcileGamepadUiPoll();
        emit screenStateChanged();
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->closePlayWindow();
    }
}

void AppViewModel::setScreenSoundHere(const QString& pcId, bool on) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = !on;
        model_->moonlight()->setActiveMediaSoundEnabled(on);
        emit screenStateChanged();
        return;
    }
    if (on && moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setSoundHere(pcId, on);
    }
}

void AppViewModel::setScreenSoundWithScreen(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = false;
        model_->moonlight()->setActiveMediaSoundEnabled(true);
        emit screenStateChanged();
        return;
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setSoundWithScreen(pcId);
    }
}

void AppViewModel::setScreenSoundOff(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = true;
        model_->moonlight()->setActiveMediaSoundEnabled(false);
        emit screenStateChanged();
        return;
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setSoundOff(pcId);
    }
}

void AppViewModel::setScreenSoundLocalMuted(const QString& pcId, bool muted) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = muted;
        model_->moonlight()->setActiveMediaSoundEnabled(!muted);
        emit screenStateChanged();
        return;
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setLocalSoundMuted(pcId, muted);
    }
}

void AppViewModel::closeScreenApp(const QString& pcId, const QString& appId, bool force) {
    if (isMoonlightHost(pcId)) {
        closePlayWindow();
        model_->moonlight()->cancelHostApp(pcId);
        return;
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->closeApp(pcId, appId, force);
    }
}

void AppViewModel::forceCloseScreenApp(const QString& pcId, const QString& appId) {
    closeScreenApp(pcId, appId, /*force=*/true);
}

void AppViewModel::dismissStillRunningBanner(const QString& pcId) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->dismissStillRunningBanner(pcId);
    }
}

void AppViewModel::cancelPendingScreenPlay(const QString& pcId) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->cancelPendingPlay(pcId);
    }
}

void AppViewModel::setScreenTargetPickerOpen(const QString& pcId, bool open) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setTargetPickerOpen(pcId, open);
    }
}

void AppViewModel::setPlayWindowState(bool visible, bool minimized) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setPlayWindowState(visible, minimized);
    }
}

void AppViewModel::prepareQuitStopScreen() {
    auto* screen = model_->screenCoordinator();
    if (screen == nullptr) {
        emit quitScreenStopFinished();
        return;
    }
    QPointer<AppViewModel> self(this);
    screen->shutdownForQuit([self] {
        if (self != nullptr) { emit self->quitScreenStopFinished(); }
    });
}

QVariantMap AppViewModel::playDestinationFor(const QString& pcId) const {
    QVariantMap out;
    if (pcId.isEmpty() || isMoonlightHost(pcId)) {
        out[QStringLiteral("kind")] = QStringLiteral("this_device");
        out[QStringLiteral("targetId")] = QString();
        out[QStringLiteral("label")] = tr("This PC");
        out[QStringLiteral("isNativeDish")] = false;
        return out;
    }
    const auto it = playDestinations_.constFind(pcId);
    if (it != playDestinations_.constEnd() && it->kind == QLatin1String("cast") &&
        !it->targetId.isEmpty()) {
        out[QStringLiteral("kind")] = QStringLiteral("cast");
        out[QStringLiteral("targetId")] = it->targetId;
        out[QStringLiteral("label")] = it->label.isEmpty() ? it->targetId : it->label;
        out[QStringLiteral("isNativeDish")] = false;
        if (const auto* screen = model_->screenCoordinator(); screen != nullptr) {
            const auto snap = screen->snapshotFor(pcId);
            for (const auto& t : snap.castTargets) {
                if (t.id == it->targetId) {
                    out[QStringLiteral("label")] = t.name.isEmpty() ? t.id : t.name;
                    out[QStringLiteral("isNativeDish")] = t.nativeDish;
                    break;
                }
            }
        }
        return out;
    }
    out[QStringLiteral("kind")] = QStringLiteral("this_device");
    out[QStringLiteral("targetId")] = QString();
    out[QStringLiteral("label")] = tr("This PC");
    out[QStringLiteral("isNativeDish")] = false;
    return out;
}

void AppViewModel::setPlayDestination(const QString& pcId, const QString& kind,
                                      const QString& targetId, const QString& label) {
    if (pcId.isEmpty()) { return; }
    if (kind == QLatin1String("cast") && !targetId.isEmpty() && !isMoonlightHost(pcId)) {
        playDestinations_.insert(pcId, PlayDestinationChoice{QStringLiteral("cast"), targetId,
                                                             label.isEmpty() ? targetId : label});
    } else {
        playDestinations_.remove(pcId);
    }
    emit playDestinationChanged(pcId);
    emit screenStateChanged();
}

QVariantList AppViewModel::dedupedCastTargetsFor(const QString& pcId) const {
    QVariantList out;
    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr || pcId.isEmpty() || isMoonlightHost(pcId)) { return out; }
    const auto snap = screen->snapshotFor(pcId);

    // Deduplicate Dish on TV (nativeDish = true) over Chromecast when both
    // advertise the same LAN IP or normalized name.
    QList<models::CastTargetDto> nativeTargets;
    QList<models::CastTargetDto> castTargets;
    for (const auto& t : snap.castTargets) {
        if (t.nativeDish || t.kind == QLatin1String("dish_tv")) {
            nativeTargets.append(t);
        } else {
            castTargets.append(t);
        }
    }

    QSet<QString> claimedIps;
    QSet<QString> claimedNames;
    for (const auto& t : nativeTargets) {
        if (!t.ip.isEmpty()) { claimedIps.insert(t.ip.trimmed().toLower()); }
        if (!t.name.isEmpty()) { claimedNames.insert(t.name.trimmed().toLower()); }
        QVariantMap row;
        row[QStringLiteral("id")] = t.id;
        row[QStringLiteral("kind")] = QStringLiteral("dish_tv");
        row[QStringLiteral("name")] = t.name.isEmpty() ? t.id : t.name;
        row[QStringLiteral("model")] = t.model;
        row[QStringLiteral("nativeDish")] = true;
        row[QStringLiteral("capabilityTier")] = t.capabilityTier;
        out.append(row);
    }
    for (const auto& t : castTargets) {
        const QString ipKey = t.ip.trimmed().toLower();
        const QString nameKey = t.name.trimmed().toLower();
        if ((!ipKey.isEmpty() && claimedIps.contains(ipKey)) ||
            (!nameKey.isEmpty() && claimedNames.contains(nameKey))) {
            continue;
        }
        QVariantMap row;
        row[QStringLiteral("id")] = t.id;
        row[QStringLiteral("kind")] = t.kind.isEmpty() ? QStringLiteral("chromecast") : t.kind;
        row[QStringLiteral("name")] = t.name.isEmpty() ? t.id : t.name;
        row[QStringLiteral("model")] = t.model;
        row[QStringLiteral("nativeDish")] = false;
        row[QStringLiteral("capabilityTier")] = t.capabilityTier;
        out.append(row);
    }
    return out;
}

void AppViewModel::setTvOverlayMode(const QString& pcId, const QString& mode) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setTvOverlayMode(pcId, mode);
    }
}

void AppViewModel::pullCastStreamHere(const QString& pcId) { showScreenHere(pcId); }

void AppViewModel::moveScreenToDestination(const QString& pcId, const QString& kind,
                                           const QString& targetId) {
    if (pcId.isEmpty() || isMoonlightHost(pcId)) { return; }
    if (kind == QLatin1String("cast") && !targetId.isEmpty()) {
        setPlayDestination(pcId, QStringLiteral("cast"), targetId);
        showScreenOnCast(pcId, targetId);
    } else {
        setPlayDestination(pcId, QStringLiteral("this_device"));
        showScreenHere(pcId);
    }
}

QVariantMap AppViewModel::multiStreamInfoFor(const QString& pcId) const {
    QVariantMap out;
    out[QStringLiteral("supported")] = false;
    out[QStringLiteral("activeStreams")] = 0;
    out[QStringLiteral("maxStreams")] = 1;
    out[QStringLiteral("supportsVirtualDisplays")] = false;
    out[QStringLiteral("myRole")] = QStringLiteral("admin");
    out[QStringLiteral("myStreamId")] = QString();
    out[QStringLiteral("myInputPolicy")] = QStringLiteral("interactive");
    out[QStringLiteral("myInputPolicyLabel")] =
        models::inputPolicyDisplayLabel(QStringLiteral("interactive"));
    out[QStringLiteral("displays")] = QVariantList{};
    out[QStringLiteral("streams")] = QVariantList{};
    out[QStringLiteral("roster")] = QVariantList{};
    out[QStringLiteral("otherActiveViewerName")] = QString();
    out[QStringLiteral("otherActiveStreamId")] = QString();

    const auto* screen = model_->screenCoordinator();
    if (screen == nullptr || pcId.isEmpty() || isMoonlightHost(pcId)) { return out; }
    const auto snap = screen->snapshotFor(pcId);
    const bool v8 = screen->speaksMultiStreamV8(pcId);
    out[QStringLiteral("supported")] = v8;
    if (!snap.hasLiveState) { return out; }

    const auto& st = snap.liveState;
    if (st.capacity.has_value()) {
        out[QStringLiteral("activeStreams")] = st.capacity->activeStreams;
        out[QStringLiteral("maxStreams")] = st.capacity->maxStreams;
        out[QStringLiteral("supportsVirtualDisplays")] = st.capacity->supportsVirtualDisplays;
    } else {
        out[QStringLiteral("activeStreams")] = static_cast<int>(st.streams.size());
    }
    const QString role = st.myRole.isEmpty() ? QStringLiteral("admin") : st.myRole;
    const QString policy =
        st.myInputPolicy.isEmpty() ? QStringLiteral("interactive") : st.myInputPolicy;
    out[QStringLiteral("myRole")] = role;
    out[QStringLiteral("myStreamId")] = st.myStreamId;
    out[QStringLiteral("myInputPolicy")] = policy;
    out[QStringLiteral("myInputPolicyLabel")] = models::inputPolicyDisplayLabel(policy);

    QVariantList displays;
    for (const auto& d : st.displays) {
        QVariantMap m;
        m[QStringLiteral("id")] = d.id;
        m[QStringLiteral("label")] = d.label;
        m[QStringLiteral("width")] = d.width;
        m[QStringLiteral("height")] = d.height;
        m[QStringLiteral("refreshHz")] = d.refreshHz;
        m[QStringLiteral("hdr10")] = d.hdr10;
        m[QStringLiteral("primary")] = d.primary;
        m[QStringLiteral("isVirtual")] = d.isVirtual;
        m[QStringLiteral("ownerDeviceId")] = d.ownerDeviceId;
        m[QStringLiteral("ownerStreamId")] = d.ownerStreamId;
        displays.append(m);
    }
    out[QStringLiteral("displays")] = displays;

    QVariantList streams;
    QString otherName;
    QString otherStreamId;
    for (const auto& s : st.streams) {
        QVariantMap m;
        m[QStringLiteral("streamId")] = s.streamId;
        m[QStringLiteral("deviceId")] = s.deviceId;
        m[QStringLiteral("deviceName")] = s.deviceName;
        m[QStringLiteral("role")] = s.role;
        m[QStringLiteral("displayId")] = s.displayId;
        m[QStringLiteral("displayLabel")] = s.displayLabel;
        m[QStringLiteral("isVirtualDisplay")] = s.isVirtualDisplay;
        m[QStringLiteral("inputPolicy")] = s.inputPolicy;
        m[QStringLiteral("inputPolicyLabel")] = models::inputPolicyDisplayLabel(s.inputPolicy);
        m[QStringLiteral("audioRoute")] = s.audioRoute;
        m[QStringLiteral("isSelf")] = s.isSelf;
        m[QStringLiteral("appId")] = s.appId;
        m[QStringLiteral("appName")] = s.appName;
        streams.append(m);
        if (!s.isSelf && otherName.isEmpty()) {
            otherName = s.deviceName.isEmpty() ? tr("Another device") : s.deviceName;
            otherStreamId = s.streamId;
        }
    }
    out[QStringLiteral("streams")] = streams;
    out[QStringLiteral("otherActiveViewerName")] = otherName;
    out[QStringLiteral("otherActiveStreamId")] = otherStreamId;

    // Privacy isolation: Guest devices only see themselves; Admin sees full roster.
    const bool isAdmin = (role == QLatin1String("admin"));
    QVariantList roster;
    for (const auto& r : st.roster) {
        if (!isAdmin && !r.isSelf) { continue; }
        QVariantMap m;
        m[QStringLiteral("deviceId")] = r.deviceId;
        m[QStringLiteral("deviceName")] = r.deviceName;
        m[QStringLiteral("role")] = r.role;
        m[QStringLiteral("streamId")] = r.streamId;
        m[QStringLiteral("inputPolicy")] = r.inputPolicy;
        m[QStringLiteral("inputPolicyLabel")] = models::inputPolicyDisplayLabel(r.inputPolicy);
        m[QStringLiteral("inputPaused")] = r.inputPaused;
        m[QStringLiteral("isSelf")] = r.isSelf;
        m[QStringLiteral("controllersBound")] = r.controllersBound;
        roster.append(m);
    }
    out[QStringLiteral("roster")] = roster;
    return out;
}

void AppViewModel::refreshDisplays(const QString& pcId) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->refreshDisplays(pcId);
    }
}

void AppViewModel::joinSharedStream(const QString& pcId, const QString& targetStreamId,
                                    const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->createStreamV8(pcId, QStringLiteral("join"), QString(), targetStreamId, appId);
    }
}

void AppViewModel::startVirtualDisplayStream(const QString& pcId, const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->createStreamV8(pcId, QStringLiteral("virtual"), QString(), QString(), appId);
    }
}

void AppViewModel::takeoverStreamAdmin(const QString& pcId, const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->createStreamV8(pcId, QStringLiteral("takeover"), QString(), QString(), appId);
    }
}

void AppViewModel::leaveOwnStream(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        closePlayWindow();
        return;
    }
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->leaveStreamV8(pcId, /*stopApp=*/false);
    }
}

void AppViewModel::setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                        const QString& inputPolicy) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setStreamInputPolicyV8(pcId, streamId, inputPolicy);
    }
}

void AppViewModel::setRosterPanicMute(const QString& pcId, bool paused) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->setRosterPanicMuteV8(pcId, paused);
    }
}

void AppViewModel::removeViewerFromStream(const QString& pcId, const QString& streamId) {
    if (auto* screen = model_->screenCoordinator(); screen != nullptr) {
        screen->removeViewerStreamV8(pcId, streamId);
    }
}

bool AppViewModel::submitPairRelay(const QString& host, const QString& code, const QString& name) {
    const QString trimmedHost = host.trimmed();
    const QString trimmedCode = code.trimmed();
    if (trimmedHost.isEmpty()) { return false; }
    // Confirmation-gated action invoked ONLY after the user explicitly clicks
    // Pair in the Pair Relay confirmation dialog (never auto-invoked by URL).
    if (!trimmedCode.isEmpty()) {
        for (const auto& s : model_->wifi()->discoveredServers()) {
            if (s.ip == trimmedHost || s.id() == trimmedHost) {
                model_->wifi()->pairWithPin(s, trimmedCode);
                return true;
            }
        }
    }
    return addCustomConnectionAuto(trimmedHost, name, QStringLiteral("auto"));
}

QVariantList AppViewModel::controllerContextMenuItems(bool connected, bool bound, bool bindable,
                                                      bool registering, bool pathSupported,
                                                      bool directDesired,
                                                      bool claimInProgress) const {
    reducer::ControllerMenuState st;
    st.connected = connected;
    st.bound = bound;
    st.bindable = bindable;
    st.registering = registering;
    st.pathSupported = pathSupported;
    st.directDesired = directDesired;
    st.claimInProgress = claimInProgress;

    const auto items = reducer::deriveControllerContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = controllerActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList AppViewModel::bindingContextMenuItems(const QString& fixToken) const {
    reducer::BindingMenuState st;
    st.fix = bindingFixFromToken(fixToken);
    const auto items = reducer::deriveBindingContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = bindingActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList AppViewModel::pcContextMenuItems(bool paired, bool liveLink, bool connecting,
                                              bool pairing, bool needsPairing, bool serverBusy,
                                              bool isMoonlight, bool canOpenDetail) const {
    reducer::PcMenuState st;
    st.paired = paired;
    st.liveLink = liveLink;
    st.connecting = connecting;
    st.pairing = pairing;
    st.needsPairing = needsPairing;
    st.serverBusy = serverBusy;
    st.isMoonlight = isMoonlight;
    st.canOpenDetail = canOpenDetail;

    const auto items = reducer::derivePcContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = pcActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

bool AppViewModel::requestWindowClose() {
    return model_->background()->closeRequested() == reducer::WindowCloseAction::HideToBackground;
}

void AppViewModel::setWindowVisible(bool visible) {
    model_->background()->setWindowVisible(visible);
    if (windowVisible_ == visible) { return; }
    windowVisible_ = visible;
    updateTelemetryTimerState();
}

void AppViewModel::setTelemetryActive(bool active) {
    if (telemetryActive_ == active) { return; }
    telemetryActive_ = active;
    updateTelemetryTimerState();
}

void AppViewModel::updateTelemetryTimerState() {
    const bool shouldRun = windowVisible_ && telemetryActive_;
    if (shouldRun == telemetryTimer_->isActive()) { return; }
    if (shouldRun) {
        onTelemetryTick();
        telemetryTimer_->start();
    } else {
        telemetryTimer_->stop();
    }
}

int AppViewModel::keepAwakeMode() const {
    return keepAwakeModeToInt(model_->keepAwakeStore()->mode());
}

void AppViewModel::setKeepAwakeMode(int mode) {
    model_->keepAwakeStore()->setMode(keepAwakeModeFromInt(mode));
}

int AppViewModel::keepAwakeTimeoutMinutes() const {
    return model_->keepAwakeStore()->idleTimeoutMinutes();
}

void AppViewModel::setKeepAwakeTimeoutMinutes(int minutes) {
    model_->keepAwakeStore()->setIdleTimeoutMinutes(minutes);
}

bool AppViewModel::keepDisplayAwake() const { return model_->keepAwakeStore()->keepDisplayAwake(); }

void AppViewModel::setKeepDisplayAwake(bool enabled) {
    model_->keepAwakeStore()->setKeepDisplayAwake(enabled);
}

QString AppViewModel::appVersion() const { return QStringLiteral(DISH_VERSION); }

bool AppViewModel::onboardingNeeded() const {
    return !model_->onboardingStore()->welcomeCompleted();
}

QString AppViewModel::donateSponsorsUrl() const {
    return tr("https://github.com/sponsors/TinkerNorth");
}
QString AppViewModel::donateKofiUrl() const { return tr("https://ko-fi.com/tinkernorth"); }
QString AppViewModel::donateBmacUrl() const { return tr("https://buymeacoffee.com/tinkernorth"); }

// ── Deadzone settings ───────────────────────────────────────────────────────

QVariantList AppViewModel::deadzoneDevices() const {
    return deadzoneDeviceRows(model_->bridge(), model_->deadzoneRepository(),
                              model_->motionEnabledStore());
}

void AppViewModel::setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat) {
    const input::deadzone::Deadzones dz{static_cast<std::int16_t>(stickFlat),
                                        static_cast<std::uint8_t>(triggerFlat)};
    // Persisting AND pushing into the live processor is what lets a slider move
    // re-tune the hot path without a re-attach.
    model_->deadzoneRepository()->setDeadzones(deviceId, dz);
    model_->applyDeadzones(deviceId, dz);
    emitDeadzonesIfChanged();
}

void AppViewModel::setMotionEnabled(const QString& deviceId, bool enabled) {
    const QString live = resolveLiveSlotId(deviceId);
    const QString target = live.isEmpty() ? deviceId : live;
    model_->motionEnabledStore()->setEnabled(target.toStdString(), enabled);
    if (target != deviceId) {
        model_->motionEnabledStore()->setEnabled(deviceId.toStdString(), enabled);
    }
    emitDeadzonesIfChanged();
}

// ── Configure-controls (raw-joystick remap) ──────────────────────────────────

QVariantMap AppViewModel::slotRemap(const QString& slotId) const {
    QVariantMap out;
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return out; }
    const auto [vendorId, productId] = *vidPid;
    const input::JoystickRemap r = model_->remapFor(vendorId, productId);

    // Button values are raw source-button indices, -1 meaning unassigned.
    using Btn = input::RemapButton;
    const auto btn = [&](Btn b) { return r.buttons[static_cast<int>(b)]; };
    out[QStringLiteral("a")] = btn(Btn::A);
    out[QStringLiteral("b")] = btn(Btn::B);
    out[QStringLiteral("x")] = btn(Btn::X);
    out[QStringLiteral("y")] = btn(Btn::Y);
    out[QStringLiteral("dpadUp")] = btn(Btn::DpadUp);
    out[QStringLiteral("dpadDown")] = btn(Btn::DpadDown);
    out[QStringLiteral("dpadLeft")] = btn(Btn::DpadLeft);
    out[QStringLiteral("dpadRight")] = btn(Btn::DpadRight);
    out[QStringLiteral("leftShoulder")] = btn(Btn::LeftShoulder);
    out[QStringLiteral("rightShoulder")] = btn(Btn::RightShoulder);
    out[QStringLiteral("back")] = btn(Btn::Back);
    out[QStringLiteral("start")] = btn(Btn::Start);
    out[QStringLiteral("leftThumb")] = btn(Btn::LeftThumb);
    out[QStringLiteral("rightThumb")] = btn(Btn::RightThumb);
    out[QStringLiteral("leftStickX")] = r.leftStickX;
    out[QStringLiteral("leftStickY")] = r.leftStickY;
    out[QStringLiteral("rightStickX")] = r.rightStickX;
    out[QStringLiteral("rightStickY")] = r.rightStickY;
    out[QStringLiteral("leftTrigger")] = triggerSourceToMap(r.leftTrigger);
    out[QStringLiteral("rightTrigger")] = triggerSourceToMap(r.rightTrigger);
    out[QStringLiteral("hatIndex")] = r.hatIndex;
    out[QStringLiteral("invertLeftY")] = r.invertLeftY;
    out[QStringLiteral("invertRightY")] = r.invertRightY;
    return out;
}

void AppViewModel::assignSlotInput(const QString& slotId, const QString& target, int kind,
                                   int index) {
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return; }
    const auto tgt = remapTargetFromString(target);
    if (!tgt.has_value()) { return; } // unknown target, forward-compat no-op
    const auto [vendorId, productId] = *vidPid;
    // Persisting pushes into the bridge, so it takes effect on the next report.
    const input::JoystickRemap next =
        input::withAssignment(model_->remapFor(vendorId, productId), *tgt, kind, index);
    model_->setJoystickRemap(vendorId, productId, next);
}

void AppViewModel::setSlotInvert(const QString& slotId, const QString& which, bool on) {
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return; }
    std::optional<input::InvertTarget> inv;
    if (which == QLatin1String("leftY")) {
        inv = input::InvertTarget::LeftY;
    } else if (which == QLatin1String("rightY")) {
        inv = input::InvertTarget::RightY;
    }
    if (!inv.has_value()) { return; } // unknown flag, no-op
    const auto [vendorId, productId] = *vidPid;
    const input::JoystickRemap next =
        input::withInvert(model_->remapFor(vendorId, productId), *inv, on);
    model_->setJoystickRemap(vendorId, productId, next);
}

void AppViewModel::resetSlotRemap(const QString& slotId) {
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return; }
    const auto [vendorId, productId] = *vidPid;
    model_->clearJoystickRemap(vendorId, productId);
}

void AppViewModel::startInputCapture(const QString& slotId) {
    // Capture is global in the bridge; the per-slot filter lives here, so a
    // second start for another slot just re-points it.
    capturingSlotId_ = slotId;
    model_->setInputCaptureEnabled(true);
}

void AppViewModel::stopInputCapture() {
    capturingSlotId_.clear();
    model_->setInputCaptureEnabled(false);
}

void AppViewModel::onRawJoystickInput(const QString& deviceId, int kind, int index, int value) {
    // An SDL slot's id IS the device id, and a synthetic USB-direct slot is never
    // a raw joystick, so matching the deviceId is the whole mapping.
    if (capturingSlotId_.isEmpty() || deviceId != capturingSlotId_) { return; }
    emit rawInputCaptured(capturingSlotId_, kind, index, value);
}

// ── Bluetooth radio ─────────────────────────────────────────────────────────

void AppViewModel::refreshBluetoothState() {
    if (bluetoothProbeWatcher_ == nullptr) { return; }
    if (bluetoothProbeInFlight_) {
        bluetoothProbePending_ = true;
        return;
    }
    bluetoothProbeInFlight_ = true;
    bluetoothProbePending_ = false;
    bluetoothProbeWatcher_->setFuture(QtConcurrent::run([] {
        const auto radio = source::probeBluetoothRadio();
        return std::pair<bool, bool>{radio.present, radio.enabled};
    }));
}

void AppViewModel::onBluetoothProbeFinished() {
    bluetoothProbeInFlight_ = false;
    const auto [present, enabled] = bluetoothProbeWatcher_->result();
    if (present != bluetoothPresent_ || enabled != bluetoothEnabled_) {
        bluetoothPresent_ = present;
        bluetoothEnabled_ = enabled;
        emit bluetoothChanged();
    }
    if (bluetoothProbePending_) {
        bluetoothProbePending_ = false;
        refreshBluetoothState();
    }
}

void AppViewModel::openBluetoothSettings() {
    // Routed through the same sink as every other external open, so a failure
    // raises the standard toast.
    openExternalUrl(QStringLiteral("ms-settings:bluetooth"));
}

// ── Capabilities ────────────────────────────────────────────────────────────

const models::ControllerSlot* AppViewModel::slotById(const QString& slotId) const {
    for (const auto& s : model_->state().slotList) {
        if (s.id == slotId) { return &s; }
    }
    return nullptr;
}

bool AppViewModel::catalogResolvedFor(const QString& hostId) const {
    return model_->hasCatalogFor(hostId);
}

QVariantList AppViewModel::capabilityForCandidate(const QString& slotId, int type,
                                                  const QString& hostKind, const QString& hostId,
                                                  const QString& desiredPath, bool motionOn,
                                                  bool rumbleOn, int touchpadMode, bool micOn,
                                                  bool speakerOn) const {
    reducer::CapabilityInputs in;
    in.linkRoutesMouse = reducer::kClientRoutesTouchpadAsMouse;

    // An unknown slot leaves the input layer at its defaults rather than
    // inventing capabilities.
    in.globalMotionOn = model_->featureSettings()->motionForwardingEnabled();
    in.globalRumbleOn = model_->featureSettings()->rumbleForwardingEnabled();
    in.globalTouchpadOn = model_->featureSettings()->touchpadForwardingEnabled();
    in.globalLightbarOn = model_->featureSettings()->lightbarFollowGame();
    if (const auto* slot = slotById(slotId)) {
        in.padMotion = slot->capabilities.hasMotion;
        in.padTouchpad = slot->capabilities.hasTouchpad;
        in.padLightbar = slot->capabilities.hasLightbar;
        in.padRumble = slot->capabilities.hasRumble;
        const auto hw = model_->slotHardware(slotId);
        in.padTriggerRumble = hw.hasTriggerRumble;
        in.padTriggerEffects = hw.hasTriggerEffects;
        in.padPlayerLeds = hw.hasPlayerLeds;
        in.padExtendedButtons = hw.hasExtendedButtons;
        in.padMicLed = hw.hasMicLed;
        in.linkStandardEffects = hw.sdlEffects;
        in.padMic = model_->slotCarriesMicSource(slotId);
        in.padSpeaker = model_->slotCarriesSpeakerSink(slotId);
        in.padHapticAudio = model_->slotCarriesHapticSink(slotId);
        in.linkUsb = !slot->bluetooth;
        in.padClaimable = slot->pathSupported;
        in.linkDirect = in.linkUsb && slot->pathSupported && desiredPath == QLatin1String("direct");
    }

    // A Moonlight host has NO CAPABILITY API: it never advertises what its
    // emulated pads carry, and it picks the device from what the client declares.
    // So the type layer is the client-side table in MoonlightPadSlots, the host
    // layer carries everything (crossing out a row we cannot verify would mark
    // every Moonlight binding degraded), and the link layer carries what the
    // control stream does: everything but the mouse routing this client lacks.
    if (hostKind == QLatin1String("moonlight")) {
        in.linkDirect = false;
        in.hostIsBluetooth = false;
        in.hostResolved = !hostId.isEmpty();
        in.hostMouseControl = true;
        in.hostRumble = true;
        in.typeResolved = true;
        const std::uint8_t arrival = moonlight::arrivalTypeForBinding(type, in.padMotion);
        const std::uint8_t ceiling = moonlight::typeCapabilityCeiling(arrival);
        in.typeMotion = (ceiling & moonlight::kPadCapGyro) != 0;
        in.typeTouchpad = (ceiling & moonlight::kPadCapTouchpad) != 0;
        in.typeRumble = (ceiling & moonlight::kPadCapRumble) != 0;
        in.typeLightbar = (ceiling & moonlight::kPadCapRgbLed) != 0;
        // typeMic/typeSpeaker stay false: GameStream has no controller-audio
        // channel, so the type layer is the honest refusal for a Moonlight host.
        in.userMotionOn = motionOn;
        in.userRumbleOn = rumbleOn;
        in.userLightbarOn = lightbarEnabledFor(slotId);
        in.userMicOn = micOn;
        in.userSpeakerOn = speakerOn;
        in.userTouchpadMode = touchpadMode;
        QVariantList moonRows;
        for (const auto& row : reducer::solveCapabilities(in)) {
            QVariantMap m;
            m[QStringLiteral("feature")] = capFeatureToken(row.feature);
            m[QStringLiteral("inOk")] = row.inOk;
            m[QStringLiteral("linkOk")] = row.linkOk;
            m[QStringLiteral("typeOk")] = row.typeOk;
            m[QStringLiteral("hostOk")] = row.hostOk;
            m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
            m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
            m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
            moonRows.append(m);
        }
        return moonRows;
    }

    const bool hostIsBluetooth = hostKind == QLatin1String("bluetooth");
    in.hostIsBluetooth = hostIsBluetooth;
    // A Bluetooth destination is Windows' own gamepad layer, with no catalog to
    // wait on. A satellite is resolved once its catalog lands.
    in.hostResolved = hostIsBluetooth ? !hostId.isEmpty() : model_->hasCatalogFor(hostId);

    if (!hostIsBluetooth && in.hostResolved) {
        const auto hostFeatures = model_->catalogHostFeatures(hostId);
        in.hostMouseControl = reducer::hostAdvertisesMouseControl(hostFeatures);
        const auto rumble = hostFeatures.constFind(catalog::kFeatureRumble);
        // The rumble return path predates the host block, so a satellite that
        // advertises no block at all still carries it.
        in.hostRumble = rumble == hostFeatures.constEnd() ? true : rumble->supported;
    }
    if (!hostIsBluetooth) {
        // The mic/speaker host layer alone reads the live probe rather than the
        // catalog: only /api/server/capabilities carries the host's audio
        // switches, and they can flip between sessions. Deliberately outside
        // the hostResolved gate above — the verdict is conservative false with
        // no Pending state, so an unprobed host refuses rather than waits.
        const auto audio = model_->hostControllerAudioFor(hostId);
        in.hostMic = audio.mic;
        in.hostSpeaker = audio.speaker;
        in.hostHapticAudio = audio.hapticAudio;
    }

    // Unresolved leaves typeResolved false, which refuses nothing.
    if (const auto typeDto = model_->catalogTypeFor(hostId, type)) {
        const auto known = catalog::knownFeatureSlugs();
        in.typeResolved = true;
        in.typeMotion = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known);
        in.typeTouchpad = reducer::typeOffersTouchpadDs4(*typeDto);
        in.typeRumble = reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known);
        in.typeTriggerRumble = (type == proto::kControllerTypeXbox) && in.typeRumble;
        in.typeLightbar = reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known);
        const auto audioSlugs = catalog::audioFeatureSlugs();
        in.typeMic = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMic, audioSlugs);
        in.typeSpeaker = reducer::isFeatureOffered(*typeDto, catalog::kFeatureSpeaker, audioSlugs);
        in.typeHapticAudio =
            reducer::isFeatureOffered(*typeDto, catalog::kFeatureHapticAudio, audioSlugs);
        const auto feedbackSlugs = catalog::feedbackFeatureSlugs();
        in.typeTriggerEffects =
            reducer::isFeatureOffered(*typeDto, catalog::kFeatureTriggerEffects, feedbackSlugs);
        in.typePlayerLeds =
            reducer::isFeatureOffered(*typeDto, catalog::kFeaturePlayerLeds, feedbackSlugs);
        in.typeMicLed = (type == proto::kControllerTypeDualSense ||
                         type == proto::kControllerTypeDualSenseEdge) &&
                        in.typeMic;
        const QStringList extSlugs{catalog::kFeatureExtendedButtons};
        in.typeExtendedButtons =
            reducer::isFeatureOffered(*typeDto, catalog::kFeatureExtendedButtons, extSlugs);
    }

    in.userMotionOn = motionOn;
    in.userRumbleOn = rumbleOn;
    in.userLightbarOn = lightbarEnabledFor(slotId);
    in.userMicOn = micOn;
    in.userSpeakerOn = speakerOn;
    in.userTouchpadMode = touchpadMode;

    QVariantList out;
    for (const auto& row : reducer::solveCapabilities(in)) {
        QVariantMap m;
        m[QStringLiteral("feature")] = capFeatureToken(row.feature);
        m[QStringLiteral("inOk")] = row.inOk;
        m[QStringLiteral("linkOk")] = row.linkOk;
        m[QStringLiteral("typeOk")] = row.typeOk;
        m[QStringLiteral("hostOk")] = row.hostOk;
        m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
        m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
        m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
        out.append(m);
    }
    return out;
}

QVariantList AppViewModel::typeFeatureSummary(const QString& hostId, int type) const {
    const auto typeDto = model_->catalogTypeFor(hostId, type);
    // No catalog, no pills: a guessed "supported" is worse than saying nothing.
    if (!typeDto.has_value()) { return {}; }

    const auto known = catalog::knownFeatureSlugs();
    // The solver's fixed render order, so the preview pills and the full table
    // cannot end up using two vocabularies.
    const std::pair<const char*, bool> rows[] = {
        {"gamepad", true},
        {"triggers", true},
        {"motion", reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known)},
        {"touchpad", reducer::typeOffersTouchpadDs4(*typeDto)},
        {"mouse", true},
        {"rumble", reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known)},
        {"lightbar", reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known)},
    };
    QVariantList out;
    for (const auto& [feature, supported] : rows) {
        QVariantMap m;
        m[QStringLiteral("feature")] = QString::fromLatin1(feature);
        m[QStringLiteral("supported")] = supported;
        out.append(m);
    }
    return out;
}

QVariantList AppViewModel::canonicalCapabilityForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    reducer::CapabilityInputs in;
    in.linkRoutesMouse = reducer::kClientRoutesTouchpadAsMouse;
    in.globalMotionOn = model_->featureSettings()->motionForwardingEnabled();
    in.globalRumbleOn = model_->featureSettings()->rumbleForwardingEnabled();
    in.globalTouchpadOn = model_->featureSettings()->touchpadForwardingEnabled();
    in.globalLightbarOn = model_->featureSettings()->lightbarFollowGame();

    if (const auto* slot = slotById(target)) {
        in.padMotion = slot->capabilities.hasMotion;
        in.padTouchpad = slot->capabilities.hasTouchpad;
        in.padLightbar = slot->capabilities.hasLightbar;
        in.padRumble = slot->capabilities.hasRumble;
        const auto hw = model_->slotHardware(target);
        in.padTriggerRumble = hw.hasTriggerRumble;
        in.padTriggerEffects = hw.hasTriggerEffects;
        in.padPlayerLeds = hw.hasPlayerLeds;
        in.padExtendedButtons = hw.hasExtendedButtons;
        in.padMicLed = hw.hasMicLed;
        in.linkStandardEffects = hw.sdlEffects;
        in.padMic = model_->slotCarriesMicSource(target);
        in.padSpeaker = model_->slotCarriesSpeakerSink(target);
        in.padHapticAudio = model_->slotCarriesHapticSink(target);
        in.linkUsb = !slot->bluetooth;
        in.padClaimable = slot->pathSupported;
        in.linkDirect = in.linkUsb && slot->pathSupported && desiredPath == QLatin1String("direct");
    }

    if (hostKind == QLatin1String("moonlight")) {
        in.linkDirect = false;
        in.hostIsBluetooth = false;
        in.hostResolved = !hostId.isEmpty();
        in.hostMouseControl = true;
        in.hostRumble = true;
        in.typeResolved = true;
        const std::uint8_t arrival = moonlight::arrivalTypeForBinding(type, in.padMotion);
        const std::uint8_t ceiling = moonlight::typeCapabilityCeiling(arrival);
        in.typeMotion = (ceiling & moonlight::kPadCapGyro) != 0;
        in.typeTouchpad = (ceiling & moonlight::kPadCapTouchpad) != 0;
        in.typeRumble = (ceiling & moonlight::kPadCapRumble) != 0;
        in.typeTriggerRumble = (arrival == moonlight::kPadTypeXbox) && in.typeRumble;
        in.typeLightbar = (ceiling & moonlight::kPadCapRgbLed) != 0;
    } else {
        const bool hostIsBluetooth = hostKind == QLatin1String("bluetooth");
        in.hostIsBluetooth = hostIsBluetooth;
        in.hostResolved = hostIsBluetooth ? !hostId.isEmpty() : model_->hasCatalogFor(hostId);
        if (!hostIsBluetooth && in.hostResolved) {
            const auto hostFeatures = model_->catalogHostFeatures(hostId);
            in.hostMouseControl = reducer::hostAdvertisesMouseControl(hostFeatures);
            const auto rumble = hostFeatures.constFind(catalog::kFeatureRumble);
            in.hostRumble = rumble == hostFeatures.constEnd() ? true : rumble->supported;
        }
        if (!hostIsBluetooth) {
            const auto audio = model_->hostControllerAudioFor(hostId);
            in.hostMic = audio.mic;
            in.hostSpeaker = audio.speaker;
            in.hostHapticAudio = audio.hapticAudio;
        }
        if (const auto typeDto = model_->catalogTypeFor(hostId, type)) {
            const auto known = catalog::knownFeatureSlugs();
            in.typeResolved = true;
            in.typeMotion = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known);
            in.typeTouchpad = reducer::typeOffersTouchpadDs4(*typeDto);
            in.typeRumble = reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known);
            in.typeTriggerRumble = (type == proto::kControllerTypeXbox) && in.typeRumble;
            in.typeLightbar = reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known);
            const auto audioSlugs = catalog::audioFeatureSlugs();
            in.typeMic = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMic, audioSlugs);
            in.typeSpeaker =
                reducer::isFeatureOffered(*typeDto, catalog::kFeatureSpeaker, audioSlugs);
            in.typeHapticAudio =
                reducer::isFeatureOffered(*typeDto, catalog::kFeatureHapticAudio, audioSlugs);
            const auto feedbackSlugs = catalog::feedbackFeatureSlugs();
            in.typeTriggerEffects =
                reducer::isFeatureOffered(*typeDto, catalog::kFeatureTriggerEffects, feedbackSlugs);
            in.typePlayerLeds =
                reducer::isFeatureOffered(*typeDto, catalog::kFeaturePlayerLeds, feedbackSlugs);
            in.typeMicLed = (type == proto::kControllerTypeDualSense ||
                             type == proto::kControllerTypeDualSenseEdge) &&
                            in.typeMic;
            const QStringList extSlugs{catalog::kFeatureExtendedButtons};
            in.typeExtendedButtons =
                reducer::isFeatureOffered(*typeDto, catalog::kFeatureExtendedButtons, extSlugs);
        }
    }

    in.userMotionOn = motionOn;
    in.userRumbleOn = rumbleOn;
    in.userLightbarOn = lightbarEnabledFor(target);
    in.userMicOn = micOn;
    in.userSpeakerOn = speakerOn;
    in.userTouchpadMode = touchpadMode;

    QVariantList out;
    for (const auto& row : reducer::solveCanonicalCapabilities(in)) {
        QVariantMap m;
        m[QStringLiteral("feature")] = capFeatureToken(row.feature);
        m[QStringLiteral("inOk")] = row.inOk;
        m[QStringLiteral("linkOk")] = row.linkOk;
        m[QStringLiteral("typeOk")] = row.typeOk;
        m[QStringLiteral("hostOk")] = row.hostOk;
        m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
        m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
        m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
        out.append(m);
    }
    return out;
}

// ── Host slot accounting ────────────────────────────────────────────────────

int AppViewModel::hostBoundSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return 0; }
    if (isMoonlightHost(connectionId)) { return model_->moonlight()->boundSlotCount(connectionId); }
    // A refused binding stays editable. Only the pads the PC kept occupy slots.
    if (const auto* conn = model_->wifi()->get(connectionId)) { return conn->ownSlots(); }
    return 0;
}

int AppViewModel::hostSlotCapacity() const { return reducer::kDefaultSatelliteMaxControllers; }

int AppViewModel::hostSlotCapacityFor(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return reducer::kDefaultSatelliteMaxControllers; }
    if (isMoonlightHost(connectionId)) { return reducer::kMoonlightMaxControllers; }
    if (const auto* conn = model_->wifi()->get(connectionId)) { return conn->maxControllers(); }
    return reducer::kDefaultSatelliteMaxControllers;
}

int AppViewModel::hostOtherSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty() || isMoonlightHost(connectionId)) { return 0; }
    if (const auto* conn = model_->wifi()->get(connectionId)) { return conn->otherSlots(); }
    return 0;
}

QString AppViewModel::displacedSlotName(const QString& connectionId) const {
    if (hostBoundSlotCount(connectionId) < hostSlotCapacityFor(connectionId)) { return {}; }
    for (const auto& s : model_->state().slotList) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) {
            return s.name;
        }
    }
    return {};
}

bool AppViewModel::hasPerPcEmulateMemory(const QString& connectionId, const QString& slotId) const {
    if (connectionId.isEmpty() || slotId.isEmpty()) { return false; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    if (model_->typeStore()
            ->typeFor(connectionId.toStdString(), target.toStdString())
            .has_value()) {
        return true;
    }
    return target != slotId && model_->typeStore()
                                   ->typeFor(connectionId.toStdString(), slotId.toStdString())
                                   .has_value();
}

QVariantList AppViewModel::unifiedPcCards() const {
    std::vector<reducer::DiscoveredEndpoint> raw;
    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        const QString id = QString::fromStdString(r.id);
        if (!model_->wifi()->hasPersistedPairing(id)) { continue; }
        reducer::DiscoveredEndpoint ep{};
        ep.id = r.id;
        ep.name = r.label;
        ep.ipv4 = r.ip;
        ep.macAddress = macAddressForPc(id).toStdString();
        ep.protocol = net::HostProtocolKind::Satellite;
        ep.vendor = moonlight::HostVendor::Satellite;
        ep.paired = true;
        ep.online =
            (r.live != reducer::UiLinkState::Saved && r.live != reducer::UiLinkState::Stale);
        raw.push_back(std::move(ep));
    }
    for (const auto& mRow : model_->moonlight()->hostRows()) {
        reducer::DiscoveredEndpoint ep{};
        ep.id = mRow.id.toStdString();
        ep.name = mRow.name.toStdString();
        ep.ipv4 = mRow.ip.toStdString();
        ep.macAddress = macAddressForPc(mRow.id).toStdString();
        ep.vendor = moonlight::parseVendorWireToken(mRow.vendorToken.toStdString());
        ep.protocol = ep.vendor == moonlight::HostVendor::Punktfunk
                          ? net::HostProtocolKind::Punktfunk
                          : net::HostProtocolKind::GameStream;
        ep.paired = mRow.paired;
        ep.online = mRow.discovered;
        raw.push_back(std::move(ep));
    }
    const auto unified = reducer::deduplicateHosts(raw);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(unified.size()));
    for (const auto& card : unified) {
        QVariantMap detail = pcDetail(QString::fromStdString(card.primaryId));
        if (detail.isEmpty()) { continue; }
        detail[QStringLiteral("hasMultipleProtocols")] = card.hasMultipleProtocols();
        QStringList altIds;
        for (const auto& ep : card.endpoints) {
            if (ep.id != card.primaryId) { altIds.append(QString::fromStdString(ep.id)); }
        }
        detail[QStringLiteral("alternateHostIds")] = altIds;
        out.append(std::move(detail));
    }
    return out;
}

int AppViewModel::countDirectProblemsForSlot(const models::ControllerSlot& slot,
                                             const QString& hostKind, const QString& hostId,
                                             int type) const {
    if (slot.bluetooth || !slot.pathSupported || slot.usbDirect || hostId.isEmpty()) { return 0; }
    const bool motionOn = motionEnabledFor(slot.id);
    const bool rumbleOn = rumbleEnabledFor(slot.id);
    const bool micOn = micEnabledFor(slot.id);
    const bool speakerOn = speakerEnabledFor(slot.id);
    int tpMode = 1;
    if (steamTrackpadsFor(slot.id) != QLatin1String("none")) {
        tpMode = trackpadPickDraftModeFor(slot.id);
    } else {
        const QString modeStr = touchpadModeFor(hostId);
        tpMode = modeStr == QLatin1String("off") ? 0 : modeStr == QLatin1String("mouse") ? 2 : 1;
    }
    const QVariantList stdRows =
        canonicalCapabilityForCandidate(slot.id, type, hostKind, hostId, QStringLiteral("standard"),
                                        motionOn, rumbleOn, tpMode, micOn, speakerOn);
    const QVariantList directRows =
        canonicalCapabilityForCandidate(slot.id, type, hostKind, hostId, QStringLiteral("direct"),
                                        motionOn, rumbleOn, tpMode, micOn, speakerOn);
    int count = 0;
    const qsizetype n = std::min(stdRows.size(), directRows.size());
    for (qsizetype i = 0; i < n; ++i) {
        const QVariantMap s = stdRows.at(i).toMap();
        const QVariantMap d = directRows.at(i).toMap();
        if (s.value(QStringLiteral("verdict")).toString() == QLatin1String("unavailable") &&
            s.value(QStringLiteral("failingLayer")).toString() == QLatin1String("link") &&
            d.value(QStringLiteral("verdict")).toString() == QLatin1String("available")) {
            ++count;
        }
    }
    return count;
}

QVariantMap AppViewModel::bindingRates(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr) { return {}; }
    const auto input = ui::gamepadRateChip(slot->liveRates, slot->usbDirect);
    const auto motion = ui::motionRateChip(slot->liveRates);
    return {{QStringLiteral("gamepadHz"), input.hz},
            {QStringLiteral("gamepadHzLive"), input.kind == ui::RateChipKind::Live},
            {QStringLiteral("motionHz"), slot->capabilities.hasMotion ? motion.hz : 0}};
}

QVariantList AppViewModel::bindingCards() const {
    QVariantList out;
    const auto satRows = model_->connections()->connections().value();
    const auto moonActive = model_->moonlight()->activeBindings();

    for (const auto& slot : model_->state().slotList) {
        const QString moonHost = model_->moonlight()->boundHostFor(slot.id);
        const bool isMoon = !moonHost.isEmpty();
        const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());
        if (boundId.isEmpty()) { continue; }

        const bool claimInProgress = reducer::slotPathSwitching(
            slot.pathPhase, slot.desiredPath, slot.usbDirect, slot.liveRates.directPollHz,
            slot.directFailure.has_value(), slot.waitingForController);
        const bool dropWiredBtBattery = slot.bluetooth && slot.capabilities.batteryStatus == 4;
        const int battLevel =
            dropWiredBtBattery ? 255 : static_cast<int>(slot.capabilities.batteryLevel);
        const int battStatus =
            dropWiredBtBattery ? 0 : static_cast<int>(slot.capabilities.batteryStatus);

        QString destLabel;
        QString emulateName = slot.emulateName;
        QString emulateToken;
        int slotNumber = 0;
        int maxSlots =
            isMoon ? reducer::kMoonlightMaxControllers : reducer::kDefaultSatelliteMaxControllers;
        bool slotFull = false;
        bool live = false;
        QString latencyText;
        QString statusKey = QStringLiteral("waitingPc");
        QString fixToken;
        QString primaryToken;
        int problemCount = 0;
        int directProblemCount = 0;

        if (isMoon) {
            destLabel = moonlightHostLabel(model_, moonHost);
            const QString mSt = moonlightSessionState(moonHost, slot.id);
            const int mType = moonlightBindingType(slot.id);
            emulateName.clear();
            switch (mType) {
            case models::kMoonlightDeviceXbox:
                emulateToken = QStringLiteral("xbox");
                break;
            case models::kMoonlightDevicePlayStation:
                emulateToken = QStringLiteral("playstation");
                break;
            case models::kMoonlightDeviceNintendo:
                emulateToken = QStringLiteral("nintendo");
                break;
            default:
                emulateToken = QStringLiteral("auto");
                break;
            }
            for (const auto& ab : moonActive) {
                if (ab.slotId == slot.id && QString::fromStdString(ab.hostId) == moonHost) {
                    slotNumber = ab.controllerNumber + 1;
                    break;
                }
            }
            const bool moonChecking =
                slot.registering || claimInProgress || mSt == QLatin1String("checking") ||
                mSt == QLatin1String("joining") || mSt == QLatin1String("appsLoading");
            live = (mSt == QLatin1String("live")) && !moonChecking;
            slotFull = (mSt == QLatin1String("hostFull") || mSt == QLatin1String("busyOther"));

            if (slot.directFailure.has_value()) {
                statusKey = QStringLiteral("cantRead");
            } else if (mSt == QLatin1String("refused") || mSt == QLatin1String("setupFailed")) {
                statusKey = QStringLiteral("failed");
                primaryToken = QStringLiteral("tryAgain");
            } else if (mSt == QLatin1String("trustLost") || mSt == QLatin1String("notPaired") ||
                       mSt == QLatin1String("hostReplaced")) {
                statusKey = QStringLiteral("needsPairing");
                fixToken = QStringLiteral("pair");
            } else if (mSt == QLatin1String("dropped") || mSt == QLatin1String("endedByHost")) {
                statusKey = QStringLiteral("stoppedResponding");
                fixToken = QStringLiteral("reconnect");
            } else if (slotFull) {
                statusKey = QStringLiteral("pcFull");
                primaryToken = QStringLiteral("bindElsewhere");
            } else if (slot.usbDirect && !slot.verifiedModel) {
                statusKey = QStringLiteral("layoutGuessed");
            } else if (moonChecking) {
                statusKey = QStringLiteral("checking");
            } else if (slot.waitingForController) {
                statusKey = QStringLiteral("waitingController");
            } else if (live) {
                statusKey = QStringLiteral("streaming");
            } else {
                statusKey = QStringLiteral("waitingPc");
            }
        } else {
            const composer::ConnectionRow* satRow = nullptr;
            const std::string boundStd = boundId.toStdString();
            for (const auto& r : satRows) {
                if (r.id == boundStd) {
                    satRow = &r;
                    break;
                }
            }
            destLabel = satRow != nullptr
                            ? QString::fromStdString(satRow->label)
                            : (slot.boundStatus.has_value() ? slot.boundStatus->label : boundId);
            if (satRow != nullptr) {
                maxSlots = satRow->maxControllers;
                if (satRow->latencySamples > 0) {
                    latencyText =
                        QString::fromStdString(reducer::formatLatencyMs(satRow->latencyOneWayMs));
                }
            }
            const auto* conn = model_->wifi()->get(boundId);
            if (conn != nullptr) {
                maxSlots = conn->maxControllers();
                if (const auto desc = conn->descriptorFor(slot.id)) {
                    slotNumber = desc->ctrlIdx + 1;
                }
            }
            if (emulateName.isEmpty()) {
                const int resolvedType = model_->currentTypeFor(slot.id);
                emulateName =
                    catalogTypeName(model_->pickableTypesForConnection(boundId), resolvedType);
            }
            const auto registration = slot.bindingStatus();
            const bool satUnstable =
                satRow != nullptr && satRow->live == reducer::UiLinkState::Unstable;
            const bool satStale = satRow != nullptr && satRow->live == reducer::UiLinkState::Stale;
            const bool satBackendDown = satRow != nullptr && !satRow->backendAvailable;
            slotFull = registration == reducer::BindingStatus::Full ||
                       (satRow != nullptr && satRow->serverBusy);
            const bool checking = slot.registering || claimInProgress ||
                                  registration == reducer::BindingStatus::Pending;
            live = registration == reducer::BindingStatus::Confirmed && !checking &&
                   !satBackendDown && !slotFull;

            const int boundType = model_->currentTypeFor(slot.id);
            directProblemCount = live ? countDirectProblemsForSlot(
                                            slot, QStringLiteral("satellite"), boundId, boundType)
                                      : 0;
            const bool mouseOffProblem =
                live && satRow != nullptr &&
                satRow->mouseControlStatus == reducer::MouseControlStatus::DisabledByHost &&
                touchpadModeFor(boundId) == QLatin1String("mouse") && slot.capabilities.hasTouchpad;
            problemCount = (directProblemCount > 0 ? 1 : 0) + (mouseOffProblem ? 1 : 0);

            if (slot.directFailure.has_value()) {
                statusKey = QStringLiteral("cantRead");
            } else if (registration == reducer::BindingStatus::Refused ||
                       registration == reducer::BindingStatus::BackendUnavailable ||
                       registration == reducer::BindingStatus::ReplugFailed ||
                       (satBackendDown && !checking)) {
                statusKey = QStringLiteral("failed");
                primaryToken = QStringLiteral("tryAgain");
            } else if (satStale) {
                statusKey = QStringLiteral("needsPairing");
                fixToken = QStringLiteral("pair");
            } else if (satUnstable) {
                statusKey = QStringLiteral("stoppedResponding");
                fixToken = QStringLiteral("reconnect");
            } else if (slotFull) {
                statusKey = QStringLiteral("pcFull");
                primaryToken = QStringLiteral("bindElsewhere");
            } else if (slot.usbDirect && !slot.verifiedModel) {
                statusKey = QStringLiteral("layoutGuessed");
            } else if (checking) {
                statusKey = QStringLiteral("checking");
            } else if (slot.waitingForController) {
                statusKey = QStringLiteral("waitingController");
            } else if (!live) {
                statusKey = QStringLiteral("waitingPc");
            } else if (problemCount > 1) {
                statusKey = QStringLiteral("problems");
                fixToken = QStringLiteral("seeAll");
            } else if (directProblemCount > 0) {
                statusKey = QStringLiteral("problemDirect");
                fixToken = QStringLiteral("switch");
            } else if (mouseOffProblem) {
                statusKey = QStringLiteral("problemMouseOff");
            } else {
                statusKey = QStringLiteral("streaming");
            }
        }

        QVariantMap row = bindingRates(slot.id);
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slot.name;
        row[QStringLiteral("boundConnectionId")] = boundId;
        row[QStringLiteral("hostKind")] =
            isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
        row[QStringLiteral("destinationLabel")] = destLabel;
        row[QStringLiteral("batteryLevel")] = battLevel;
        row[QStringLiteral("batteryStatus")] = battStatus;
        row[QStringLiteral("emulateName")] = emulateName;
        row[QStringLiteral("emulateToken")] = emulateToken;
        row[QStringLiteral("slotNumber")] = slotNumber;
        row[QStringLiteral("maxSlots")] = maxSlots;
        row[QStringLiteral("slotFull")] = slotFull;
        row[QStringLiteral("live")] = live;
        row[QStringLiteral("latencyText")] = latencyText;
        row[QStringLiteral("statusKey")] = statusKey;
        row[QStringLiteral("fixToken")] = fixToken;
        row[QStringLiteral("primaryToken")] = primaryToken;
        row[QStringLiteral("problemCount")] = problemCount;
        row[QStringLiteral("directProblemCount")] = directProblemCount;
        row[QStringLiteral("pathSupported")] = slot.pathSupported;
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        row[QStringLiteral("registering")] = slot.registering;
        row[QStringLiteral("micArmed")] = slot.micArmed;
        row[QStringLiteral("micMuted")] = slot.micMuted;
        out.append(row);
    }
    return out;
}

QVariantList AppViewModel::controllerCards() const {
    QVariantList out;
    const auto satRows = model_->connections()->connections().value();

    for (const auto& slot : model_->state().slotList) {
        const auto hw = model_->slotHardware(slot.id);
        const bool claimInProgress = reducer::slotPathSwitching(
            slot.pathPhase, slot.desiredPath, slot.usbDirect, slot.liveRates.directPollHz,
            slot.directFailure.has_value(), slot.waitingForController);
        const bool dropWiredBtBattery = slot.bluetooth && slot.capabilities.batteryStatus == 4;
        const int battLevel =
            dropWiredBtBattery ? 255 : static_cast<int>(slot.capabilities.batteryLevel);
        const int battStatus =
            dropWiredBtBattery ? 0 : static_cast<int>(slot.capabilities.batteryStatus);

        const QString moonHost = model_->moonlight()->boundHostFor(slot.id);
        const bool isMoon = !moonHost.isEmpty();
        const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());
        const bool bound = !boundId.isEmpty();

        QString boundLabel;
        QString bindingStateToken = QStringLiteral("notBound");
        int directProblemCount = 0;

        if (bound) {
            if (isMoon) {
                boundLabel = moonlightHostLabel(model_, moonHost);
                const QString mSt = moonlightSessionState(moonHost, slot.id);
                if (slot.registering || claimInProgress || mSt == QLatin1String("checking") ||
                    mSt == QLatin1String("joining") || mSt == QLatin1String("appsLoading")) {
                    bindingStateToken = QStringLiteral("checking");
                } else if (mSt == QLatin1String("live")) {
                    bindingStateToken = QStringLiteral("streaming");
                } else {
                    bindingStateToken = QStringLiteral("waiting");
                }
            } else {
                const std::string boundStd = boundId.toStdString();
                const composer::ConnectionRow* satRow = nullptr;
                for (const auto& r : satRows) {
                    if (r.id == boundStd) {
                        satRow = &r;
                        break;
                    }
                }
                boundLabel =
                    satRow != nullptr
                        ? QString::fromStdString(satRow->label)
                        : (slot.boundStatus.has_value() ? slot.boundStatus->label : boundId);
                const auto registration = slot.bindingStatus();
                const bool satLive = registration == reducer::BindingStatus::Confirmed &&
                                     (satRow == nullptr || satRow->backendAvailable);
                if (slot.registering || claimInProgress ||
                    registration == reducer::BindingStatus::Pending) {
                    bindingStateToken = QStringLiteral("checking");
                } else if (satLive) {
                    bindingStateToken = QStringLiteral("streaming");
                } else {
                    bindingStateToken = QStringLiteral("waiting");
                }
                directProblemCount = countDirectProblemsForSlot(
                    slot, QStringLiteral("satellite"), boundId, model_->currentTypeFor(slot.id));
            }
        }

        QString statusKey = QStringLiteral("connected");
        QString statusFixToken;
        if (slot.directFailure.has_value()) {
            statusKey = QStringLiteral("cantRead");
        } else if (!slot.bluetooth && slot.pathSupported && !slot.usbDirect && !claimInProgress &&
                   directProblemCount > 0) {
            statusKey = QStringLiteral("needsDirect");
            statusFixToken = QStringLiteral("switch");
        } else if (slot.usbDirect && !slot.verifiedModel) {
            statusKey = QStringLiteral("layoutGuessed");
        } else if (slot.waitingForController) {
            statusKey = QStringLiteral("notConnected");
        } else if (!slot.bluetooth && slot.pathSupported && !slot.usbDirect && !claimInProgress) {
            statusKey = QStringLiteral("directAvailable");
            statusFixToken = QStringLiteral("switch");
        }

        const bool supportsRumble = slot.capabilities.hasRumble || hw.hasTriggerRumble ||
                                    model_->slotCarriesHapticSink(slot.id);
        const bool supportsMic = !slot.bluetooth && model_->slotCarriesMicSource(slot.id);
        const bool supportsSpeaker = !slot.bluetooth && model_->slotCarriesSpeakerSink(slot.id);

        QVariantMap row;
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slot.name;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("pathSupported")] = slot.pathSupported;
        row[QStringLiteral("pathPhase")] = tokens::pathPhaseToken(slot.pathPhase);
        row[QStringLiteral("desiredPath")] = slot.desiredPath == reducer::PathChoice::Direct
                                                 ? QStringLiteral("direct")
                                                 : QStringLiteral("standard");
        row[QStringLiteral("claimInProgress")] = claimInProgress;
        row[QStringLiteral("directFailure")] = slot.directFailure.has_value()
                                                   ? tokens::directFailureToken(*slot.directFailure)
                                                   : QString();
        row[QStringLiteral("waitingForController")] = slot.waitingForController;
        row[QStringLiteral("bindable")] = slot.bindable;
        row[QStringLiteral("registering")] = slot.registering;
        row[QStringLiteral("verifiedModel")] = slot.verifiedModel;
        row[QStringLiteral("batteryLevel")] = battLevel;
        row[QStringLiteral("batteryStatus")] = battStatus;
        row[QStringLiteral("supportsMotion")] = slot.capabilities.hasMotion;
        row[QStringLiteral("supportsTouchpad")] = slot.capabilities.hasTouchpad;
        row[QStringLiteral("supportsRumble")] = supportsRumble;
        row[QStringLiteral("supportsTriggerEffects")] = hw.hasTriggerEffects;
        row[QStringLiteral("supportsLightbar")] = slot.capabilities.hasLightbar;
        row[QStringLiteral("supportsMic")] = supportsMic;
        row[QStringLiteral("supportsSpeaker")] = supportsSpeaker;
        row[QStringLiteral("statusKey")] = statusKey;
        row[QStringLiteral("statusFixToken")] = statusFixToken;
        row[QStringLiteral("bound")] = bound;
        row[QStringLiteral("boundConnectionId")] = boundId;
        row[QStringLiteral("boundLabel")] = boundLabel;
        row[QStringLiteral("bindingStateToken")] = bindingStateToken;
        out.append(row);
    }
    return out;
}

QVariantMap AppViewModel::pcTelemetry(const QString& pcId) const {
    QVariantMap out;
    if (pcId.isEmpty()) { return out; }

    if (isMoonlightHost(pcId)) {
        for (const auto& row : model_->moonlight()->hostRows()) {
            if (row.id != pcId) { continue; }
            const QString sessionToken = moonlightSessionState(pcId, QString());
            const bool isLive = isMoonlightRowLive(sessionToken, row);
            out[QStringLiteral("id")] = pcId;
            out[QStringLiteral("kind")] = QStringLiteral("moonlight");
            out[QStringLiteral("live")] = isLive;
            out[QStringLiteral("phase")] = row.phaseToken;
            out[QStringLiteral("boundSlots")] = model_->moonlight()->boundSlotCount(pcId);
            out[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
            out[QStringLiteral("appVersion")] = model_->moonlight()->serverAppVersion(pcId);
            return out;
        }
        return out;
    }

    const auto* conn = model_->wifi()->get(pcId);
    if (conn == nullptr) { return out; }
    out = hostDiagnosticsRow(hostSessionFactsOf(*conn));
    out[QStringLiteral("kind")] = QStringLiteral("satellite");
    if (const auto& caps = conn->lastCapabilities()) {
        out[QStringLiteral("backendName")] = caps->backendId;
        out[QStringLiteral("serverVersion")] = caps->serverVersion;
    } else {
        out[QStringLiteral("backendName")] = QString();
        out[QStringLiteral("serverVersion")] = QString();
    }
    qulonglong wireSent = 0;
    qulonglong wireRecv = 0;
    if (const auto client = conn->client()) {
        const auto counts = client->wireCounts();
        for (const std::uint64_t n : counts.sent) { wireSent += static_cast<qulonglong>(n); }
        for (const std::uint64_t n : counts.received) { wireRecv += static_cast<qulonglong>(n); }
    }
    out[QStringLiteral("wireSent")] = wireSent;
    out[QStringLiteral("wireRecv")] = wireRecv;
    return out;
}

QVariantMap AppViewModel::editConnectionAddress(const QString& pcId, const QString& address,
                                                int udpPort) {
    QVariantMap out;
    if (pcId.isEmpty()) {
        out[QStringLiteral("ok")] = false;
        out[QStringLiteral("newId")] = QString();
        out[QStringLiteral("errorToken")] = QStringLiteral("notFound");
        return out;
    }
    if (isMoonlightHost(pcId)) {
        const auto res = model_->moonlight()->editHostAddress(pcId, address);
        if (res.ok) { reattachMoonlightBindings(); }
        out[QStringLiteral("ok")] = res.ok;
        out[QStringLiteral("newId")] = res.newId;
        out[QStringLiteral("errorToken")] = res.errorToken;
        return out;
    }
    QStringList boundSlots;
    const auto currentBindings = model_->hub()->bindings();
    for (auto it = currentBindings.cbegin(); it != currentBindings.cend(); ++it) {
        if (it.value() == pcId) { boundSlots.append(it.key()); }
    }
    const auto res = model_->wifi()->editRememberedAddress(pcId, address, udpPort);
    if (res.ok && !res.newId.isEmpty() && res.newId != pcId) {
        for (const QString& slotId : boundSlots) { model_->hub()->bind(slotId, res.newId); }
        perPcStreamSettingsStore_.migratePcId(pcId, res.newId);
        perGameStreamSettingsStore_.migratePcId(pcId, res.newId);
    }
    out[QStringLiteral("ok")] = res.ok;
    out[QStringLiteral("newId")] = res.newId;
    out[QStringLiteral("errorToken")] = res.errorToken;
    return out;
}

QVariantMap AppViewModel::pcDetail(const QString& pcId) const {
    QVariantMap m;
    if (pcId.isEmpty()) { return m; }

    // Moonlight host branch
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id != pcId) { continue; }
        const QString sessionToken = moonlightSessionState(pcId, QString());
        const bool isLive = isMoonlightRowLive(sessionToken, row);
        const QString normalizedLinkState = normalizedMoonlightLinkState(isLive, row);
        const int own = model_->moonlight()->boundSlotCount(pcId);
        QVariantList boundList;
        for (const auto& s : model_->state().slotList) {
            if (model_->moonlight()->boundHostFor(s.id) == pcId) {
                QVariantMap b;
                b[QStringLiteral("slotId")] = s.id;
                b[QStringLiteral("name")] = s.name;
                b[QStringLiteral("emulateName")] = s.emulateName;
                b[QStringLiteral("usbDirect")] = s.usbDirect;
                b[QStringLiteral("bluetooth")] = s.bluetooth;
                boundList.append(b);
            }
        }
        const auto rememberedMoon = model_->moonlight()->rememberedHostInfo(pcId);
        m[QStringLiteral("id")] = row.id;
        m[QStringLiteral("kind")] = QStringLiteral("moonlight");
        m[QStringLiteral("label")] = row.name.isEmpty() ? row.ip : row.name;
        m[QStringLiteral("ip")] = row.ip;
        m[QStringLiteral("hostname")] = QString();
        m[QStringLiteral("httpPort")] =
            rememberedMoon.has_value() ? rememberedMoon->httpPort : models::kMoonlightHttpPort;
        m[QStringLiteral("remembered")] = rememberedMoon.has_value();
        m[QStringLiteral("udpPort")] = 47989;
        m[QStringLiteral("linkState")] = normalizedLinkState;
        m[QStringLiteral("liveLink")] = isLive;
        m[QStringLiteral("latencyText")] = QString();
        m[QStringLiteral("latencySamples")] = 0;
        m[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
        m[QStringLiteral("ownSlots")] = own;
        m[QStringLiteral("otherSlots")] = 0;
        m[QStringLiteral("settledProtocol")] = 0;
        m[QStringLiteral("compat")] = QStringLiteral("current");
        m[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
        m[QStringLiteral("pointerRefused")] = false;
        m[QStringLiteral("serverBusy")] = sessionToken == QLatin1String("busyOther");
        m[QStringLiteral("backendAvailable")] = true;
        m[QStringLiteral("lastCloseReason")] = -1;
        m[QStringLiteral("serverVersion")] = QString();
        m[QStringLiteral("backendName")] = QStringLiteral("moonlight");
        m[QStringLiteral("hostMic")] = false;
        m[QStringLiteral("hostSpeaker")] = false;
        m[QStringLiteral("hostHapticAudio")] = false;
        m[QStringLiteral("moonlightSessionState")] = sessionToken;
        m[QStringLiteral("moonlightTrust")] = moonlightTrust(pcId);
        m[QStringLiteral("moonlightAppName")] = row.appName;
        m[QStringLiteral("moonlightRunningApp")] = moonlightRunningAppName(pcId);
        m[QStringLiteral("moonlightRefusal")] = moonlightRefusalMessage(pcId);
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("boundControllers")] = boundList;
        const auto vendorEnum =
            dish::moonlight::parseVendorWireToken(row.vendorToken.toStdString());
        m[QStringLiteral("vendorToken")] =
            row.vendorToken.isEmpty() ? QStringLiteral("sunshine") : row.vendorToken;
        m[QStringLiteral("vendorDisplayName")] =
            QString::fromUtf8(dish::moonlight::vendorDisplayName(vendorEnum).data());
        m[QStringLiteral("webUiUrl")] = pcWebUiUrl(row.id);
        m[QStringLiteral("macAddress")] = macAddressForPc(row.id);
        m[QStringLiteral("canWake")] = canWakePc(row.id);
        m[QStringLiteral("supportsOtpPairing")] = row.supportsOtpPairing;
        m[QStringLiteral("viewOnlyPermission")] = row.viewOnlyPermission;
        m[QStringLiteral("hostSleepAllowed")] = false;
        return m;
    }

    // Satellite host branch
    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        if (QString::fromStdString(r.id) != pcId) { continue; }
        const auto* conn = model_->wifi()->get(pcId);
        const int ownSlots = hostBoundSlotCount(pcId);
        QVariantList boundList;
        for (const auto& s : model_->state().slotList) {
            if (s.boundConnectionId.has_value() && *s.boundConnectionId == pcId) {
                QVariantMap b;
                b[QStringLiteral("slotId")] = s.id;
                b[QStringLiteral("name")] = s.name;
                b[QStringLiteral("emulateName")] = s.emulateName;
                b[QStringLiteral("usbDirect")] = s.usbDirect;
                b[QStringLiteral("bluetooth")] = s.bluetooth;
                boundList.append(b);
            }
        }
        const auto mouseSv = reducer::mouseControlStatusToken(r.mouseControlStatus);
        QString rememberedHostname;
        int rememberedHttpPort = models::kDefaultHttpPort;
        bool isRememberedSat = false;
        for (const auto& rem : model_->wifi()->remembered()) {
            if (rem.id == pcId) {
                isRememberedSat = true;
                rememberedHostname = rem.hostname;
                rememberedHttpPort = rem.httpPort;
                break;
            }
        }
        m[QStringLiteral("id")] = pcId;
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = QString::fromStdString(r.label);
        m[QStringLiteral("ip")] = QString::fromStdString(r.ip);
        m[QStringLiteral("hostname")] = rememberedHostname;
        m[QStringLiteral("httpPort")] = rememberedHttpPort;
        m[QStringLiteral("remembered")] = isRememberedSat;
        m[QStringLiteral("udpPort")] = r.udpPort;
        m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
        m[QStringLiteral("chip")] = tokens::chipToken(r.chip);
        m[QStringLiteral("liveLink")] = reducer::isLiveLink(r.live);
        m[QStringLiteral("latencyText")] =
            r.latencySamples > 0
                ? QString::fromStdString(reducer::formatLatencyMs(r.latencyOneWayMs))
                : QString();
        m[QStringLiteral("latencySamples")] = r.latencySamples;
        m[QStringLiteral("maxControllers")] = r.maxControllers;
        m[QStringLiteral("ownSlots")] = ownSlots;
        m[QStringLiteral("otherSlots")] = r.otherSlots;
        m[QStringLiteral("settledProtocol")] = r.settledProtocol;
        m[QStringLiteral("compat")] = tokens::compatToken(r.compat);
        m[QStringLiteral("mouseControlStatus")] =
            QString::fromUtf8(mouseSv.data(), static_cast<qsizetype>(mouseSv.size()));
        m[QStringLiteral("pointerRefused")] = r.pointerRefused;
        m[QStringLiteral("serverBusy")] = r.serverBusy;
        m[QStringLiteral("backendAvailable")] = r.backendAvailable;
        m[QStringLiteral("lastCloseReason")] = r.lastCloseReason;
        m[QStringLiteral("serverVersion")] = QString::fromStdString(r.serverVersion);
        m[QStringLiteral("backendName")] = QString::fromStdString(r.backendName);
        m[QStringLiteral("hostMic")] = conn != nullptr && conn->hostMicAvailable();
        m[QStringLiteral("hostSpeaker")] = conn != nullptr && conn->hostSpeakerAvailable();
        m[QStringLiteral("hostHapticAudio")] = conn != nullptr && conn->hostHapticAudioAvailable();
        m[QStringLiteral("moonlightSessionState")] = QString();
        m[QStringLiteral("moonlightTrust")] = QString();
        m[QStringLiteral("moonlightAppName")] = QString();
        m[QStringLiteral("moonlightRunningApp")] = QString();
        m[QStringLiteral("moonlightRefusal")] = QString();
        m[QStringLiteral("discovered")] = true;
        m[QStringLiteral("paired")] = r.live != reducer::UiLinkState::Stale &&
                                      r.live != reducer::UiLinkState::Found &&
                                      model_->wifi()->hasPersistedPairing(pcId);
        m[QStringLiteral("boundControllers")] = boundList;
        m[QStringLiteral("vendorToken")] = QStringLiteral("satellite");
        m[QStringLiteral("vendorDisplayName")] = QStringLiteral("Dish Satellite");
        m[QStringLiteral("webUiUrl")] = QString();
        m[QStringLiteral("macAddress")] = macAddressForPc(pcId);
        m[QStringLiteral("canWake")] = canWakePc(pcId);
        m[QStringLiteral("supportsOtpPairing")] = false;
        m[QStringLiteral("viewOnlyPermission")] = false;
        m[QStringLiteral("hostSleepAllowed")] = false;
        return m;
    }

    // Discovered / unpaired Satellite host fallback so PcDetailPage can render
    // active pairing status and actions before a sharedKey is persisted.
    if (const auto target = model_->wifi()->resolveServerTarget(pcId); target.has_value()) {
        m[QStringLiteral("id")] = pcId;
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = target->name.isEmpty() ? target->ip : target->name;
        m[QStringLiteral("ip")] = target->ip;
        m[QStringLiteral("hostname")] = target->hostname;
        m[QStringLiteral("httpPort")] = target->httpPort;
        m[QStringLiteral("remembered")] = false;
        m[QStringLiteral("udpPort")] = target->udpPort;
        m[QStringLiteral("linkState")] = QStringLiteral("found");
        m[QStringLiteral("chip")] = QStringLiteral("found");
        m[QStringLiteral("liveLink")] = false;
        m[QStringLiteral("latencyText")] = QString();
        m[QStringLiteral("latencySamples")] = 0;
        m[QStringLiteral("maxControllers")] = reducer::kDefaultSatelliteMaxControllers;
        m[QStringLiteral("ownSlots")] = 0;
        m[QStringLiteral("otherSlots")] = 0;
        m[QStringLiteral("settledProtocol")] = 0;
        m[QStringLiteral("compat")] = QStringLiteral("current");
        m[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
        m[QStringLiteral("pointerRefused")] = false;
        m[QStringLiteral("serverBusy")] = false;
        m[QStringLiteral("backendAvailable")] = true;
        m[QStringLiteral("lastCloseReason")] = -1;
        m[QStringLiteral("serverVersion")] = QString();
        m[QStringLiteral("backendName")] = QString();
        m[QStringLiteral("hostMic")] = false;
        m[QStringLiteral("hostSpeaker")] = false;
        m[QStringLiteral("hostHapticAudio")] = false;
        m[QStringLiteral("moonlightSessionState")] = QString();
        m[QStringLiteral("moonlightTrust")] = QString();
        m[QStringLiteral("moonlightAppName")] = QString();
        m[QStringLiteral("moonlightRunningApp")] = QString();
        m[QStringLiteral("moonlightRefusal")] = QString();
        m[QStringLiteral("discovered")] = true;
        m[QStringLiteral("paired")] = false;
        m[QStringLiteral("boundControllers")] = QVariantList{};
        return m;
    }
    return m;
}

QVariantMap AppViewModel::slotDetail(const QString& slotId) const {
    QVariantMap m;
    const QString liveId = resolveLiveSlotId(slotId);
    const QString resolved = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(resolved);
    if (slot == nullptr) { return m; }
    const QString moonHost = model_->moonlight()->boundHostFor(slot->id);
    const bool isMoon = !moonHost.isEmpty();
    const QString boundId = isMoon ? moonHost : slot->boundConnectionId.value_or(QString());
    QString boundLabel;
    bool live = false;
    if (isMoon) {
        boundLabel = moonlightHostLabel(model_, moonHost);
        live = moonlightSessionState(moonHost, slot->id) == QLatin1String("live");
    } else if (slot->boundStatus.has_value()) {
        boundLabel = slot->boundStatus->label;
        live = slot->bindingStatus() == reducer::BindingStatus::Confirmed;
    }
    const auto hw = model_->slotHardware(slot->id);
    m[QStringLiteral("slotId")] = slot->id;
    m[QStringLiteral("resolvedSlotId")] = slot->id;
    m[QStringLiteral("name")] = slot->name;
    m[QStringLiteral("vendorId")] = slot->vendorId;
    m[QStringLiteral("productId")] = slot->productId;
    m[QStringLiteral("usbDirect")] = slot->usbDirect;
    m[QStringLiteral("bluetooth")] = slot->bluetooth;
    m[QStringLiteral("pathSupported")] = slot->pathSupported;
    m[QStringLiteral("desiredPath")] = slot->desiredPath == reducer::PathChoice::Direct
                                           ? QStringLiteral("direct")
                                           : QStringLiteral("standard");
    m[QStringLiteral("verifiedModel")] = slot->verifiedModel;
    m[QStringLiteral("remappable")] = slot->remappable;
    m[QStringLiteral("bindable")] = slot->bindable;
    m[QStringLiteral("waitingForController")] = slot->waitingForController;
    m[QStringLiteral("bound")] = !boundId.isEmpty();
    m[QStringLiteral("boundConnectionId")] = boundId;
    m[QStringLiteral("boundHostKind")] =
        isMoon ? QStringLiteral("moonlight")
               : (!boundId.isEmpty() ? QStringLiteral("satellite") : QString());
    m[QStringLiteral("boundLabel")] = boundLabel;
    m[QStringLiteral("boundLive")] = live;
    const auto registration = slot->bindingStatus();
    m[QStringLiteral("canRetryBinding")] =
        !isMoon && (registration == reducer::BindingStatus::Full ||
                    registration == reducer::BindingStatus::Refused ||
                    registration == reducer::BindingStatus::BackendUnavailable ||
                    registration == reducer::BindingStatus::ReplugFailed);
    m[QStringLiteral("emulateName")] = slot->emulateName;
    m[QStringLiteral("batteryLevel")] = slot->capabilities.batteryLevel;
    m[QStringLiteral("batteryStatus")] = slot->capabilities.batteryStatus;
    m[QStringLiteral("hasMotion")] = slot->capabilities.hasMotion;
    m[QStringLiteral("hasTouchpad")] = slot->capabilities.hasTouchpad;
    m[QStringLiteral("hasRumble")] = slot->capabilities.hasRumble;
    m[QStringLiteral("hasTriggerRumble")] = hw.hasTriggerRumble;
    m[QStringLiteral("hasLightbar")] = slot->capabilities.hasLightbar;
    m[QStringLiteral("hasMic")] = model_->slotCarriesMicSource(slot->id);
    m[QStringLiteral("hasSpeaker")] = model_->slotCarriesSpeakerSink(slot->id);
    m[QStringLiteral("hasHapticAudio")] = model_->slotCarriesHapticSink(slot->id);
    m[QStringLiteral("hasTriggerEffects")] = hw.hasTriggerEffects;
    m[QStringLiteral("hasPlayerLeds")] = hw.hasPlayerLeds;
    m[QStringLiteral("hasExtendedButtons")] = hw.hasExtendedButtons;
    m[QStringLiteral("micArmed")] = slot->micArmed;
    m[QStringLiteral("micMuted")] = slot->micMuted;
    m[QStringLiteral("gamepadHz")] = slot->liveRates.gamepadHz;
    m[QStringLiteral("directPollHz")] = slot->liveRates.directPollHz;
    m[QStringLiteral("steamTrackpads")] = steamTrackpadsFor(slot->id);
    m[QStringLiteral("trackpadPick")] = trackpadPickFor(slot->id);
    m[QStringLiteral("trackpadPickChoices")] = trackpadPickChoicesFor(slot->id);
    m[QStringLiteral("touchpadMode")] =
        boundId.isEmpty() ? QStringLiteral("pad") : touchpadModeFor(boundId);
    m[QStringLiteral("motionOn")] = motionEnabledFor(slot->id);
    m[QStringLiteral("rumbleOn")] = rumbleEnabledFor(slot->id);
    m[QStringLiteral("lightbarOn")] = lightbarEnabledFor(slot->id);
    m[QStringLiteral("micOn")] = micEnabledFor(slot->id);
    m[QStringLiteral("speakerOn")] = speakerEnabledFor(slot->id);
    return m;
}

QString AppViewModel::slotPathPhase(const QString& slotId) const {
    const QString liveId = resolveLiveSlotId(slotId);
    const QString resolved = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(resolved);
    if (slot == nullptr) { return QStringLiteral("routed"); }
    return tokens::pathPhaseToken(slot->pathPhase);
}

QVariantMap AppViewModel::sessionHeaderSummary() const {
    const QVariantList pcs = unifiedPcCards();
    int liveCount = 0;
    int pairedCount = 0;
    int connectingCount = 0;
    int warningCount = 0;
    int errorCount = 0;
    QString firstLiveLabel;
    QString firstPairedLabel;
    QVariantList liveEntries;
    for (const QVariant& v : pcs) {
        const QVariantMap pc = v.toMap();
        const QString state = pc.value(QStringLiteral("linkState")).toString();
        const bool isLive = pc.value(QStringLiteral("liveLink")).toBool();
        const bool isPaired = pc.value(QStringLiteral("paired")).toBool();
        const bool busy = pc.value(QStringLiteral("serverBusy")).toBool();
        const bool backendOk = pc.value(QStringLiteral("backendAvailable"), true).toBool();
        if (isPaired) {
            ++pairedCount;
            if (firstPairedLabel.isEmpty()) {
                firstPairedLabel = pc.value(QStringLiteral("label")).toString();
            }
        }
        if (isLive) {
            ++liveCount;
            if (firstLiveLabel.isEmpty()) {
                firstLiveLabel = pc.value(QStringLiteral("label")).toString();
            }
            if (state == QLatin1String("unstable") || !backendOk) { ++warningCount; }
            liveEntries.append(pc);
        } else if (state == QLatin1String("connecting")) {
            ++connectingCount;
            liveEntries.append(pc);
        } else if ((state == QLatin1String("stale") || busy ||
                    pc.value(QStringLiteral("moonlightSessionState")) ==
                        QStringLiteral("dropped")) &&
                   !pc.value(QStringLiteral("boundControllers")).toList().isEmpty()) {
            liveEntries.append(pc);
            ++errorCount;
        }
    }

    QString stateToken = QStringLiteral("idle");
    if (errorCount > 0) {
        stateToken = QStringLiteral("error");
    } else if (liveCount > 0 && warningCount > 0) {
        stateToken = QStringLiteral("warning");
    } else if (liveCount > 1) {
        stateToken = QStringLiteral("multiLive");
    } else if (liveCount == 1) {
        stateToken =
            streamingSlotCount_ > 0 ? QStringLiteral("streaming") : QStringLiteral("connectedIdle");
    } else if (connectingCount > 0) {
        stateToken = QStringLiteral("connecting");
    }

    QVariantMap out;
    out[QStringLiteral("stateToken")] = stateToken;
    out[QStringLiteral("liveCount")] = liveCount;
    out[QStringLiteral("pairedCount")] = pairedCount;
    out[QStringLiteral("totalCount")] = static_cast<int>(pcs.size());
    out[QStringLiteral("streamingCount")] = streamingSlotCount_;
    out[QStringLiteral("hasActiveStream")] =
        streamingSlotCount_ > 0 || model_->moonlight()->hasActiveSession();
    out[QStringLiteral("activeLabel")] = firstLiveLabel;
    out[QStringLiteral("firstPairedLabel")] = firstPairedLabel;
    out[QStringLiteral("hasWarning")] = warningCount > 0;
    out[QStringLiteral("hasError")] = errorCount > 0;
    out[QStringLiteral("keepAwakeReach")] = keepAwakeReach_;
    out[QStringLiteral("entries")] = liveEntries;
    return out;
}

void AppViewModel::cancelCustomConnection() {
    ++customConnGeneration_;
    model_->wifi()->cancelCustomConnect();
    model_->moonlight()->cancelCustomProbe();
    if (customConnectionBusy_) {
        customConnectionBusy_ = false;
        emit customConnectionChanged();
    }
}

bool AppViewModel::addManualSatellite(const QString& ip, const QString& name, int udpPort) {
    return addCustomConnection(QStringLiteral("satellite"), ip, name, udpPort);
}

bool AppViewModel::addCustomConnection(const QString& transport, const QString& address,
                                       const QString& name, int udpPort) {
    cancelCustomConnection();
    const std::uint64_t gen = ++customConnGeneration_;
    const QString cleanTransport = (transport == QLatin1String("moonlight"))
                                       ? QStringLiteral("moonlight")
                                       : QStringLiteral("satellite");
    customConnectionBusy_ = true;
    emit customConnectionChanged();

    struct SyncTrack {
        bool settled = false;
        bool ok = true;
    };
    auto sync = std::make_shared<SyncTrack>();
    if (cleanTransport == QLatin1String("moonlight")) {
        model_->moonlight()->probeCustomHost(
            address, name,
            [this, gen, sync](const net::MoonlightManager::CustomMoonlightResult& res) {
                if (gen != customConnGeneration_) { return; }
                sync->settled = true;
                sync->ok = res.ok;
                if (customConnectionBusy_) {
                    customConnectionBusy_ = false;
                    emit customConnectionChanged();
                }
                emit customConnectionFinished(res.ok, QStringLiteral("moonlight"), res.hostId,
                                              res.hostLabel, res.needsPairing, res.errorMessage);
            });
    } else {
        model_->wifi()->connectCustomAddress(
            address, name,
            [this, gen, sync](const net::WifiConnectionManager::CustomSatelliteResult& res) {
                if (gen != customConnGeneration_) { return; }
                sync->settled = true;
                sync->ok = res.ok;
                if (customConnectionBusy_) {
                    customConnectionBusy_ = false;
                    emit customConnectionChanged();
                }
                emit customConnectionFinished(res.ok, QStringLiteral("satellite"), res.serverId,
                                              res.serverLabel, res.needsPairing, res.errorMessage);
            },
            udpPort);
    }
    return sync->settled ? sync->ok : true;
}

// ── Binding-draft helpers ───────────────────────────────────────────────────

QString AppViewModel::resolveSlotIdForBind(const QString& slotId) const {
    return resolveLiveSlotIdInternal(slotId, /*requireBindable=*/true, /*preferDirectTwin=*/true);
}

QVariantList AppViewModel::destinationCandidatesForSlot(const QString& slotId) const {
    QVariantList out;
    const QString liveId = resolveLiveSlotId(slotId);
    const QString target = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(target);
    const QString boundMoonId = model_->moonlight()->boundHostFor(target);
    const QString boundSatId = boundMoonId.isEmpty() && slot != nullptr
                                   ? slot->boundConnectionId.value_or(QString())
                                   : QString();

    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        const QString id = QString::fromStdString(r.id);
        const auto* conn = model_->wifi()->get(id);
        const bool isOwnBinding = !boundSatId.isEmpty() && boundSatId == id;
        bool boundElsewhere = false;
        if (!r.boundSlotId.empty()) {
            const QString bId = QString::fromStdString(r.boundSlotId);
            const QString resolvedBound = resolveLiveSlotId(bId);
            boundElsewhere = bId != target && bId != slotId && resolvedBound != target;
        }
        const int ownSlots = hostBoundSlotCount(id);
        const bool liveLink = reducer::isLiveLink(r.live);
        const bool atCapacity = (ownSlots + r.otherSlots) >= r.maxControllers;
        const bool ready = !boundElsewhere && liveLink && (!atCapacity || isOwnBinding);
        const bool available = !boundElsewhere && (liveLink || isOwnBinding);

        QVariantMap m;
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = QString::fromStdString(r.label);
        m[QStringLiteral("ip")] = QString::fromStdString(r.ip);
        m[QStringLiteral("udpPort")] = r.udpPort;
        m[QStringLiteral("dotColor")] = tokens::dotToken(r.dotColor);
        m[QStringLiteral("glyph")] = tokens::glyphToken(r.glyph);
        m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
        m[QStringLiteral("chip")] = tokens::chipToken(r.chip);
        m[QStringLiteral("liveLink")] = liveLink;
        m[QStringLiteral("latencyText")] =
            r.latencySamples > 0
                ? QString::fromStdString(reducer::formatLatencyMs(r.latencyOneWayMs))
                : QString();
        m[QStringLiteral("latencySamples")] = r.latencySamples;
        m[QStringLiteral("tier")] = tokens::tierToken(r.tier);
        m[QStringLiteral("compat")] = tokens::compatToken(r.compat);
        m[QStringLiteral("ownSlots")] = ownSlots;
        m[QStringLiteral("otherSlots")] = r.otherSlots;
        m[QStringLiteral("maxControllers")] = r.maxControllers;
        m[QStringLiteral("available")] = available;
        m[QStringLiteral("paired")] = true;
        m[QStringLiteral("ready")] = ready;
        m[QStringLiteral("boundElsewhere")] = boundElsewhere;
        m[QStringLiteral("isOwnBinding")] = isOwnBinding;
        m[QStringLiteral("emulateType")] = emulateCurrentTypeForHost(id, target);
        m[QStringLiteral("hasLastUsed")] = hasPerPcEmulateMemory(id, target);
        m[QStringLiteral("hostMic")] = conn != nullptr && conn->hostMicAvailable();
        m[QStringLiteral("hostSpeaker")] = false;
        m[QStringLiteral("serverBusy")] = r.serverBusy;
        m[QStringLiteral("backendAvailable")] = r.backendAvailable;
        m[QStringLiteral("displacedSlotName")] =
            (!isOwnBinding && !boundElsewhere && atCapacity) ? displacedSlotName(id) : QString();
        const auto mouseSv = reducer::mouseControlStatusToken(r.mouseControlStatus);
        m[QStringLiteral("mouseControlStatus")] =
            QString::fromUtf8(mouseSv.data(), static_cast<qsizetype>(mouseSv.size()));
        out.append(m);
    }

    for (const auto& row : model_->moonlight()->hostRows()) {
        const QString session = moonlightSessionState(row.id, target);
        const bool blocksApply = moonlightSessionBlocksApply(row.id, target);
        const bool isProblem = moonlightSessionIsProblem(row.id, target);
        const int ownSlots = model_->moonlight()->boundSlotCount(row.id);
        const bool isOwnBinding = !boundMoonId.isEmpty() && boundMoonId == row.id;
        const bool isLive = isMoonlightRowLive(session, row);
        const QString normalizedLinkState = normalizedMoonlightLinkState(isLive, row);
        const bool reachableState =
            isLive || row.discovered || session == QLatin1String("joining") ||
            session == QLatin1String("newSession") || session == QLatin1String("appsLoading") ||
            session == QLatin1String("noApps");
        const bool ready = row.paired && !blocksApply && !isProblem && reachableState;

        QVariantMap m;
        m[QStringLiteral("id")] = row.id;
        m[QStringLiteral("kind")] = QStringLiteral("moonlight");
        m[QStringLiteral("label")] = row.name.isEmpty() ? row.ip : row.name;
        m[QStringLiteral("ip")] = row.ip;
        m[QStringLiteral("dotColor")] =
            isLive ? QStringLiteral("success")
                   : ((isProblem || blocksApply)
                          ? QStringLiteral("warning")
                          : (row.paired && row.discovered ? QStringLiteral("success")
                                                          : QStringLiteral("muted")));
        m[QStringLiteral("glyph")] = QStringLiteral("moonlight");
        m[QStringLiteral("linkState")] = normalizedLinkState;
        m[QStringLiteral("liveLink")] = isLive;
        m[QStringLiteral("latencyText")] = QString();
        m[QStringLiteral("latencySamples")] = 0;
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
        m[QStringLiteral("compat")] = QStringLiteral("current");
        m[QStringLiteral("ownSlots")] = ownSlots;
        m[QStringLiteral("otherSlots")] = 0;
        m[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
        m[QStringLiteral("available")] = true;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("ready")] = ready;
        m[QStringLiteral("boundElsewhere")] = false;
        m[QStringLiteral("isOwnBinding")] = isOwnBinding;
        m[QStringLiteral("emulateType")] =
            isOwnBinding ? moonlightBindingType(target) : models::kMoonlightDeviceAuto;
        m[QStringLiteral("resolvedAutoType")] = moonlightResolvedAutoType(target);
        m[QStringLiteral("hasLastUsed")] = false;
        m[QStringLiteral("moonlightSessionState")] = session;
        m[QStringLiteral("moonlightSessionBlocksApply")] = blocksApply;
        m[QStringLiteral("moonlightSessionIsProblem")] = isProblem;
        m[QStringLiteral("moonlightTrust")] = moonlightTrust(row.id);
        m[QStringLiteral("moonlightAppName")] = row.appName;
        m[QStringLiteral("moonlightRunningApp")] = moonlightRunningAppName(row.id);
        m[QStringLiteral("moonlightRefusal")] = moonlightRefusalMessage(row.id);
        m[QStringLiteral("phase")] = row.phaseToken;
        out.append(m);
    }

    return out;
}

QVariantMap AppViewModel::smartPreselectionForSlot(const QString& slotId) const {
    QVariantMap out;
    const QString liveId = resolveLiveSlotId(slotId);
    const QString target = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(target);
    const QString boundMoon = model_->moonlight()->boundHostFor(target);
    const QString boundSat = boundMoon.isEmpty() && slot != nullptr
                                 ? slot->boundConnectionId.value_or(QString())
                                 : QString();
    const bool currentlyBound = !boundMoon.isEmpty() || !boundSat.isEmpty();

    const QVariantList rawCandidates = destinationCandidatesForSlot(target);
    std::vector<reducer::DestinationCandidate> candidates;
    candidates.reserve(static_cast<std::size_t>(rawCandidates.size()));
    for (const auto& entry : rawCandidates) {
        const QVariantMap map = entry.toMap();
        reducer::DestinationCandidate c;
        c.id = map.value(QStringLiteral("id")).toString().toStdString();
        c.kind = map.value(QStringLiteral("kind")).toString() == QLatin1String("moonlight")
                     ? reducer::DestinationKind::Moonlight
                     : reducer::DestinationKind::Satellite;
        c.paired = map.value(QStringLiteral("paired")).toBool();
        c.ready = map.value(QStringLiteral("ready")).toBool();
        candidates.push_back(std::move(c));
    }

    const auto res = reducer::preselectUnboundDestination(currentlyBound, candidates);
    out[QStringLiteral("autoSelected")] = res.autoSelected;
    if (res.autoSelected) {
        const QString hostId = QString::fromStdString(res.hostId);
        const bool isMoon = res.hostKind == reducer::DestinationKind::Moonlight;
        out[QStringLiteral("hostId")] = hostId;
        out[QStringLiteral("hostKind")] =
            isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
        out[QStringLiteral("emulateType")] =
            isMoon ? models::kMoonlightDeviceAuto : emulateCurrentTypeForHost(hostId, target);
        out[QStringLiteral("hasLastUsed")] = isMoon ? false : hasPerPcEmulateMemory(hostId, target);
    } else {
        out[QStringLiteral("hostId")] =
            currentlyBound ? (boundMoon.isEmpty() ? boundSat : boundMoon) : QString();
        out[QStringLiteral("hostKind")] =
            !boundMoon.isEmpty() ? QStringLiteral("moonlight")
                                 : (!boundSat.isEmpty() ? QStringLiteral("satellite") : QString());
        out[QStringLiteral("emulateType")] = 0;
        out[QStringLiteral("hasLastUsed")] = false;
    }
    return out;
}

bool AppViewModel::isVerifiedModel(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    return slot != nullptr && slot->verifiedModel;
}

QString AppViewModel::touchpadModeFor(const QString& connectionId) const {
    const auto pick = model_->touchpadModeStore()->modeFor(connectionId.toStdString());
    const bool hostAdvertisesMouse =
        reducer::hostAdvertisesMouseControl(model_->catalogHostFeatures(connectionId));
    return touchpadChoiceForPick(pick, reducer::mouseModeAvailable(hostAdvertisesMouse));
}

void AppViewModel::setTouchpadMode(const QString& connectionId, const QString& mode) {
    if (connectionId.isEmpty()) { return; }
    const auto pick = touchpadPickForChoice(mode);
    if (!pick.has_value()) { return; } // unrecognised mode, forward-compat no-op
    model_->touchpadModeStore()->setMode(connectionId.toStdString(), *pick);
}

QVariantMap AppViewModel::bindingFeatures(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr) { return {}; }
    const QString moon = model_->moonlight()->boundHostFor(slotId);
    const bool isMoon = !moon.isEmpty();
    const QString hostId = isMoon ? moon : slot->boundConnectionId.value_or(QString());
    if (hostId.isEmpty()) { return {}; }
    const QString kind = isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    const int type = isMoon ? moonlightBindingType(slotId) : model_->currentTypeFor(slotId);
    const QString path = slot->usbDirect ? QStringLiteral("direct") : QStringLiteral("standard");
    const int touchpad = touchpadRoutingFor(slotId) == QLatin1String("pad") ? 1 : 0;
    const bool micLive = slot->micArmed && !slot->micMuted;
    const auto rows = canonicalCapabilityForCandidate(
        slotId, type, kind, hostId, path, motionEnabledFor(slotId), rumbleEnabledFor(slotId),
        touchpad, micEnabledFor(slotId), speakerEnabledFor(slotId));
    return activeDirections(rows, micLive);
}

QVariantList AppViewModel::savedConnectionCards(const bool availableOnly) const {
    QList<ConnectionCard> cards;
    const auto names = connectionModel_.roleNames();
    for (int i = 0; i < connectionModel_.count(); ++i) {
        const auto index = connectionModel_.index(i);
        QVariantMap row;
        for (auto role = names.cbegin(); role != names.cend(); ++role) {
            row.insert(QString::fromLatin1(role.value()), connectionModel_.data(index, role.key()));
        }
        const auto link = row.value(QStringLiteral("linkState")).toString();
        const auto id = row.value(QStringLiteral("connectionId")).toString();
        if (link == QLatin1String("found") || !model_->wifi()->hasPersistedPairing(id)) {
            continue;
        }
        row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
        row[QStringLiteral("kind")] = QStringLiteral("satellite");
        const bool live = row.value(QStringLiteral("liveLink")).toBool();
        const bool ready = link == QLatin1String("ready");
        const int active = row.value(QStringLiteral("ownSlots")).toInt();
        const int other = row.value(QStringLiteral("otherSlots")).toInt();
        const int capacity = row.value(QStringLiteral("maxControllers")).toInt();
        const bool busy = row.value(QStringLiteral("serverBusy")).toBool();
        cards.append({row, live, ready, active, other, capacity, busy});
    }
    const auto bindings = model_->moonlight()->activeBindings();
    for (const auto& host : model_->moonlight()->hostRows()) {
        if (!host.paired) { continue; }
        const auto state = moonlightSessionState(host.id, QString());
        const bool live = isMoonlightRowLive(state, host);
        const bool ready = host.discovered && state != QLatin1String("dropped");
        const bool busy = state == QLatin1String("busyOther") || state == QLatin1String("hostFull");
        const auto hostId = host.id.toStdString();
        const auto active =
            std::count_if(bindings.begin(), bindings.end(),
                          [&hostId](const auto& binding) { return binding.hostId == hostId; });
        QVariantMap row;
        row[QStringLiteral("connectionId")] = host.id;
        row[QStringLiteral("pcKey")] = QStringLiteral("moonlight:") + host.id;
        row[QStringLiteral("kind")] = QStringLiteral("moonlight");
        row[QStringLiteral("label")] = host.name.isEmpty() ? host.ip : host.name;
        row[QStringLiteral("ip")] = host.ip;
        row[QStringLiteral("liveLink")] = live;
        row[QStringLiteral("linkState")] = normalizedMoonlightLinkState(live, host);
        row[QStringLiteral("moonlightSessionState")] = state;
        row[QStringLiteral("ownSlots")] = model_->moonlight()->boundSlotCount(host.id);
        row[QStringLiteral("otherSlots")] = 0;
        row[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
        row[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
        row[QStringLiteral("serverBusy")] = busy;
        cards.append({row, live, ready, static_cast<int>(active), 0,
                      reducer::kMoonlightMaxControllers, busy});
    }
    return connectionCards(std::move(cards), availableOnly);
}

QString AppViewModel::touchpadRoutingFor(const QString& slotId) const {
    // The satellite table wins, as it does for the Home rows: a Moonlight record
    // can outlive a later satellite bind.
    const bool boundToSatellite = model_->hub()->bindings().contains(slotId);
    const auto moonlightBinding = model_->moonlight()->binding(slotId);
    const bool boundToMoonlight = !boundToSatellite && moonlightBinding.has_value();
    if (!boundToMoonlight) { return touchpadChoiceForMode(model_->declaredTouchpadMode(slotId)); }
    const auto hostPick =
        model_->touchpadModeStore()->modeFor(moonlightBinding->hostId.toStdString());
    return moonlightTouchpadRoutingOf(slotById(slotId), moonlightBinding->controllerType, hostPick);
}

bool AppViewModel::motionEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::MotionEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->motionEnabledStore()->isEnabled(target.toStdString());
}

QString AppViewModel::steamTrackpadsFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    return steamTrackpadsToken(model_->steamTrackpadsFor(live.isEmpty() ? slotId : live));
}

QString AppViewModel::trackpadPickFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    return trackpadPickToken(model_->trackpadPickFor(live.isEmpty() ? slotId : live));
}

QStringList AppViewModel::trackpadPickChoicesFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const QString connectionId = model_->hub()->bindings().value(target);
    const bool hostAdvertisesMouse =
        reducer::hostAdvertisesMouseControl(model_->catalogHostFeatures(connectionId));
    return trackpadPickTokens(reducer::offeredTrackpadPicks(
        model_->steamTrackpadsFor(target), reducer::mouseModeAvailable(hostAdvertisesMouse)));
}

int AppViewModel::trackpadPickDraftModeFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    return trackpadPickDraftMode(model_->trackpadPickFor(live.isEmpty() ? slotId : live));
}

void AppViewModel::setTrackpadPick(const QString& slotId, const QString& pick) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    model_->setSlotTrackpadPick(live.isEmpty() ? slotId : live, pick.toStdString());
}

bool AppViewModel::rumbleEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::RumbleEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    return model_->rumbleEnabledStore()->isEnabled(live.isEmpty() ? slotId : live);
}

void AppViewModel::setRumbleEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->rumbleEnabledStore()->setEnabled(target, on);
    if (target != slotId) { model_->rumbleEnabledStore()->setEnabled(slotId, on); }
}

bool AppViewModel::lightbarEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::LightbarEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    return model_->lightbarEnabledStore()->isEnabled(live.isEmpty() ? slotId : live);
}

void AppViewModel::setLightbarEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->lightbarEnabledStore()->setEnabled(target, on);
    if (target != slotId) { model_->lightbarEnabledStore()->setEnabled(slotId, on); }
}

bool AppViewModel::micEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::MicEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->micEnabledStore()->isEnabled(target.toStdString());
}

void AppViewModel::setMicEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->micEnabledStore()->setEnabled(target.toStdString(), on);
    if (target != slotId) { model_->micEnabledStore()->setEnabled(slotId.toStdString(), on); }
}

bool AppViewModel::speakerEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::SpeakerEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->speakerEnabledStore()->isEnabled(target.toStdString());
}

void AppViewModel::setSpeakerEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->speakerEnabledStore()->setEnabled(target.toStdString(), on);
    if (target != slotId) { model_->speakerEnabledStore()->setEnabled(slotId.toStdString(), on); }
}

void AppViewModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty()) { return; }
    model_->toggleSlotMicMute(slotId);
}

void AppViewModel::toggleAllMics() { model_->toggleAllMics(); }

QString AppViewModel::micIndicator() const {
    return tokens::micIndicatorToken(model_->micIndicator());
}

QString AppViewModel::discoverySourceFor(const QString& serverId) const {
    for (const auto& s : model_->wifi()->discoveredServers()) {
        if (s.id() == serverId) { return models::discoverySourceLabel(s.source); }
    }
    return {};
}

// ── Apply ───────────────────────────────────────────────────────────────────

bool AppViewModel::applyInFlight() const { return reducer::applyInFlight(apply_); }
bool AppViewModel::applyCancellable() const { return reducer::applyCancellable(apply_); }
QString AppViewModel::applyConnectionState() const { return applyStepToken(apply_.connection); }
QString AppViewModel::applyDestinationState() const { return applyStepToken(apply_.destination); }

void AppViewModel::applyBinding(const QString& slotId, const QString& connectionId, int type,
                                const QString& desiredPath, bool motionOn, bool rumbleOn,
                                int touchpadMode, bool micOn, bool speakerOn) {
    if (applyInFlight()) { return; } // one run at a time; the overlay is modal

    // Re-resolve before anything is written: an earlier path switch can have
    // retired the id the page opened with, and binding a dead id silently does
    // nothing.
    const QString resolved = resolveSlotIdForBind(slotId);
    if (resolved.isEmpty()) {
        apply_ = reducer::ApplyState{};
        emit applyChanged();
        emit applyFinished(false, QStringLiteral("slotGone"), false);
        return;
    }

    const auto* slot = slotById(resolved);
    const bool wantsDirect = desiredPath == QLatin1String("direct");
    bool needsPathSwitch = false;
    if (slot != nullptr && slot->pathSupported && !slot->bluetooth &&
        (desiredPath == QLatin1String("direct") || desiredPath == QLatin1String("standard"))) {
        const bool currentlyDirect = slot->desiredPath == reducer::PathChoice::Direct;
        needsPathSwitch = currentlyDirect != wantsDirect;
    }

    if (isMoonlightHost(connectionId) && !needsPathSwitch) {
        // A Moonlight host's rumble reaches the pad through the same switch.
        setRumbleEnabled(resolved, rumbleOn);
        applyMoonlightBinding(resolved, connectionId, type);
        return;
    }

    applySlotId_ = resolved;
    applyConnectionId_ = connectionId;
    applyType_ = type;
    applyMotionOn_ = motionOn;
    applyRumbleOn_ = rumbleOn;
    applyTouchpadMode_ = touchpadMode;
    applyMicOn_ = micOn;
    applySpeakerOn_ = speakerOn;

    applyRollback_ = ApplyRollback{};
    applyRollback_.priorSlotId = resolved;
    applyRollback_.priorMoonlight = model_->moonlight()->binding(resolved);
    const auto priorBindings = model_->hub()->bindings();
    applyRollback_.priorBoundConnectionId = priorBindings.value(resolved);
    if (!connectionId.isEmpty()) {
        for (auto it = priorBindings.cbegin(); it != priorBindings.cend(); ++it) {
            if (it.value() == connectionId && it.key() != resolved) {
                applyRollback_.displacedSlotId = it.key();
                break;
            }
        }
    }
    applyRollback_.priorTypeOnInitialSlot =
        model_->typeStore()->typeFor(connectionId.toStdString(), resolved.toStdString());
    applyRollback_.priorMotionOn = motionEnabledFor(resolved);
    applyRollback_.priorRumbleOn = rumbleEnabledFor(resolved);
    applyRollback_.priorTouchpadMode =
        model_->touchpadModeStore()->modeFor(connectionId.toStdString());
    applyRollback_.priorMicOn = micEnabledFor(resolved);
    applyRollback_.priorSpeakerOn = speakerEnabledFor(resolved);

    dispatchApply(reducer::apply_event::Start{needsPathSwitch, wantsDirect});
    applyTickTimer_->start();
    if (needsPathSwitch) {
        applyPathTimer_->start();
        setSlotPath(resolved, desiredPath);
        return; // the tick sees the FSM settle and hands off to the bind
    }
    beginApplyBind();
}

void AppViewModel::beginApplyBind() {
    if (isMoonlightHost(applyConnectionId_)) {
        setRumbleEnabled(applySlotId_, applyRumbleOn_);
        applyMoonlightBinding(applySlotId_, applyConnectionId_, applyType_);
        return;
    }
    if (applySlotId_ != applyRollback_.priorSlotId) {
        applyRollback_.priorTypeOnLiveSlot = model_->typeStore()->typeFor(
            applyConnectionId_.toStdString(), applySlotId_.toStdString());
    }
    applyRollback_.bindStarted = true;
    // Every setting is written BEFORE the binding, because ConnectionHub::bind
    // resolves the type, the motion grant and the touchpad mode while it builds
    // the descriptor. One PUT then carries the whole draft; writing them after
    // would re-attach the slot once per setting. The type goes straight into the
    // store because AppModel::setSlotControllerType needs an existing binding
    // and would bind a second time.
    if (applyType_ >= 0) {
        model_->typeStore()->setType(applyConnectionId_.toStdString(), applySlotId_.toStdString(),
                                     applyType_);
    }
    setMotionEnabled(applySlotId_, applyMotionOn_);
    if (const auto choice = touchpadChoiceForDraftMode(applyTouchpadMode_)) {
        setTouchpadMode(applyConnectionId_, *choice);
    }
    setRumbleEnabled(applySlotId_, applyRumbleOn_);
    setMicEnabled(applySlotId_, applyMicOn_);
    setSpeakerEnabled(applySlotId_, applySpeakerOn_);
    // Forget first: a route change can re-enter the standing-binding reconciler.
    auto* const moon = model_->moonlight();
    moon->forgetBinding(applySlotId_);
    moon->unbindSlot(applySlotId_);
    if (applySlotId_ != applyRollback_.priorSlotId) {
        moon->forgetBinding(applyRollback_.priorSlotId);
        moon->unbindSlot(applyRollback_.priorSlotId);
    }
    bindSlot(applySlotId_, applyConnectionId_);
    applyBindTimer_->start();
}

void AppViewModel::rollbackHalfAppliedBinding(const ApplyRollback& rollback,
                                              const QString& attemptedConnId,
                                              const QString& activeSlotId, bool revertDirect,
                                              const QString& slotToRevert) {
    const auto restoreType = [this, &attemptedConnId](const QString& slotKey,
                                                      const std::optional<int>& prior) {
        if (slotKey.isEmpty() || attemptedConnId.isEmpty()) { return; }
        if (prior.has_value()) {
            model_->typeStore()->setType(attemptedConnId.toStdString(), slotKey.toStdString(),
                                         *prior);
        } else {
            model_->typeStore()->clear(attemptedConnId.toStdString(), slotKey.toStdString());
        }
    };
    const auto restoreSwitches = [this, &rollback](const QString& slotKey) {
        if (slotKey.isEmpty()) { return; }
        setMotionEnabled(slotKey, rollback.priorMotionOn);
        setRumbleEnabled(slotKey, rollback.priorRumbleOn);
        setMicEnabled(slotKey, rollback.priorMicOn);
        setSpeakerEnabled(slotKey, rollback.priorSpeakerOn);
    };

    const bool rollBackSatelliteBind =
        rollback.bindStarted && !activeSlotId.isEmpty() && !isMoonlightHost(attemptedConnId);

    if (rollBackSatelliteBind) {
        model_->hub()->unbind(activeSlotId);
        if (!rollback.priorSlotId.isEmpty() && rollback.priorSlotId != activeSlotId) {
            model_->hub()->unbind(rollback.priorSlotId);
        }
        restoreType(rollback.priorSlotId, rollback.priorTypeOnInitialSlot);
        if (activeSlotId != rollback.priorSlotId) {
            restoreType(activeSlotId, rollback.priorTypeOnLiveSlot);
        }
        if (!attemptedConnId.isEmpty()) {
            if (rollback.priorTouchpadMode.has_value()) {
                model_->touchpadModeStore()->setMode(attemptedConnId.toStdString(),
                                                     *rollback.priorTouchpadMode);
            } else {
                model_->touchpadModeStore()->clearMode(attemptedConnId.toStdString());
            }
        }
        restoreSwitches(activeSlotId);
        if (!rollback.priorSlotId.isEmpty() && rollback.priorSlotId != activeSlotId) {
            restoreSwitches(rollback.priorSlotId);
        }
    }

    if (revertDirect && !slotToRevert.isEmpty()) {
        setSlotPath(slotToRevert, QStringLiteral("standard"));
    }

    if (rollBackSatelliteBind) {
        const QString live = resolveLiveSlotId(rollback.priorSlotId);
        const QString restoreTarget = !live.isEmpty() ? live : activeSlotId;
        restoreSwitches(restoreTarget);
        if (!rollback.priorBoundConnectionId.isEmpty() && slotById(restoreTarget) != nullptr) {
            model_->hub()->bind(restoreTarget, rollback.priorBoundConnectionId);
        } else if (rollback.priorMoonlight.has_value()) {
            model_->moonlight()->rememberBinding(*rollback.priorMoonlight);
            reattachMoonlightBindings();
        }
        if (!rollback.displacedSlotId.isEmpty() && rollback.displacedSlotId != restoreTarget &&
            !attemptedConnId.isEmpty()) {
            const QString liveDisplaced = resolveLiveSlotId(rollback.displacedSlotId);
            const QString displacedTarget =
                !liveDisplaced.isEmpty() ? liveDisplaced : rollback.displacedSlotId;
            if (slotById(displacedTarget) != nullptr) {
                model_->hub()->bind(displacedTarget, attemptedConnId);
            }
        }
    }
}

void AppViewModel::cancelApply() {
    if (!reducer::applyInFlight(apply_)) { return; }
    const bool revertDirect =
        reducer::shouldRevertDirectOnCancel(apply_) && !applySlotId_.isEmpty();
    const QString slotToRevert = applySlotId_;
    const ApplyRollback rollback = applyRollback_;
    const QString attemptedConnId = applyConnectionId_;
    const QString activeSlotId = applySlotId_;
    const reducer::ApplyState next = reducer::reduceApply(apply_, reducer::apply_event::Cancel{});
    if (next.phase == apply_.phase) { return; }

    applyPathTimer_->stop();
    applyBindTimer_->stop();
    applyTickTimer_->stop();
    apply_ = next;
    applyRollback_ = ApplyRollback{};

    rollbackHalfAppliedBinding(rollback, attemptedConnId, activeSlotId, revertDirect, slotToRevert);

    model_->setTaskbarApplyInFlight(false);
    emit applyChanged();
    emit applyFinished(false, QStringLiteral("cancelled"), apply_.directFellBack);
}

void AppViewModel::dispatchApply(const reducer::ApplyEvent& event) {
    const reducer::ApplyState before = apply_;
    apply_ = reducer::reduceApply(before, event);
    if (apply_.phase == before.phase && apply_.connection == before.connection &&
        apply_.destination == before.destination &&
        apply_.elapsedMsOnStep == before.elapsedMsOnStep &&
        apply_.directFellBack == before.directFellBack) {
        return; // the machine refused the event, so nothing moved
    }

    const bool enteredBinding = before.phase == reducer::ApplyPhase::SwitchingPath &&
                                apply_.phase == reducer::ApplyPhase::Binding;
    if (before.phase == reducer::ApplyPhase::SwitchingPath &&
        apply_.phase != reducer::ApplyPhase::SwitchingPath) {
        applyPathTimer_->stop();
    }
    if (!reducer::applyInFlight(apply_)) {
        applyPathTimer_->stop();
        applyBindTimer_->stop();
        applyTickTimer_->stop();
        applyRollback_ = ApplyRollback{};
    }

    model_->setTaskbarApplyInFlight(reducer::applyInFlight(apply_));
    emit applyChanged();
    if (enteredBinding) { beginApplyBind(); }

    switch (apply_.phase) {
    case reducer::ApplyPhase::Succeeded:
        emit applyFinished(true, QString(), apply_.directFellBack);
        break;
    case reducer::ApplyPhase::Failed:
    case reducer::ApplyPhase::Cancelled:
        emit applyFinished(false,
                           apply_.failure.has_value() ? applyFailureToken(*apply_.failure)
                                                      : QStringLiteral("bindRejected"),
                           apply_.directFellBack);
        break;
    default:
        break;
    }
}

// One tick of the apply machine. Long because its three questions (did the pad vanish, has the
// path settled, did the satellite answer) are asked in this order on the same tick, and each
// reads the slot the one before it resolved.
void AppViewModel::onApplyTick() {
    dispatchApply(reducer::apply_event::Tick{kApplyTickMs});
    if (!applyInFlight()) { return; }

    // The pad going away mid-apply is terminal from either step.
    const auto* slot = slotById(applySlotId_);
    if (slot == nullptr && resolveSlotIdForBind(applySlotId_).isEmpty()) {
        dispatchApply(reducer::apply_event::SlotVanished{});
        return;
    }

    if (apply_.phase == reducer::ApplyPhase::SwitchingPath) {
        // The same derived predicate the slot card's spinner reads, so the
        // overlay and the card cannot disagree about when a claim has settled.
        const QString liveId = resolveSlotIdForBind(applySlotId_);
        if (liveId != applySlotId_ && !liveId.isEmpty()) { applySlotId_ = liveId; }
        const auto* live = slotById(applySlotId_);
        if (live == nullptr) { return; }
        const bool switching = reducer::slotPathSwitching(
            live->pathPhase, live->desiredPath, live->usbDirect, live->liveRates.directPollHz,
            live->directFailure.has_value(), live->waitingForController);
        if (!switching) {
            dispatchApply(
                reducer::apply_event::PathSettled{live->pathPhase == reducer::UsbPhase::Direct});
        }
        return;
    }

    // Local binding is synchronous. Only a reply for the current descriptor
    // settles this step, even when the previous pad still has a working route.
    if (slot == nullptr || apply_.elapsedMsOnStep <= 0) { return; }
    const bool stillBound =
        slot->boundConnectionId.has_value() && *slot->boundConnectionId == applyConnectionId_;
    if (!stillBound) {
        dispatchApply(reducer::apply_event::BindRejected{/*unreachable=*/false});
        return;
    }
    const auto reply = reducer::controllerReply(slot->bindingStatus());
    if (reply.has_value()) { dispatchApply(*reply); }
}

// ── Licenses ────────────────────────────────────────────────────────────────

QVariantList AppViewModel::licenses() const {
    return licenseRows(ui::loadBundledLicenseManifest());
}

// ── Onboarding + external links ─────────────────────────────────────────────

void AppViewModel::markOnboardingComplete() {
    // onboardingSub_ emits onboardingNeededChanged on the store republish.
    model_->onboardingStore()->markWelcomeCompleted();
}

void AppViewModel::openExternalUrl(const QString& url) {
    if (url.isEmpty()) { return; }
    // The sink returns false when it could not hand the URL off, and errorMessage
    // is the QML toast channel. Without a sink, tests take the same path.
    const bool ok =
        externalOpenSink_ ? externalOpenSink_(url) : QDesktopServices::openUrl(QUrl(url));
    if (!ok) { emit errorMessage(tr("Couldn’t open browser")); }
}

// ── Auto-updater ────────────────────────────────────────────────────────────

QString AppViewModel::updatePhase() const { return updatePhaseToken(update_.phase); }

QString AppViewModel::updateVersion() const { return update_.availableVersion; }

double AppViewModel::updateProgress() const {
    switch (update_.phase) {
    case reducer::UpdatePhase::Downloading:
        // A length-less body is indeterminate rather than a bar stuck at zero.
        if (update_.totalBytes == 0) { return -1.0; }
        return static_cast<double>(update_.receivedBytes) / static_cast<double>(update_.totalBytes);
    case reducer::UpdatePhase::Verifying:
        // A 40 MB re-hash has no progress to report; the sweep says "working".
        return -1.0;
    case reducer::UpdatePhase::Ready:
        return 1.0;
    default:
        return 0.0;
    }
}

QString AppViewModel::updateReceivedText() const {
    return QLocale().formattedDataSize(static_cast<qint64>(update_.receivedBytes));
}

QString AppViewModel::updateTotalText() const {
    return QLocale().formattedDataSize(static_cast<qint64>(update_.totalBytes));
}

QString AppViewModel::updateErrorToken() const {
    // The error is recorded for the backoff ladder even when a valid stage keeps
    // the phase at Ready; only a genuinely failed phase surfaces it.
    if (update_.phase != reducer::UpdatePhase::Failed) { return {}; }
    return updateErrorTokenFor(update_.error);
}

QString AppViewModel::updateNotesUrl() const { return update_.notesUrl; }

QDateTime AppViewModel::updateLastCheck() const { return model_->updates()->lastCheck(); }

QString AppViewModel::updatedFromVersion() const { return model_->updates()->updatedFromVersion(); }

void AppViewModel::setUpdateChecksEnabled(bool enabled) {
    model_->updatePreferenceStore()->setChecksEnabled(enabled);
}

void AppViewModel::setUpdateAutoDownload(bool enabled) {
    model_->updatePreferenceStore()->setAutoDownload(enabled);
}

void AppViewModel::checkForUpdatesNow() { model_->updates()->checkNow(); }

void AppViewModel::downloadUpdateNow() { model_->updates()->downloadNow(); }

void AppViewModel::restartToApplyUpdate() {
    model_->updates()->armPendingRestart();
    // A NORMAL close, from C++ so every entry point (pill popover, Settings)
    // takes the same path: Main.qml's onClosing runs the keep-awake confirm and
    // the wizard leave guard first, and the staged installer is spawned from
    // the coordinator's aboutToQuit hook only if the window actually goes.
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow* window : windows) {
        if (window != nullptr && window->isVisible()) {
            window->close();
            return;
        }
    }
}

void AppViewModel::skipUpdate() { model_->updates()->skipAvailableVersion(); }

void AppViewModel::openReleaseNotes() {
    const QString url =
        update_.notesUrl.isEmpty() ? QString::fromLatin1(kReleasesPageUrl) : update_.notesUrl;
    openExternalUrl(url);
}

void AppViewModel::acknowledgeUpdated() {
    model_->updates()->acknowledgeUpdated();
    emit updateChanged();
}

// ── Diagnostics ─────────────────────────────────────────────────────────────

QVariantList AppViewModel::diagnosticsHosts() const {
    QVariantList out;
    for (const auto& link : model_->connections()->connections().value()) {
        const auto* conn = model_->wifi()->get(QString::fromStdString(link.id));
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        out.append(hostCardRow(link, facts));
    }
    return out;
}

// A slot drives one destination at a time, and the two host kinds keep separate
// tables, so the Moonlight side is asked first and the satellite side after.
QVariantMap AppViewModel::bindingDiagnostics(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr) { return {}; }
    const QString moonlightHost = model_->moonlight()->boundHostFor(slotId);
    if (!moonlightHost.isEmpty()) { return moonlightBindingDiagnostics(*slot, moonlightHost); }
    if (slot->boundConnectionId.has_value()) {
        return satelliteBindingDiagnostics(*slot, *slot->boundConnectionId);
    }
    return {{QStringLiteral("bound"), false}};
}

QVariantMap AppViewModel::satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                                      const QString& hostId) const {
    const auto* conn = model_->wifi()->get(hostId);
    const BindingWireFacts wire =
        conn != nullptr ? bindingWireFactsOf(*conn, slot.id) : BindingWireFacts{};
    const int type = bindingTypeOf(wire, model_->currentTypeForConnection(hostId, slot.id));
    const int touchpadPick = touchpadPickIndex(touchpadModeFor(hostId));
    QVariantMap row = bindingWireRow(wire);
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("satellite");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = composer::boundHostLabelOf(slot);
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("typeName")] =
        catalogTypeName(model_->pickableTypesForConnection(hostId), type);
    row[QStringLiteral("capabilities")] =
        capabilityForCandidate(slot.id, type, QStringLiteral("satellite"), hostId,
                               tokens::desiredPathToken(slot.desiredPath),
                               motionEnabledFor(slot.id), rumbleEnabledFor(slot.id), touchpadPick,
                               micEnabledFor(slot.id), speakerEnabledFor(slot.id));
    return row;
}

// No descriptor and no ack on this path: GameStream declares a pad on arrival
// and reports nothing back, so the wire side stays undeclared. The type is the
// binding's own, the one its bind sends, and the touchpad pick reads off, the
// binding editor's own default for a Moonlight host.
QVariantMap AppViewModel::moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                                      const QString& hostId) const {
    const int type = moonlightBindingType(slot.id);
    QVariantMap row = bindingWireRow(BindingWireFacts{});
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("moonlight");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = moonlightHostLabel(model_, hostId);
    row[QStringLiteral("touchpadPick")] = kTouchpadPickOff;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("capabilities")] = capabilityForCandidate(
        slot.id, type, QStringLiteral("moonlight"), hostId,
        tokens::desiredPathToken(slot.desiredPath), motionEnabledFor(slot.id),
        rumbleEnabledFor(slot.id), kTouchpadPickOff, micEnabledFor(slot.id),
        speakerEnabledFor(slot.id));
    return row;
}

QVariantList AppViewModel::diagnosticsLog() const {
    return diagnosticsLogRows(model_->diagnosticsLog().value());
}

void AppViewModel::copyToClipboard(const QString& text) const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(text); }
}

void AppViewModel::startInputInspection(const QString& slotId) {
    if (slotId != inspectedSlotId_) { dropStickTest(); }
    inspectedSlotId_ = slotId;
    model_->setInputInspectionActive(true);
    inspectionTimer_->start();
    onInspectionTick();
}

// A stick test the inspector stops measuring has no result to ask about.
void AppViewModel::dropStickTest() {
    const bool measuring = stickBench_.phase() == input::StickTestPhase::Running;
    if (measuring && !inspectedSlotId_.isEmpty()) {
        model_->bench()->cancel(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    stickBench_.clear();
}

void AppViewModel::stopInputInspection() {
    inspectionTimer_->stop();
    model_->setInputInspectionActive(false);
    dropStickTest();
    inspectedSlotId_.clear();
    publishInputSnapshot({});
    publishStickTest(steadyNowMs());
}

void AppViewModel::startStickTest(const QString& kind) {
    const auto parsed = stickTestKindFrom(kind);
    if (inspectedSlotId_.isEmpty() || !parsed.has_value()) { return; }
    const std::int64_t now = steadyNowMs();
    stickBench_.start(*parsed, now);
    model_->bench()->start(inspectedSlotId_, benchTestOfStickKind(*parsed));
    publishStickTest(now);
}

QStringList AppViewModel::benchItems(const QString& slotId) const {
    return benchItemsRow(model_->router()->feedbackInputs(slotId));
}

void AppViewModel::startBenchTest(const QString& slotId, const QString& test) {
    const auto parsed = benchTestFrom(test);
    if (slotId.isEmpty() || !parsed.has_value()) { return; }
    const bool offered = model_->benchOffers(slotId, reducer::benchItemOf(*parsed));
    if (!offered) { return; }
    model_->bench()->start(slotId, *parsed);
}

void AppViewModel::stopBenchTest(const QString& slotId) { model_->bench()->endNow(slotId); }

void AppViewModel::answerBenchTest(const QString& slotId, bool worked) {
    model_->bench()->answer(slotId, worked);
}

QVariantMap AppViewModel::benchState(const QString& slotId) const {
    const composer::FeedbackBenchCoordinator* bench = model_->bench();
    return benchStateRow(BenchStateInputs{bench->runFor(slotId), bench->micMeterFor(slotId),
                                          bench->unavailableFor(slotId)});
}

// The stick tests read the report as the pad sent it: a drift the dead zone
// hides is still the drift they have to measure.
void AppViewModel::onInspectionTick() {
    const auto seen = model_->processor()->inspect(inspectedSlotId_.toStdString());
    publishInputSnapshot(inputSnapshotRow(seen));
    if (seen.raw.has_value()) {
        stickBench_.sample(input::stickSampleOf(seen.raw->lx, seen.raw->ly),
                           input::stickSampleOf(seen.raw->rx, seen.raw->ry));
    }
    const std::int64_t now = steadyNowMs();
    const bool wasRunning = stickBench_.phase() == input::StickTestPhase::Running;
    stickBench_.advance(now);
    const bool justEnded = wasRunning && stickBench_.phase() != input::StickTestPhase::Running;
    if (justEnded) {
        model_->bench()->endTest(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    publishStickTest(now);
}

void AppViewModel::publishInputSnapshot(const QVariantMap& snapshot) {
    if (snapshot == inputSnapshot_) { return; }
    inputSnapshot_ = snapshot;
    emit inputSnapshotChanged();
}

void AppViewModel::publishStickTest(std::int64_t nowMs) {
    const QVariantMap next = stickTestRow(stickBench_, nowMs);
    if (next == stickTest_) { return; }
    stickTest_ = next;
    emit stickTestChanged();
}

// ── The controller database and the levels of Diagnostics ──────────────────

namespace {

// The database's strings in the language the app's translator was chosen for, else English.
std::string stringsLocale() {
    std::vector<std::string> languages;
    for (const QString& language : QLocale().uiLanguages()) {
        languages.push_back(language.toStdString());
    }
    return controllerdb::stringsLocaleFor(languages);
}

controllerdb::HostFacts hostFactsOf(const source::MachineIdentity& machine) {
    return controllerdb::HostFacts{machine.model.toStdString(), machine.windowsMajor};
}

composer::BundleControllerDb bundleDbOf(const source::controllerdb::ControllerDbStatus& status) {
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

} // namespace

bool AppViewModel::controllerDbChecksEnabled() const {
    return model_->controllerDbPrefs()->checksEnabled();
}

void AppViewModel::setControllerDbChecksEnabled(bool enabled) {
    model_->controllerDbPrefs()->setChecksEnabled(enabled);
}

QVariantMap AppViewModel::controllerDb() const {
    return controllerDbRow(model_->controllerDbStatus().value());
}

void AppViewModel::checkControllerDbNow() { model_->checkControllerDbNow(); }

QString AppViewModel::machineModel() const { return model_->machine().model; }

QString AppViewModel::osVersion() const { return model_->machine().os; }

QVariantMap AppViewModel::controllerRecordFacts(const QString& slotId) const {
    const models::ControllerSlot* slot = slotById(slotId);
    RecordCardInputs inputs;
    inputs.identity = model_->attachedIdentity(slotId);
    inputs.catalog = model_->controllerCatalog();
    inputs.locale = stringsLocale();
    const bool overBluetooth = slot != nullptr && slot->bluetooth;
    inputs.transport =
        overBluetooth ? controllerdb::Transport::Bluetooth : controllerdb::Transport::Usb;
    inputs.host = hostFactsOf(model_->machine());
    QVariantMap row = controllerRecordRow(inputs);
    row[QStringLiteral("lastWrite")] = writeVerdictRow(model_->lastDirectWrite(slotId));
    row[QStringLiteral("lastTest")] =
        testOutcomeRow(model_->padOutcomes()->lastFor(slotId.toStdString()));
    return row;
}

QVariantMap AppViewModel::lastTestOutcome(const QString& slotId) const {
    return testOutcomeRow(model_->padOutcomes()->lastFor(slotId.toStdString()));
}

QVariantList AppViewModel::diagnosticsControllers() const {
    QVariantList out;
    for (const models::ControllerSlot& slot : model_->state().slotList) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slot.name;
        row[QStringLiteral("recordId")] = QString();
        row[QStringLiteral("chip")] = QString();
        const auto identity = model_->attachedIdentity(slot.id);
        if (identity.has_value() && identity->record.has_value()) {
            const controllerdb::ControllerRecord& record = *identity->record;
            const std::string_view chip = controllerdb::verificationChipToken(record.verification);
            row[QStringLiteral("recordId")] = QString::fromStdString(record.id);
            row[QStringLiteral("chip")] =
                QString::fromLatin1(chip.data(), static_cast<qsizetype>(chip.size()));
        }
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        out.append(row);
    }
    return out;
}

namespace {

// The wire's controller type as the satellite's own catalog names it ("dualsense"), or its number
// while no catalog is cached for the host.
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

// An endpoint address as the bundle writes it; none where the interface has no such endpoint.
std::optional<std::uint8_t> endpointAddressOf(int address) {
    if (address < 0) { return std::nullopt; }
    return static_cast<std::uint8_t>(address);
}

// The Direct path's view of the pad's own descriptors, read through its hub once per attach: the
// claimed interface's endpoints and what the descriptors say, with the HID class driver's release
// number standing in until the hub has answered.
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

// Below 2.3.0 by the version its capabilities reported: it has no diagnostics route, and a 404
// from it would say nothing a 404 from 2.3.0 does not.
bool satelliteIsOlder(const net::WifiConnection& conn) {
    const auto& caps = conn.lastCapabilities();
    return caps.has_value() && diagnostics::isOlderSatellite(caps->serverVersion.toStdString());
}

// A Moonlight binding's emulated-device pick, in the words its picker stores.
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

std::optional<composer::BundleOutput>
AppViewModel::bundleOutputOf(const models::ControllerSlot& slot) const {
    const SlotRouter* router = model_->router();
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
    const auto& engine = model_->speakerEngine();
    if (route.speaker) {
        const bool playing = engine.playingFor(slotId, source::audio::PlayoutLane::Speaker);
        const bool refused =
            engine.playbackRefused(slotId, source::audio::PlayoutLane::Speaker,
                                   route.playbackDeviceName, route.playbackChannels);
        output.speaker = composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
    }
    if (route.haptics) {
        const bool playing = engine.playingFor(slotId, source::audio::PlayoutLane::Haptic);
        const bool refused =
            engine.playbackRefused(slotId, source::audio::PlayoutLane::Haptic,
                                   route.playbackDeviceName, route.playbackChannels);
        output.haptics = composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
    }
    return output;
}

// Every fact here is one the page already shows, or a count the app keeps for it. A pad's device
// path is read only for the Bluetooth link it names.
composer::BundleController
AppViewModel::bundleControllerOf(const models::ControllerSlot& slot) const {
    composer::BundleController c;
    const auto identity = model_->attachedIdentity(slot.id);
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
        slot.usbDirect ? model_->directDeviceFor(slot.id) : std::nullopt;
    if (device.has_value()) {
        c.hardware.product = device->product;
        c.hardware.manufacturer = device->manufacturer;
        c.hardware.inputReportBytes = device->inputReportBytes;
        c.hardware.outputReportBytes = device->outputReportBytes;
        addDescriptorFacts(c.hardware, *device);
        c.lastWrite = model_->lastDirectWrite(slot.id);
    } else {
        c.hardware.product = slot.name.toStdString();
    }
    c.outcomes = model_->padOutcomes()->outcomesFor(slot.id.toStdString());

    const std::string deviceId = slot.id.toStdString();
    composer::BundleInput padInput;
    padInput.frames = model_->processor()->inputCounters(deviceId).gamepadEvents;
    padInput.rateHz = slot.liveRates.gamepadHz;
    const auto seen = model_->processor()->inspect(deviceId);
    if (seen.wire.has_value()) { padInput.last = bundleInputStateOf(*seen.wire); }
    c.input = padInput;
    c.output = bundleOutputOf(slot);

    const input::SDLGamepadBridge* bridge = model_->bridge();
    if (slot.bluetooth && bridge != nullptr) {
        for (const auto& pad : bridge->devices()) {
            if (pad.id == slot.id) { c.bluetooth = bundleBluetoothOf(pad.bluetoothLink); }
        }
    }
    return c;
}

composer::BundleSession AppViewModel::bundleSessionOf(const net::WifiConnection& conn) const {
    const std::optional<models::CatalogDto> catalog = model_->cachedCatalog(conn.id());
    const auto& caps = conn.lastCapabilities();
    composer::BundleSession session;
    for (const auto& report : conn.slotReports()) {
        composer::BundleSessionSlot slot;
        slot.index = report.controllerIndex;
        const auto identity = model_->attachedIdentity(report.slotId);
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

composer::BundleHost AppViewModel::bundleSatelliteOf(const composer::ConnectionRow& link) const {
    const QString id = QString::fromStdString(link.id);
    const auto* conn = model_->wifi()->get(id);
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
        host.session = bundleSessionOf(*conn);
        const auto& caps = conn->lastCapabilities();
        if (caps.has_value()) {
            host.capabilities = bundleCapabilitiesOf(*caps, model_->cachedCatalog(id));
        }
    }
    // An older Satellite is never asked; a link not asked otherwise (not live, or no report
    // prepared) has nothing from the host itself.
    if (conn != nullptr && satelliteIsOlder(*conn)) {
        host.snapshotError = diagnostics::SnapshotError::OlderSatellite;
        return host;
    }
    host.snapshotError = diagnostics::SnapshotError::Offline;
    const auto answered = hostSnapshots_.find(link.id);
    if (answered != hostSnapshots_.end()) {
        host.snapshotError = answered->second.error;
        host.hostSnapshot = answered->second.snapshot;
    }
    return host;
}

composer::BundleHost AppViewModel::bundleMoonlightOf(const net::MoonlightHostRow& row) const {
    composer::BundleHost host;
    host.kind = "moonlight";
    host.link = row.phaseToken.toStdString();
    host.grantsKnown = false;
    composer::BundleMoonlightInfo info;
    info.appVersion = nonEmpty(model_->moonlight()->serverAppVersion(row.id));
    host.version = info.appVersion;
    host.moonlight = info;
    composer::BundleSession session;
    for (const auto& binding : model_->moonlight()->bindings()) {
        if (binding.hostId != row.id) { continue; }
        composer::BundleSessionSlot slot;
        const auto identity = model_->attachedIdentity(binding.slotId);
        if (identity.has_value() && identity->record.has_value()) {
            slot.record = identity->record->id;
        }
        slot.requestedType = moonlightDeviceName(binding.controllerType);
        session.controllerSlots.push_back(std::move(slot));
    }
    host.session = std::move(session);
    return host;
}

// Nothing that identifies a host (its name, its address, its keys) is written: the labels and
// addresses go in only to be aliased in the log and scrubbed from a host's own snapshot.
// Only the capture of the controller the report names enters the file.
std::optional<diagnostics::Json> AppViewModel::captureFor(const QString& slotId,
                                                          const QString& reportSlotId) const {
    if (reportSlotId.isEmpty() || slotId != reportSlotId) { return std::nullopt; }
    const auto kept = captures_.find(slotId);
    if (kept == captures_.end()) { return std::nullopt; }
    return diagnostics::captureJson(kept->second.hardware, kept->second.reports);
}

composer::BundleFacts
AppViewModel::diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                     const QString& reportSlotId) const {
    composer::BundleFacts facts;
    facts.createdAtMs = QDateTime::currentMSecsSinceEpoch();
    facts.report = std::move(report);
    facts.appVersion = DISH_VERSION;
    const source::MachineIdentity& machine = model_->machine();
    facts.model = machine.model.toStdString();
    facts.os = machine.os.toStdString();
    facts.arch = machine.arch.toStdString();
    facts.power = diagnostics::powerFactsOf(powerStatus_);
    facts.usbHost = diagnostics::usbHostOf(usbHostControllers_);
    facts.controllerDb = bundleDbOf(model_->controllerDbStatus().value());

    for (const models::ControllerSlot& slot : model_->state().slotList) {
        composer::BundleController c = bundleControllerOf(slot);
        c.capture = captureFor(slot.id, reportSlotId);
        facts.controllers.push_back(std::move(c));
    }
    for (const auto& link : model_->connections()->connections().value()) {
        facts.hosts.push_back(bundleSatelliteOf(link));
        facts.hostLabels.push_back(link.label);
        facts.hostAddresses.push_back(link.ip);
    }
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (!row.paired) { continue; }
        facts.hosts.push_back(bundleMoonlightOf(row));
        facts.hostLabels.push_back(row.name.toStdString());
        facts.hostAddresses.push_back(row.ip.toStdString());
    }
    for (const QVariant& row : diagnosticsLogRows(model_->diagnosticsLog().value())) {
        facts.log.push_back(bundleLogEventOf(row.toMap()));
    }
    return facts;
}

// Named for the person's local time, the way they will look for it in the folder.
QString AppViewModel::writeDiagnosticsBundle(const composer::BundleFacts& facts) {
    const std::string bundle = composer::buildDiagnosticsBundle(facts);
    const QDateTime now = QDateTime::currentDateTime();
    const diagnostics::CivilTime local{now.date().year(), now.date().month(),  now.date().day(),
                                       now.time().hour(), now.time().minute(), now.time().second()};
    const QString name = QString::fromStdString(diagnostics::bundleFileName(local));
    return source::saveDiagnosticsFile(source::diagnosticsFolder(), name,
                                       QByteArray::fromStdString(bundle));
}

// What the PC says about itself at the moment a file is prepared, for Save diagnostics and the
// report page alike.
void AppViewModel::readDeviceFacts() {
    powerStatus_ = source::readPowerStatus();
    usbHostControllers_ = source::countUsbHostControllers();
}

QString AppViewModel::saveDiagnostics() {
    readDeviceFacts();
    const QString path = writeDiagnosticsBundle(diagnosticsBundleFacts(std::nullopt));
    if (!path.isEmpty()) { source::revealInExplorer(path); }
    return path;
}

// ── Capture this controller ─────────────────────────────────────────────────

namespace {

std::string_view captureStateToken(const std::optional<diagnostics::CaptureProgress>& progress) {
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

} // namespace

bool AppViewModel::captureController(const QString& slotId) {
    const bool running = captureProgress_ == diagnostics::CaptureProgress::Capturing;
    if (running || !model_->armDirectCapture(slotId)) { return false; }
    captureSlotId_ = slotId;
    capturePolls_ = 0;
    captureProgress_ = diagnostics::CaptureProgress::Capturing;
    captureTimer_->start();
    emit controllerCaptureChanged();
    return true;
}

QVariantMap AppViewModel::controllerCapture() const {
    const std::string_view state = captureStateToken(captureProgress_);
    QVariantMap row;
    row[QStringLiteral("slotId")] = captureSlotId_;
    row[QStringLiteral("state")] =
        QString::fromLatin1(state.data(), static_cast<qsizetype>(state.size()));
    return row;
}

// Twenty polls a tenth of a second apart, as dish-android's capturer waits: a pad that streams
// fills its twenty slots well inside that, and one that reports only on change has sent what it
// will at rest.
void AppViewModel::onCaptureTick() {
    ++capturePolls_;
    const std::size_t kept = model_->directCapturedReports(captureSlotId_).size();
    const bool live = model_->directDeviceFor(captureSlotId_).has_value();
    const diagnostics::CaptureProgress progress =
        diagnostics::captureProgress(kept, capturePolls_, kCapturePolls, live);
    if (progress == diagnostics::CaptureProgress::Capturing) { return; }
    finishCapture(progress);
}

void AppViewModel::finishCapture(diagnostics::CaptureProgress progress) {
    captureTimer_->stop();
    captureProgress_ = progress;
    const std::optional<source::usb::UsbDeviceInfo> device =
        model_->directDeviceFor(captureSlotId_);
    if (progress == diagnostics::CaptureProgress::Captured && device.has_value()) {
        captures_[captureSlotId_] =
            StoredCapture{device->hardware,
                          diagnostics::restReportsOf(model_->directCapturedReports(captureSlotId_),
                                                     diagnostics::captureClockMs(),
                                                     QDateTime::currentMSecsSinceEpoch())};
    } else {
        captures_.erase(captureSlotId_);
        captureProgress_ = diagnostics::CaptureProgress::Failed;
    }
    emit controllerCaptureChanged();
}

// ── Report a problem ────────────────────────────────────────────────────────

void AppViewModel::prepareReport() {
    const int generation = ++reportGeneration_;
    readDeviceFacts();
    if (reportReady_) {
        reportReady_ = false;
        emit reportReadyChanged();
    }
    std::vector<std::string> live;
    for (const auto& link : model_->connections()->connections().value()) {
        const auto* conn = model_->wifi()->get(QString::fromStdString(link.id));
        const bool askable = conn != nullptr && conn->client() && !satelliteIsOlder(*conn);
        if (askable) { live.push_back(link.id); }
    }
    snapshotCollector_->collect(live, [this, generation](composer::HostSnapshots snapshots) {
        onHostSnapshots(generation, std::move(snapshots));
    });
}

void AppViewModel::onHostSnapshots(int generation, composer::HostSnapshots snapshots) {
    if (generation != reportGeneration_) { return; }
    hostSnapshots_ = std::move(snapshots);
    reportReady_ = true;
    emit reportReadyChanged();
}

std::optional<composer::BundleReport>
AppViewModel::reportOf(const QString& category, const QString& text, const QString& slotId) const {
    const auto known = diagnostics::reportCategoryFromToken(category.toStdString());
    const diagnostics::ReportCategory picked = known.value_or(diagnostics::ReportCategory::Other);
    composer::BundleReport report;
    report.category = std::string(diagnostics::reportCategoryToken(picked));
    report.text = text.trimmed().toStdString();
    const models::ControllerSlot* slot = slotId.isEmpty() ? nullptr : slotById(slotId);
    if (slot != nullptr) {
        const auto identity = model_->attachedIdentity(slot->id);
        const std::optional<std::string> record =
            identity.has_value() && identity->record.has_value()
                ? std::optional<std::string>(identity->record->id)
                : std::nullopt;
        report.controller = diagnostics::reportControllerOf(record, slot->name.toStdString());
    }
    return report;
}

QString AppViewModel::reportPreview(const QString& category, const QString& text,
                                    const QString& slotId) const {
    const std::string bundle = composer::buildDiagnosticsBundle(
        diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    return QString::fromStdString(bundle);
}

bool AppViewModel::sendReport(const QString& category, const QString& categoryWords,
                              const QString& text, const QString& slotId, const QString& summary) {
    const QString path =
        writeDiagnosticsBundle(diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    if (path.isEmpty()) { return false; }
    source::DiagnosticsMail mail;
    mail.to = QString::fromLatin1(diagnostics::kSupportAddress.data(),
                                  static_cast<qsizetype>(diagnostics::kSupportAddress.size()));
    mail.subject = QString::fromStdString(diagnostics::reportSubject(
        categoryWords.toStdString(), DISH_VERSION, model_->machine().model.toStdString()));
    mail.body = QString::fromStdString(
        diagnostics::reportMailBody(text.toStdString(), summary.toStdString()));
    mail.attachmentPath = path;
    return model_->diagnosticsHandoff()->send(mail);
}

QString AppViewModel::postActionToast(const QString& message, const QString& severity,
                                      const QString& actionLabel, std::function<void()> onAction) {
    if (message.isEmpty()) { return {}; }
    if (!onAction || actionLabel.isEmpty()) {
        emit actionToast(message, severity, QString(), QString());
        return {};
    }
    const QString token = QStringLiteral("toast-action:%1").arg(nextToastActionId_++);
    while (toastActionOrder_.size() >= kMaxPendingToastActions) {
        toastActions_.erase(toastActionOrder_.front());
        toastActionOrder_.pop_front();
    }
    toastActions_[token] = std::move(onAction);
    toastActionOrder_.push_back(token);
    emit actionToast(message, severity, actionLabel, token);
    return token;
}

void AppViewModel::invokeToastAction(const QString& actionToken) {
    const auto it = toastActions_.find(actionToken);
    if (it == toastActions_.end()) { return; }
    auto action = std::move(it->second);
    toastActions_.erase(it);
    toastActionOrder_.erase(
        std::remove(toastActionOrder_.begin(), toastActionOrder_.end(), actionToken),
        toastActionOrder_.end());
    if (action) { action(); }
}

void AppViewModel::dismissToastAction(const QString& actionToken) {
    if (toastActions_.erase(actionToken) == 0U) { return; }
    toastActionOrder_.erase(
        std::remove(toastActionOrder_.begin(), toastActionOrder_.end(), actionToken),
        toastActionOrder_.end());
}

} // namespace dish::qml
