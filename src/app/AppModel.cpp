// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"

#include "core/Bits.h"
#include "Util/HostBattery.h"
#include "core/reducer/BatteryRouting.h"

#include "app/LightbarRouting.h"
#include "composer/StreamingSlotCount.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "Models/CoreAdapters.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/CatalogPrewarm.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/PickerVisibility.h"
#include "core/reducer/RumbleRouting.h"
#include "core/reducer/SlotPathFields.h"
#include "core/reducer/TouchpadRouting.h"
#include "core/reducer/UsbTwinDedup.h"
#include "source/net/WakeOnLanSender.h"
#include "source/screen/ScreenMediaViewerAdapter.h"
#include "source/system/PowerStatus.h"
#include "source/system/UsbHostProbe.h"
#include "source/system/Win32TaskbarGateway.h"
#include "source/system/WindowsMachineAnchor.h"
#include "source/usb/WinHidGateway.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <unordered_set>
#include <vector>

#include <QDateTime>
#include <QEventLoop>
#include <QLocale>
#include <QStringList>
#include <QtConcurrent/QtConcurrent>

namespace dish {

namespace {

// The activity window's basis. Monotonic, so a wall-clock step cannot expire it.
std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The flight recorder's stamps: wall clock, so a copied log reads in the
// user's own time.
std::int64_t wallClockMs() { return QDateTime::currentMSecsSinceEpoch(); }

// Shared so both the SDL-slot and synthetic-slot rebuild arms thread through
// the same cross-reference.
void stampSlotPath(models::ControllerSlot& s, int vendorId, int productId, bool bluetooth,
                   const std::map<int, reducer::UsbController>& controllers) {
    const reducer::SlotPathFields f =
        reducer::slotPathFields(vendorId, productId, bluetooth, controllers);
    s.pathSupported = f.supported;
    s.pathPhase = f.phase;
    s.desiredPath = f.desired;
    s.directFailure = f.failure;
}

QString padSlotId(const reducer::DirectPadKey& pad) {
    return QString::fromStdString(reducer::directSlotId(pad));
}

bool listsPadOfModel(const std::vector<source::usb::UsbGamepadManager::DirectPad>& pads,
                     int vendorId, int productId) {
    return std::any_of(pads.begin(), pads.end(), [vendorId, productId](const auto& pad) {
        return reducer::isPadOfModel(pad.key, vendorId, productId);
    });
}

// A slot id is live only while its pad is still on the Direct slot list. Anything else is a
// departed pad whose entry must go, so a stale value cannot linger on a reused id. True when
// something was dropped.
template <typename Value>
bool pruneDeparted(QHash<QString, Value>& bySlot,
                   const std::vector<source::usb::UsbGamepadManager::DirectPad>& pads) {
    QSet<QString> live;
    for (const auto& pad : pads) { live.insert(padSlotId(pad.key)); }
    bool pruned = false;
    for (auto it = bySlot.begin(); it != bySlot.end();) {
        if (live.contains(it.key())) {
            ++it;
        } else {
            it = bySlot.erase(it);
            pruned = true;
        }
    }
    return pruned;
}

std::vector<int>
directSyntheticIds(const std::vector<source::usb::UsbGamepadManager::DirectPad>& pads) {
    std::vector<int> present;
    present.reserve(pads.size());
    for (const auto& pad : pads) { present.push_back(pad.syntheticId); }
    return present;
}

} // namespace

AppModel::Surroundings AppModel::Surroundings::ofThisPc() {
    return {.inhibitor = std::make_unique<source::SetThreadExecutionStateInhibitor>(),
            .sleepMonitor = std::make_unique<source::WindowsPowerSleepMonitor>(),
            .tray = source::makeSystemTrayIcon(),
            .taskbar = std::make_unique<source::Win32TaskbarGateway>(),
            .usb =
                [](const controllerdb::PadModelResolver& models) {
                    return std::make_unique<source::usb::WinHidGateway>(models);
                },
            .wifi = net::realWifiManagerEffects(),
            .moonlightScan = &net::MoonlightManager::scanLan,
            .machineAnchor = std::make_shared<source::WindowsMachineAnchor>(),
            .connectionSettings = nullptr};
}

AppModel::AppModel(Surroundings surroundings, QObject* parent)
    : QObject(parent),
      connectionSettings_(
          surroundings.connectionSettings
              ? std::move(surroundings.connectionSettings)
              : std::make_shared<QSettings>(QStringLiteral("Dish"), QStringLiteral("Dish"))),
      installIdentity_(std::make_shared<repository::InstallIdentity>(
          connectionSettings_, std::move(surroundings.machineAnchor))),
      settledIdentity_(installIdentity_->settle()),
      store_(std::make_unique<net::ConnectionStore>(connectionSettings_, installIdentity_)),
      wifi_(std::make_unique<net::WifiConnectionManager>(store_.get(), new net::HTTPClient,
                                                         std::move(surroundings.wifi), nullptr)),
      hub_(std::make_unique<net::ConnectionHub>(wifi_.get(), store_.get(), nullptr)),
      connections_(
          std::make_unique<composer::ConnectionCoordinator>(wifi_.get(), hub_.get(), nullptr)),
      diagnosticsRecorder_(connections_->connections(), &diagnosticsLog_, &wallClockMs),
      moonlight_(connectionSettings_, std::move(surroundings.moonlightScan), installIdentity_,
                 nullptr),
      bridge_(std::make_unique<input::SDLGamepadBridge>(&processor_, padModels_, nullptr)),
      featureSettings_(std::make_unique<FeatureSettings>(nullptr)),
      autoReconnectTimer_(std::make_unique<QTimer>(nullptr)),
      foregroundDiscoveryTimer_(std::make_unique<QTimer>(nullptr)),
      inhibitor_(std::move(surroundings.inhibitor)),
      controllerActivity_([this] { return processor_.actuationCount(); }),
      wakeComposer_(streamingSlotCount_, controllerActivity_.state(), keepAwakeStore_.state(),
                    screenPictureAwake_),
      wakeController_(wakeComposer_.state(), inhibitor_.get()),
      themeController_(themeStore_.state()), crashController_(crashStore_.state(), &crashBackend_),
      tray_(std::move(surroundings.tray)),
      notifier_(std::make_unique<source::TrayBalloonNotifier>(tray_.get())),
      sleepMonitor_(std::move(surroundings.sleepMonitor)),
      screenScheduler_(std::make_unique<source::QtTimerScheduler>(nullptr)),
      screenTransport_(std::make_unique<source::screen::ScreenControlTransport>(
          wifi_.get(), store_.get(), nullptr)),
      castPoller_(std::make_unique<source::screen::CastTargetPoller>(
          screenTransport_.get(), screenScheduler_.get(), nullptr)),
      screenRegistry_(std::make_unique<composer::ScreenSessionRegistry>(
          screenTransport_.get(), castPoller_.get(), &screenClock_, screenScheduler_.get(),
          nullptr)),
      mediaSupervisor_(std::make_unique<composer::MediaPipelineSupervisor>(
          screenTransport_.get(), std::make_unique<source::screen::ScreenMediaViewerAdapter>(),
          std::make_unique<source::screen::WinSystemMediaControlsAdapter>(), &displayWakePort_,
          &moonlight_, &screenClock_, screenScheduler_.get(), nullptr)),
      multiStream_(std::make_unique<composer::MultiStreamController>(
          screenTransport_.get(), screenRegistry_.get(), mediaSupervisor_.get(), castPoller_.get(),
          nullptr)),
      powerBridge_(std::make_unique<composer::PowerLifecycleBridge>(
          screenTransport_.get(), screenRegistry_.get(), mediaSupervisor_.get(), multiStream_.get(),
          castPoller_.get(), sleepMonitor_.get(), &screenClock_, screenScheduler_.get(), nullptr)),
      bluetoothRadio_(std::make_unique<source::BluetoothRadioSource>(nullptr)),
      backgroundCoordinator_(std::make_unique<composer::BackgroundCoordinator>(
          &backgroundStore_, tray_.get(), notifier_.get(), nullptr)),
      sleepCoordinator_(std::make_unique<composer::SleepCoordinator>(
          sleepMonitor_.get(), [this](reducer::SleepEffect effect) { onSleepEffect(effect); },
          [this] { return streamingSlotCount_.value() > 0; }, nullptr)),
      goodbyeWait_(surroundings.goodbyeWait),
      trayComposer_(backgroundCoordinator_->windowVisible(), streamingSlotCount_, trayContext_),
      trayController_(trayComposer_.state(), tray_.get()),
      startupGateway_(std::make_unique<source::WindowsRunKeyStartupGateway>()),
      taskbarGateway_(std::move(surroundings.taskbar)), taskbarController_(taskbarGateway_.get()),
      updateCoordinator_(&updatePrefs_, nullptr),
      catalogHttp_(std::make_unique<net::HTTPClient>(nullptr)), catalogRepo_(catalogHttp_.get()),
      motionEnabledStore_(&motionPrefRepo_), joystickRemapStore_(&joystickRemapRepo_),
      catalogSnapshot_(composer::CatalogSnapshot{}), catalogComposer_(catalogSnapshot_),
      usbPathStore_(&usbPathRepo_), usbGateway_(surroundings.usb(padModels_)), usbObserver_(this),
      usbNotify_(nullptr),
      usbScanWatcher_(
          std::make_unique<QFutureWatcher<std::vector<source::usb::UsbDeviceInfo>>>(nullptr)),
      usbDepartureConfirmTimer_(std::make_unique<QTimer>(nullptr)),
      usbDirectHealthTimer_(std::make_unique<QTimer>(nullptr)),
      usbFallbackScanTimer_(std::make_unique<QTimer>(nullptr)),
      inputRateTimer_(std::make_unique<QTimer>(nullptr)) {
    QObject::connect(hub_.get(), &net::ConnectionHub::changed, this, &AppModel::onHubChanged);
    QObject::connect(bridge_.get(), &input::SDLGamepadBridge::devicesChanged, this,
                     &AppModel::onBridgeDevicesChanged);
    // An audio endpoint arriving or leaving re-runs the pad-to-endpoint
    // matcher: a composite pad's audio function enumerates a beat after its
    // HID interface, and an unplug must pull the caps back before the host
    // keeps streaming into nothing.
    QObject::connect(bridge_.get(), &input::SDLGamepadBridge::audioDevicesChanged, this,
                     &AppModel::onAudioDevicesChanged);
    // A direct relay: the bridge already QueuedConnection-hops to this thread.
    QObject::connect(bridge_.get(), &input::SDLGamepadBridge::rawJoystickInput, this,
                     &AppModel::rawJoystickInput);
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::connectionEvent, this,
                     &AppModel::onWifiEvent);
    // ConnectionHub rolls the binding back on a rejected descriptor, so without
    // this the user watches their bind undo itself with no reason given.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::slotRegistrationFailed, this,
                     [this](const QString&) {
                         emit noticeRaised(models::UserNotice{
                             models::UserNoticeKind::SatelliteRejectedController});
                     });
    // The toast for this already fires from onWifiEvent; this is the typed edge
    // the pairing sheet needs to stay open and mark the field inline.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::pairingFailed, this,
                     &AppModel::pairingFailed);
    // poolChanged fires on every WifiConnection creation and state transition,
    // and installRumbleHandlers is idempotent over the already-wired ones.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::poolChanged, this,
                     &AppModel::installRumbleHandlers);
    // Queued, as the settleAwaitingFrameworkControllers hop is: the re-fold is
    // a bind, a bind rebuilds, and the grant's reset at teardown can land
    // inside a rebuild.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::hostControllerAudioChanged, this,
                     &AppModel::onHostControllerAudioChanged, Qt::QueuedConnection);

    // Moonlight host -> local pad rumble and RGB LED route directly on MoonlightRx through
    // SlotRouter's lock-free RCU feedback table (installed in SlotRouter::attach()). Republish
    // whenever Moonlight slot bindings change so both input and feedback tables stay in sync.
    QObject::connect(&moonlight_, &net::MoonlightManager::routesChanged, this, [this] {
        republishRouting();
        reconcileHighRateSession();
    });
    QObject::connect(&moonlight_, &net::MoonlightManager::mediaSinkChanged, this,
                     [this] { reconcileHighRateSession(); });
    // Overflow fallback only (fires exclusively if >32 simultaneous live Moonlight hosts exhaust
    // direct GraceEpoch feedback slots; normal hosts dispatch directly on MoonlightRx).
    QObject::connect(
        &moonlight_, &net::MoonlightManager::rumbleReceived, this,
        [this](const QString& hostId, int controllerNumber, int lowFreq, int highFreq) {
            const QString slotId = moonlight_.slotForController(hostId, controllerNumber);
            if (slotId.isEmpty()) { return; }
            deliverRumble(slotId, static_cast<std::uint16_t>(lowFreq),
                          static_cast<std::uint16_t>(highFreq), 0);
        });
    QObject::connect(
        &moonlight_, &net::MoonlightManager::rgbLedReceived, this,
        [this](const QString& hostId, int controllerNumber, int r, int g, int b) {
            if (!featureSettings_->lightbarFollowGame()) { return; }
            const QString slotId = moonlight_.slotForController(hostId, controllerNumber);
            if (slotId.isEmpty() || !lightbarEnabledStore_.isEnabled(slotId)) { return; }
            actuateLightbar(slotId, static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                            static_cast<std::uint8_t>(b));
        });
    QObject::connect(&moonlight_, &net::MoonlightManager::adaptiveTriggersReceived, this,
                     [this](const QString& hostId, int controllerNumber,
                            const QByteArray& leftBlock, const QByteArray& rightBlock) {
                         const QString slotId =
                             moonlight_.slotForController(hostId, controllerNumber);
                         if (slotId.isEmpty()) { return; }
                         std::array<std::uint8_t, proto::kTriggerEffectBlockBytes> left{};
                         std::array<std::uint8_t, proto::kTriggerEffectBlockBytes> right{};
                         if (leftBlock.size() >= static_cast<qsizetype>(left.size())) {
                             std::memcpy(left.data(), leftBlock.constData(), left.size());
                         }
                         if (rightBlock.size() >= static_cast<qsizetype>(right.size())) {
                             std::memcpy(right.data(), rightBlock.constData(), right.size());
                         }
                         actuateTriggerEffects(slotId, left, right);
                     });
    QObject::connect(&moonlight_, &net::MoonlightManager::playerLedsReceived, this,
                     [this](const QString& hostId, int controllerNumber, int ledMask) {
                         const QString slotId =
                             moonlight_.slotForController(hostId, controllerNumber);
                         if (slotId.isEmpty()) { return; }
                         actuatePlayerLeds(slotId, static_cast<std::uint8_t>(
                                                       static_cast<unsigned int>(ledMask) & 0xFFU));
                     });

    // A pad's Motion switch, for the slots bound to a Moonlight host: read when a slot binds and
    // again whenever the store moves, whoever moved it.
    moonlight_.setMotionSwitch([this](const QString& slotId) {
        return featureSettings_->motionForwardingEnabled() &&
               motionEnabledStore_.isEnabled(slotId.toStdString());
    });
    motionSwitchSub_ = motionEnabledStore_.state().subscribe(
        [this](const source::MotionEnabledMap&) {
            moonlight_.refreshMotionSwitches();
            // The satellite tables too: republishRouting installs a motion sender only while its
            // switch is on.
            republishRouting();
        },
        /*emitCurrent=*/false);
    // The host's touchpad pick, which Apply writes before it binds.
    moonlight_.setTouchpadPick(
        [this](const QString& hostId) { return touchpadModeStore_.modeFor(hostId.toStdString()); });

    autoReconnectTimer_->setInterval(15'000);
    QObject::connect(autoReconnectTimer_.get(), &QTimer::timeout, this,
                     [this] { wifi_->autoReconnectAll(); });

    foregroundDiscoveryTimer_->setInterval(reducer::kForegroundDiscoveryIntervalMs);
    QObject::connect(foregroundDiscoveryTimer_.get(), &QTimer::timeout, this,
                     &AppModel::runForegroundDiscoverySweep);
    windowVisibleSub_ = backgroundCoordinator_->windowVisible().subscribe(
        [this](bool visible) {
            if (screenRegistry_ != nullptr) { screenRegistry_->setMainWindowVisible(visible); }
            reconcileForegroundDiscovery();
            reconcileInputRateTimer();
            reconcileHighRateSession();
        },
        /*emitCurrent=*/false);
    streamingDiscoverySub_ = streamingSlotCount_.subscribe(
        [this](int) {
            reconcileForegroundDiscovery();
            reconcileInputRateTimer();
            reconcileHighRateSession();
        },
        /*emitCurrent=*/false);
    QObject::connect(&moonlight_, &net::MoonlightManager::sessionPhaseChanged, this,
                     [this](const QString&) {
                         republishRouting();
                         reconcileForegroundDiscovery();
                         reconcileInputRateTimer();
                         reconcileHighRateSession();
                         republishTrayContext();
                         republishTaskbar();
                     });
    QObject::connect(&moonlight_, &net::MoonlightManager::hostsChanged, this, [this] {
        if (powerBridge_ != nullptr) {
            for (const auto& row : moonlight_.hostRows()) {
                if (row.discovered || row.probeAnswered ||
                    row.phaseToken == QLatin1String("streaming") ||
                    row.phaseToken == QLatin1String("faltering")) {
                    powerBridge_->notifyPcOnline(row.id);
                }
            }
        }
        republishTrayContext();
        republishTaskbar();
    });
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::discoveredChanged, this, [this] {
        if (powerBridge_ == nullptr) { return; }
        for (const auto& srv : wifi_->discoveredServers()) {
            powerBridge_->notifyPcOnline(srv.id());
        }
    });
    QObject::connect(connections_.get(), &composer::ConnectionCoordinator::connectionsChanged, this,
                     [this] {
                         if (powerBridge_ == nullptr) { return; }
                         for (const auto& r : connections_->connections().value()) {
                             if (reducer::isLiveLink(r.live) || r.discovered) {
                                 powerBridge_->notifyPcOnline(QString::fromStdString(r.id));
                             }
                         }
                     });
    QObject::connect(&moonlight_, &net::MoonlightManager::scanningChanged, this,
                     [this] { republishTrayContext(); });
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::scanningChanged, this,
                     [this] { republishTrayContext(); });
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::sessionKicked, this,
                     [this](const QString& pcId, const QString&) {
                         if (hub_ == nullptr || pcId.isEmpty()) { return; }
                         const auto bindings = hub_->bindings();
                         for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
                             if (it.value() == pcId) { hub_->unbind(it.key()); }
                         }
                         autoBoundByStreamSlots_.remove(pcId);
                         if (lastAutoBoundPcId_ == pcId) {
                             lastAutoBoundPcId_.clear();
                             lastAutoBoundSlots_.clear();
                         }
                     });
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::stopStreamingRequested, this,
                     &AppModel::stopAllStreaming);
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::stopSoundRequested, this, [this] {
                         if (multiStream_ != nullptr) { multiStream_->stopBackgroundSound(); }
                     });
    connections_->setMoonlightManager(&moonlight_);
    if (powerBridge_ != nullptr) {
        composer::HostPowerPort hostPower;
        hostPower.macAddressForPc = [this](const QString& pcId) -> QString {
            if (const QString satMac = wifi_->macAddressFor(pcId); !satMac.isEmpty()) {
                return satMac;
            }
            if (const auto moon = moonlight_.rememberedHostInfo(pcId);
                moon.has_value() && !moon->macAddress.isEmpty()) {
                return moon->macAddress;
            }
            for (const auto& row : moonlight_.hostRows()) {
                if (row.id == pcId && !row.macAddress.isEmpty()) { return row.macAddress; }
            }
            return {};
        };
        hostPower.lastIpForPc = [this](const QString& pcId) -> QString {
            for (const auto& rem : wifi_->remembered()) {
                if (rem.id == pcId) { return rem.ip; }
            }
            if (const auto moon = moonlight_.rememberedHostInfo(pcId); moon.has_value()) {
                return moon->ip;
            }
            return {};
        };
        hostPower.isMoonlightHost = [this](const QString& pcId) {
            if (pcId.isEmpty()) { return false; }
            for (const auto& row : moonlight_.hostRows()) {
                if (row.id == pcId) { return true; }
            }
            return false;
        };
        hostPower.sendWakeOnLan = [](const std::string& mac, const std::string& lastIp) {
            return source::net::WakeOnLanSender::sendMagicPacket(mac, lastIp);
        };
        hostPower.probeMoonlightHost = [this](const QString& pcId) { moonlight_.probeHost(pcId); };
        hostPower.reconnectSatellite = [this](const QString& pcId) {
            connections_->reconnectConnectionForWake(pcId);
        };
        hostPower.launchQueuedApp = [this](const QString& pcId, const QString& appId) {
            if (pcId.isEmpty() || appId.isEmpty()) { return; }
            if (pcId.startsWith(QLatin1String("ml:"))) {
                moonlight_.connectHost(pcId, appId);
            } else if (multiStream_ != nullptr) {
                multiStream_->playApp(pcId, appId);
            }
        };
        hostPower.requestSatelliteSleep =
            [this](const QString& pcId, std::function<void(int, bool, const QString&)> onResult) {
                wifi_->requestHostSleep(pcId, std::move(onResult));
            };
        powerBridge_->setHostPowerPort(std::move(hostPower));
    }
    if (multiStream_ != nullptr) {
        multiStream_->setAutoBindCallback(
            [this](const QString& pcId) { return autoBindUnboundControllers(pcId); });
        QObject::connect(multiStream_.get(), &composer::MultiStreamController::changed, this,
                         &AppModel::reconcileHighRateSession);
    }
    if (mediaSupervisor_ != nullptr) {
        QObject::connect(mediaSupervisor_.get(),
                         &composer::MediaPipelineSupervisor::soundAloneChanged, this,
                         &AppModel::republishTrayContext);
    }
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::toggleMicMuteRequested, this,
                     &AppModel::toggleAllMics);
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::scanForPcsRequested, this,
                     &AppModel::rescanAll);
    taskbarUpdateSub_ = updateCoordinator_.status().subscribe(
        [this](const reducer::UpdateStatus&) { republishTaskbar(); }, /*emitCurrent=*/false);

    // Every actuator cap goes through the one router, so the descriptor claims
    // exactly what actuate*() would land: the SDL probe for a framework slot,
    // the parser family plus a live claim for a synthetic one.
    hub_->setLightbarCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId),
                                            reducer::FeedbackKind::Lightbar);
    });

    // Protocol 2. The router's answer: a live Direct claim, or a Standard slot
    // whose SDL driver takes the DualSense effect body. Any other Standard
    // slot never advertises them, so the satellite never sends 0x0010 /
    // 0x0011 into a path that would drop them.
    hub_->setTriggerEffectsCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId),
                                            reducer::FeedbackKind::TriggerEffects);
    });
    hub_->setPlayerLedsCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId),
                                            reducer::FeedbackKind::PlayerLeds);
    });

    // CAP_MOTION is sent iff the pad HAS a gyro and the user left motion
    // enabled, so an Xbox pad never advertises it. Same rule as
    // MotionCapability::toCapBits. A synthetic slot reads the parser family, so
    // a Direct-claimed DualSense/DS4/Switch Pro advertises the IMU its decoder
    // streams (a bridge-only scan used to miss it, and the satellite dropped
    // every MOTION packet a Direct pad sent).
    hub_->setMotionCapabilityFn([this](const QString& slotId) {
        return featureSettings_->motionForwardingEnabled() && slotHardware(slotId).hasMotion &&
               motionEnabledStore_.isEnabled(slotId.toStdString());
    });

    // CAP_RUMBLE follows the active path's real actuator and the global rumble gate.
    hub_->setRumbleCapabilityFn([this](const QString& slotId) {
        return featureSettings_->rumbleForwardingEnabled() &&
               reducer::slotCarriesFeedback(feedbackInputs(slotId), reducer::FeedbackKind::Rumble);
    });

    // CAP_MIC / CAP_SPEAKER / CAP_HAPTIC_AUDIO are promises the host streams on,
    // or lights the mute lamp on, with no check of its own, so each is the
    // engines' own rule (audio::audioCapAdvertised): the audio route (the
    // matcher's answer for the slot's USB pad, on either HID path), the
    // per-binding toggle, the host's grant on the bound connection, and no
    // endpoint the audio stack refused. The haptic lanes ride the speaker
    // toggle: one endpoint, one switch, and a user who switched the pad's
    // audio off wants the host to fall back to rumble, not to keep streaming
    // a waveform nobody plays.
    hub_->setMicCapabilityFn([this](const QString& slotId) { return micCapAdvertised(slotId); });
    hub_->setSpeakerCapabilityFn(
        [this](const QString& slotId) { return speakerCapAdvertised(slotId); });
    hub_->setHapticAudioCapabilityFn(
        [this](const QString& slotId) { return hapticAudioCapAdvertised(slotId); });
    // CAP_EXTENDED_BUTTONS (protocol 4) is the pad's own: the model table for a
    // Direct pad, SDL's mapping for a Standard one. No user switch, like the
    // other hardware facts.
    hub_->setExtendedButtonsCapabilityFn(
        [this](const QString& slotId) { return slotHardware(slotId).hasExtendedButtons; });

    // The user's Emulate override wins over the SDL hardware classification;
    // resolveControllerType applies that ladder.
    hub_->setControllerTypeFn(
        [this](const QString& slotId) { return resolveControllerType(slotId); });

    hub_->setTouchpadModeFn([this](const QString& slotId) { return declaredTouchpadMode(slotId); });

    // Dormant until start() arms the scan timer. reconcile() then auto-claims
    // the verified fast-lane models; every other or failed pad stays on SDL via
    // the FSM's Routed phase.
    usbManager_ = std::make_unique<source::usb::UsbGamepadManager>(usbGateway_.get(), &processor_,
                                                                   &usbPathStore_, &usbObserver_);
    router_ = std::make_unique<SlotRouter>(SlotRouter::Dependencies{
        hub_.get(), wifi_.get(), &processor_, bridge_.get(), usbManager_.get(), &moonlight_,
        &motionEnabledStore_, &rumbleEnabledStore_, featureSettings_.get(), &speakerEngine_,
        &lightbarEnabledStore_});
    router_->attach();
    benchClock_ = std::make_unique<composer::QtBenchClock>();
    bench_ = std::make_unique<composer::FeedbackBenchCoordinator>(router_.get(), &audioGateway_,
                                                                  &padOutcomes_, benchClock_.get());
    QObject::connect(bench_.get(), &composer::FeedbackBenchCoordinator::benchChanged, this,
                     &AppModel::reconcileHighRateSession);
    // The rumble and per-controller light bar switches ride the published routes, so a flip
    // republishes them.
    rumbleSwitchSub_ = rumbleEnabledStore_.state().subscribe(
        [this](const source::RumbleEnabledMap&) { republishRouting(); }, /*emitCurrent=*/false);
    lightbarSwitchSub_ = lightbarEnabledStore_.state().subscribe(
        [this](const source::LightbarEnabledMap&) { republishRouting(); }, /*emitCurrent=*/false);
    // D-4 global forwarded-feature switches republish lock-free routes and re-declare caps.
    QObject::connect(featureSettings_.get(), &FeatureSettings::changed, this, [this] {
        republishRouting();
        moonlight_.refreshMotionSwitches();
        const auto bindings = hub_->bindings();
        for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
            republishSlotCaps(it.key());
        }
    });
    // A trackpad pick moves the pad's decoder and the slot's declared touchpadMode.
    trackpadPickSub_ = trackpadPickStore_.state().subscribe(
        [this](const source::TrackpadPickMap&) { syncTrackpadPicks(); }, /*emitCurrent=*/false);
    // Event-driven HID/audio notifications + off-main-thread SetupAPI scan.
    QObject::connect(&usbNotify_, &source::usb::UsbDeviceNotification::hidDevicesChanged, this,
                     &AppModel::scheduleUsbScan);
    QObject::connect(&usbNotify_, &source::usb::UsbDeviceNotification::audioDevicesChanged, this,
                     &AppModel::onAudioDevicesChanged);
    QObject::connect(usbScanWatcher_.get(),
                     &QFutureWatcher<std::vector<source::usb::UsbDeviceInfo>>::finished, this,
                     &AppModel::onUsbScanFinished);
    // Single-shot confirmation scan 500 ms after a pad's first missed scan so
    // unplugs confirm cleanly without a 1 Hz background poll.
    usbDepartureConfirmTimer_->setSingleShot(true);
    usbDepartureConfirmTimer_->setInterval(500);
    QObject::connect(usbDepartureConfirmTimer_.get(), &QTimer::timeout, this,
                     &AppModel::scheduleUsbScan);
    // Active ONLY while Direct claims or async hardware reads exist; performs
    // zero SetupAPI enumeration.
    usbDirectHealthTimer_->setInterval(1000);
    QObject::connect(usbDirectHealthTimer_.get(), &QTimer::timeout, this,
                     &AppModel::onDirectHealthTick);
    // Slow safety fallback used ONLY if RegisterDeviceNotificationW fails.
    usbFallbackScanTimer_->setInterval(10'000);
    QObject::connect(usbFallbackScanTimer_.get(), &QTimer::timeout, this,
                     &AppModel::scheduleUsbScan);

    // emitCurrent=false because the explicit push below covers the initial
    // state; the subscription handles only subsequent republishes.
    joystickRemapSub_ = joystickRemapStore_.state().subscribe(
        [this](const source::JoystickRemapMap&) { pushJoystickRemapsToBridge(); },
        /*emitCurrent=*/false);
    pushJoystickRemapsToBridge();

    controllerActivity_.setIdleTimeoutMinutes(keepAwakeStore_.idleTimeoutMinutes());
    keepAwakePrefsSub_ = keepAwakeStore_.state().subscribe(
        [this](const reducer::KeepAwakePreferences& prefs) {
            controllerActivity_.setIdleTimeoutMinutes(prefs.idleTimeoutMinutes);
        },
        /*emitCurrent=*/false);

    // Each start() applies its current value immediately, so the persisted wake
    // intent, palette and crash switch all take effect without waiting for a
    // first change.
    wakeController_.start();
    themeController_.start();
    crashController_.start();

    // The CounterSource borrows processor_, which outlives it. slotId is the
    // SDL device id or USB-direct synthetic key — exactly the key
    // processor_.publish() counts under, so no translation is needed.
    inputRateStore_ = std::make_unique<source::InputRateStore>(
        [this](const std::string& slotId) -> source::SlotInputCounters {
            const auto c = processor_.inputCounters(slotId);
            return source::SlotInputCounters{c.gamepadEvents, c.motionEvents};
        });
    inputRatesSub_ = inputRateStore_->state().subscribe(
        [this](const source::SlotInputRatesMap& rates) { onInputRatesChanged(rates); },
        /*emitCurrent=*/false);
    // sampleAt() is pumped with the steady clock rather than the store's own
    // QTimer, so sampling stays on the AppModel's thread alongside the slot-list
    // state it patches.
    inputRateTimer_->setInterval(1000);
    QObject::connect(inputRateTimer_.get(), &QTimer::timeout, this, [this] {
        const auto nowUs =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
        inputRateStore_->sampleAt(nowUs);
        controllerActivity_.sampleAt(steadyNowMs());
    });

    // The database in force before the first rebuild matches a pad to it. Loading reads the
    // bundled resource and the cache, about half a megabyte; the first network check is ten
    // seconds after start().
    controllerDbStore_ = std::make_unique<source::controllerdb::ControllerDbStore>(
        &controllerDbPrefs_, QString::fromLatin1(source::controllerdb::kBundledDbDir),
        source::controllerdb::controllerDbCacheRoot());
    controllerDbStore_->load();
    // Before the first scan and before the SDL thread starts: a pad that attaches reads the
    // database in force then, and keeps that model while it stays.
    refreshPadModels();
    controllerDbSub_ = controllerDbStore_->state().subscribe(
        [this](const source::controllerdb::ControllerDbStatus&) { refreshPadModels(); },
        /*emitCurrent=*/false);
    controllerDbGateway_ = std::make_unique<source::controllerdb::HttpControllerDbGateway>();
    controllerDbCoordinator_ = std::make_unique<composer::ControllerDbCoordinator>(
        controllerDbStore_.get(), &controllerDbPrefs_, controllerDbGateway_.get(), &wallClockMs,
        nullptr);
    machine_ = source::readMachineIdentity();
    diagnosticsHandoff_ = std::make_unique<source::DiagnosticsHandoff>(nullptr);

    rebuild();
}

AppModel::~AppModel() {
    // 0. Mark not started and sever all inbound Qt signals + Observable subscriptions targeting
    //    `this` FIRST so teardown cannot re-enter reconcileForegroundDiscovery() /
    //    reconcileInputRateTimer() / rebuild() and restart timers or discovery threads.
    started_ = false;
    QObject::disconnect(&moonlight_, nullptr, this, nullptr);
    if (wifi_ != nullptr) { QObject::disconnect(wifi_.get(), nullptr, this, nullptr); }
    if (hub_ != nullptr) { QObject::disconnect(hub_.get(), nullptr, this, nullptr); }
    if (bridge_ != nullptr) { QObject::disconnect(bridge_.get(), nullptr, this, nullptr); }
    if (featureSettings_ != nullptr) {
        QObject::disconnect(featureSettings_.get(), nullptr, this, nullptr);
    }
    if (backgroundCoordinator_ != nullptr) {
        QObject::disconnect(backgroundCoordinator_.get(), nullptr, this, nullptr);
    }
    sleepCoordinator_.reset();
    endGoodbyeWaits();
    if (multiStream_ != nullptr) {
        QObject::disconnect(multiStream_.get(), nullptr, this, nullptr);
    }
    if (mediaSupervisor_ != nullptr) {
        QObject::disconnect(mediaSupervisor_.get(), nullptr, this, nullptr);
    }
    QObject::disconnect(&usbNotify_, nullptr, this, nullptr);
    QObject::disconnect(usbScanWatcher_.get(), nullptr, this, nullptr);

    windowVisibleSub_ = {};
    streamingDiscoverySub_ = {};
    taskbarUpdateSub_ = {};
    keepAwakePrefsSub_ = {};
    rumbleSwitchSub_ = {};
    lightbarSwitchSub_ = {};
    trackpadPickSub_ = {};
    inputRatesSub_ = {};
    joystickRemapSub_ = {};
    motionSwitchSub_ = {};
    controllerDbSub_ = {};

    // 1. Stop Diagnostics bench first (clock before bench, both before router & audio).
    benchClock_.reset();
    bench_.reset();

    // 2. Stop all timers, watchers, notifications, and producer threads BEFORE tearing down
    //    any state or routing tables so no async tick or background report races teardown.
    foregroundDiscoveryTimer_->stop();
    autoReconnectTimer_->stop();
    usbNotify_.stop();
    usbDepartureConfirmTimer_->stop();
    usbDirectHealthTimer_->stop();
    usbFallbackScanTimer_->stop();
    inputRateTimer_->stop();
    highResTimer_.setActive(false);

    bridge_->stop();
    if (powerBridge_ != nullptr) { powerBridge_->prepareQuitStopScreen(); }
    bluetoothRadio_.reset();
    powerBridge_.reset();
    multiStream_.reset();
    mediaSupervisor_.reset();
    screenRegistry_.reset();
    castPoller_.reset();
    screenTransport_.reset();
    screenScheduler_.reset();

    // Detach cross-references before tearing down MoonlightManager (connections_ is declared
    // above moonlight_ and thus destroyed after it).
    if (connections_ != nullptr) {
        connections_->cancelCustomConnection();
        connections_->setMoonlightManager(nullptr);
    }
    moonlight_.setMotionSwitch({});
    moonlight_.setTouchpadPick({});

    wifi_->cancelDiscovery();
    moonlight_.cancelDiscovery();
    for (const auto& row : moonlight_.hostRows()) { moonlight_.disconnectHost(row.id); }
    wifi_->stopEverySession();

    if (usbScanWatcher_->isRunning()) { usbScanWatcher_->waitForFinished(); }

    // 3. Detach shell bridges so no tray icon, taskbar badge, or power filter outlives us.
    taskbarController_.stop();
    trayController_.stop();
    sleepMonitor_->stop();

    // 4. Detach SlotRouter (which clears processor_.setSink(nullptr) and waits quiescent on all
    //    RCU GraceEpochs) BEFORE destroying usbManager_, usbGateway_, inputRateStore_, or hub_.
    router_.reset();
    inputRateStore_.reset();
    usbManager_.reset();
    usbGateway_.reset();
    controllerDbCoordinator_.reset();
    diagnosticsHandoff_.reset();
}

std::optional<diagnostics::PowerStatusBytes> AppModel::readPowerStatus() const {
    return source::readPowerStatus();
}

std::optional<int> AppModel::countUsbHostControllers() const {
    return source::countUsbHostControllers();
}

void AppModel::installRumbleHandlers() {
    QSet<QString> liveIds;
    for (auto* conn : wifi_->connections()) {
        const QString id = conn->id();
        liveIds.insert(id);
        if (rumbleWiredConnections_.contains(id)) { continue; }
        rumbleWiredConnections_.insert(id);
        router_->installFeedbackHandlers(*conn, id);
    }
    for (auto it = rumbleWiredConnections_.begin(); it != rumbleWiredConnections_.end();) {
        if (!liveIds.contains(*it)) {
            const QString gone = *it;
            it = rumbleWiredConnections_.erase(it);
            router_->releaseSessionParticipant(gone);
        } else {
            ++it;
        }
    }
}

void AppModel::setShellCopy(source::TrayCopy trayCopy, const source::TaskbarCopy& taskbarCopy) {
    if (tray_ != nullptr) { tray_->setCopy(std::move(trayCopy)); }
    if (taskbarGateway_ != nullptr) { taskbarGateway_->setCopy(taskbarCopy); }
}

void AppModel::start() {
    bridge_->start(featureSettings_->pumpPolicy());
    wifi_->autoReconnectAll();
    autoReconnectTimer_->start();
    started_ = true;
    reconcileForegroundDiscovery();
    // Register Win32 WM_DEVICECHANGE notifications for HID + audio endpoints
    // and kick off ONE asynchronous initial HID scan off the main thread.
    const bool hidRegistered = usbNotify_.start();
    scheduleUsbScan();
    if (!hidRegistered) { usbFallbackScanTimer_->start(); }
    reconcileInputRateTimer();
    reconcileHighRateSession();
    // Both touch the shell, so they belong here and not in the constructor: a
    // test that builds an AppModel must not add an icon to the notification
    // area or filter the application's native events.
    sleepMonitor_->start();
    trayController_.start();
    taskbarController_.start();
    republishTrayContext();
    republishTaskbar();
    // Last: the janitor pass and the staged-update scan are disk IO, and the
    // first check is 15 s out, so nothing here delays the first frame.
    updateCoordinator_.start();
    // Ten seconds out, then every six hours; nothing at all while its switch is off.
    controllerDbCoordinator_->start();
}

void AppModel::clearPairingTarget() {
    if (!state_.pairingTarget.has_value()) { return; }
    state_.pairingTarget.reset();
    emit stateChanged();
}

void AppModel::onHubChanged() {
    state_.connections = hub_->connections();
    rebuild();
}

void AppModel::onHostControllerAudioChanged(const QString& connId) {
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        if (it.value() == connId) { republishSlotCaps(it.key()); }
    }
}

void AppModel::onBridgeDevicesChanged() {
    // Configure at device-add, never per event. The bridge already installed
    // its default at attach; a saved override overwrites it here. Departed
    // devices are pruned so a re-plug re-applies.
    const auto devices = bridge_->devices();
    QSet<QString> present;
    for (const auto& d : devices) {
        present.insert(d.id);
        if (deadzonePushedDevices_.contains(d.id)) { continue; }
        deadzonePushedDevices_.insert(d.id);
        if (auto dz = deadzoneRepo_.deadzonesFor(d.id)) {
            processor_.setDeadzones(d.id.toStdString(), {dz->stickFlat, dz->triggerFlat});
        }
    }
    for (auto it = deadzonePushedDevices_.begin(); it != deadzonePushedDevices_.end();) {
        it = present.contains(*it) ? std::next(it) : deadzonePushedDevices_.erase(it);
    }

    // A freshly-attached generic pad must decode under its saved remap from the
    // FIRST report, hence the re-push on every device change.
    pushJoystickRemapsToBridge();

    // An SDL device appearing or disappearing is a framework up/down signal for
    // the USB FSM, since SDL is the "framework" path on Windows.
    syncFrameworkPresence();

    rebuild();
    if (started_) { scheduleUsbScan(); }
}

void AppModel::applyDeadzones(const QString& deviceId, const input::deadzone::Deadzones& dz) {
    processor_.setDeadzones(deviceId.toStdString(), {dz.stickFlat, dz.triggerFlat});
}

void AppModel::pushJoystickRemapsToBridge() {
    // Keys are "%04x:%04x" vid:pid strings; the bridge keys by two ints. A
    // malformed key is skipped rather than fatal, for forward-compat with a
    // future key format.
    for (const auto& [key, remap] : joystickRemapStore_.state().value()) {
        const auto colon = key.find(':');
        if (colon == std::string::npos) { continue; }
        bool okV = false;
        bool okP = false;
        const int vendorId =
            static_cast<int>(QString::fromStdString(key.substr(0, colon)).toUInt(&okV, 16));
        const int productId =
            static_cast<int>(QString::fromStdString(key.substr(colon + 1)).toUInt(&okP, 16));
        if (!okV || !okP) { continue; }
        bridge_->setJoystickRemap(vendorId, productId, remap);
    }
}

input::JoystickRemap AppModel::remapFor(int vendorId, int productId) const {
    if (const auto r = joystickRemapStore_.remapFor(vendorId, productId)) { return *r; }
    return input::JoystickRemap{};
}

void AppModel::setJoystickRemap(int vendorId, int productId, const input::JoystickRemap& remap) {
    // The store subscription re-pushes the whole set into the bridge, so the new
    // layout takes effect on the next report.
    joystickRemapStore_.setRemap(vendorId, productId, remap);
}

void AppModel::clearJoystickRemap(int vendorId, int productId) {
    // The store-driven re-push only INSTALLS present entries, never erases a
    // dropped one, so the bridge needs the explicit clear or it keeps the stale
    // remap.
    joystickRemapStore_.clearRemap(vendorId, productId);
    bridge_->clearJoystickRemap(vendorId, productId);
}

void AppModel::setInputCaptureEnabled(bool enabled) {
    inputCaptureActive_ = enabled;
    bridge_->setJoystickCaptureEnabled(enabled);
    reconcileHighRateSession();
}

void AppModel::setInputInspectionActive(bool active) {
    if (inputInspectionActive_ == active) { return; }
    inputInspectionActive_ = active;
    reconcileInputRateTimer();
    reconcileHighRateSession();
}

void AppModel::setPriorityDiscoveryActive(bool active) {
    if (priorityDiscoveryActive_ == active) { return; }
    priorityDiscoveryActive_ = active;
    reconcileForegroundDiscovery();
}

void AppModel::rescanAll() {
    if (sleeping_) { return; }
    if (discoveryActive_) { foregroundDiscoveryTimer_->start(); }
    runForegroundDiscoverySweep();
}

void AppModel::stopAllStreaming() {
    for (const auto& summary : state_.connections) {
        if (summary.live == models::LinkState::Connected ||
            summary.live == models::LinkState::Connecting ||
            summary.live == models::LinkState::Unstable) {
            wifi_->disconnect(summary.id);
        }
    }
    const auto hosts = moonlight_.hostRows();
    for (const auto& host : hosts) {
        if (host.phaseToken == QLatin1String("streaming") ||
            host.phaseToken == QLatin1String("faltering") ||
            host.phaseToken == QLatin1String("connecting") ||
            host.phaseToken == QLatin1String("launching")) {
            moonlight_.disconnectHost(host.id);
        }
    }
}

void AppModel::setTaskbarApplyInFlight(bool inFlight) {
    if (taskbarApplyInFlight_ == inFlight) { return; }
    taskbarApplyInFlight_ = inFlight;
    republishTaskbar();
}

void AppModel::republishTrayContext() {
    reducer::TrayContext ctx;
    for (const auto& summary : state_.connections) {
        if (summary.live == models::LinkState::Connected ||
            summary.live == models::LinkState::Unstable) {
            ++ctx.onlinePcs;
        }
    }
    const auto hosts = moonlight_.hostRows();
    for (const auto& host : hosts) {
        if (host.phaseToken == QLatin1String("streaming") ||
            host.phaseToken == QLatin1String("faltering")) {
            ++ctx.onlinePcs;
        }
    }
    ctx.micArmed = !armedMicSlotIds_.empty();
    ctx.micMuted = micIndicator_ == reducer::MicIndicatorState::Muted;
    ctx.scanning = wifi_->isScanning() || moonlight_.isScanning();
    if (mediaSupervisor_ != nullptr) {
        ctx.soundAlonePcName = mediaSupervisor_->soundAlonePcName().toStdString();
    }
    trayContext_.set(ctx);
}

composer::AutoBindResult AppModel::autoBindUnboundControllers(const QString& pcId) {
    composer::AutoBindResult result;
    if (pcId.isEmpty() || wifi_ == nullptr || hub_ == nullptr) { return result; }
    const auto* conn = wifi_->get(pcId);
    if (conn == nullptr || conn->state() != net::SessionState::Live) { return result; }

    const int capacity = std::max(1, conn->maxControllers());
    const int occupied = conn->ownSlots() + conn->otherSlots();
    int remaining = std::max(0, capacity - occupied);
    if (remaining <= 0) { return result; }

    std::vector<dish::screen::AutoBindCandidate> candidates;
    QHash<QString, QString> namesBySlot;
    QHash<QString, models::BuiltInPadKind> builtInKindsBySlot;
    candidates.reserve(static_cast<std::size_t>(state_.slotList.size()));
    for (const auto& s : state_.slotList) {
        dish::screen::AutoBindCandidate c;
        c.slotId = s.id.toStdString();
        c.connected = true;
        c.bindable = s.bindable && !s.registering;
        c.bound = s.boundConnectionId.has_value() || !moonlight_.boundHostFor(s.id).isEmpty();
        c.waitingForController = s.waitingForController;
        candidates.push_back(std::move(c));
        namesBySlot.insert(s.id, s.name);
        builtInKindsBySlot.insert(s.id, s.builtInKind);
    }

    const auto selected = dish::screen::selectAutoBindSlots(candidates);
    QStringList toBind;
    toBind.reserve(static_cast<qsizetype>(
        std::min<std::size_t>(selected.size(), static_cast<std::size_t>(std::max(0, remaining)))));
    for (const auto& slotIdStd : selected) {
        if (remaining <= 0) { break; }
        const QString slotId = QString::fromStdString(slotIdStd);
        toBind.append(slotId);
        result.slotIds.append(slotId);
        result.slotNames.append(namesBySlot.value(slotId, slotId));
        result.slotBuiltInKinds.append(
            builtInKindsBySlot.value(slotId, models::BuiltInPadKind::None));
        --remaining;
    }
    if (!toBind.isEmpty()) {
        hub_->bindBatch(toBind, pcId);
        QStringList& tracked = autoBoundByStreamSlots_[pcId];
        for (const QString& slotId : toBind) {
            if (!tracked.contains(slotId)) { tracked.append(slotId); }
        }
        lastAutoBoundPcId_ = pcId;
        lastAutoBoundSlots_ = toBind;
    }
    return result;
}

void AppModel::undoAutoBoundControllers() {
    if (hub_ == nullptr || lastAutoBoundSlots_.isEmpty()) { return; }
    for (const QString& slotId : lastAutoBoundSlots_) {
        if (hub_->bindings().value(slotId) == lastAutoBoundPcId_) { hub_->unbind(slotId); }
    }
    if (!lastAutoBoundPcId_.isEmpty()) {
        auto& tracked = autoBoundByStreamSlots_[lastAutoBoundPcId_];
        for (const QString& slotId : lastAutoBoundSlots_) { tracked.removeAll(slotId); }
        if (tracked.isEmpty()) { autoBoundByStreamSlots_.remove(lastAutoBoundPcId_); }
    }
    lastAutoBoundPcId_.clear();
    lastAutoBoundSlots_.clear();
}

void AppModel::releaseAutoBoundControllers(const QString& pcId) {
    if (hub_ == nullptr || pcId.isEmpty()) { return; }
    const QStringList tracked = autoBoundByStreamSlots_.take(pcId);
    for (const QString& slotId : tracked) {
        if (hub_->bindings().value(slotId) == pcId) { hub_->unbind(slotId); }
    }
    if (lastAutoBoundPcId_ == pcId) {
        lastAutoBoundPcId_.clear();
        lastAutoBoundSlots_.clear();
    }
}

void AppModel::republishTaskbar() {
    reducer::TaskbarInputs in;
    in.streamingSlots = streamingSlotCount_.value();
    in.applyInFlight = taskbarApplyInFlight_;

    const reducer::UpdateStatus upd = updateCoordinator_.status().value();
    in.updateDownloading = upd.phase == reducer::UpdatePhase::Downloading;
    in.updateVerifying = upd.phase == reducer::UpdatePhase::Verifying;
    in.progressError = upd.phase == reducer::UpdatePhase::Failed;
    in.updateReceivedBytes = static_cast<std::uint64_t>(upd.receivedBytes);
    in.updateTotalBytes = static_cast<std::uint64_t>(upd.totalBytes);

    for (const auto& summary : state_.connections) {
        if (summary.trust == reducer::SatelliteTrust::NotPaired) { continue; }
        reducer::JumpListPcEntry pc;
        pc.id = summary.id.toStdString();
        const QString fallback = summary.detail.isEmpty() ? summary.id : summary.detail;
        pc.label = (summary.label.isEmpty() ? fallback : summary.label).toStdString();
        pc.live = summary.live == models::LinkState::Connected ||
                  summary.live == models::LinkState::Unstable;
        in.pairedPcs.push_back(std::move(pc));
    }
    const auto hosts = moonlight_.hostRows();
    for (const auto& host : hosts) {
        const bool live = host.phaseToken == QLatin1String("streaming") ||
                          host.phaseToken == QLatin1String("faltering");
        if (live) {
            const int bound = moonlight_.boundSlotCount(host.id);
            in.streamingSlots += bound > 0 ? bound : 1;
        }
        if (!host.paired) { continue; }
        reducer::JumpListPcEntry pc;
        pc.id = host.id.toStdString();
        pc.label = (host.name.isEmpty() ? host.ip : host.name).toStdString();
        pc.live = live;
        in.pairedPcs.push_back(std::move(pc));
    }

    taskbarController_.update(reducer::deriveTaskbarPresentation(in));
}

void AppModel::runForegroundDiscoverySweep() {
    wifi_->startDiscovery();
    moonlight_.startDiscovery();
}

void AppModel::reconcileForegroundDiscovery(bool forceRescan) {
    reducer::ForegroundDiscoveryInputs inputs;
    inputs.started = started_;
    inputs.windowVisible = backgroundCoordinator_->windowVisible().value();
    inputs.sleeping = sleeping_;
    inputs.activeStreaming = streamingSlotCount_.value() > 0 || moonlight_.hasActiveSession();
    inputs.onPrioritySurface = priorityDiscoveryActive_;

    const auto transition = reducer::reduceForegroundDiscovery(discoveryActive_, inputs);
    const bool activeChanged = transition.nextActive != discoveryActive_;
    discoveryActive_ = transition.nextActive;

    if (transition.action == reducer::ForegroundDiscoveryAction::PauseAndCancel) {
        foregroundDiscoveryTimer_->stop();
        wifi_->cancelDiscovery();
        moonlight_.cancelDiscovery();
    } else if (transition.action == reducer::ForegroundDiscoveryAction::StartOrResume ||
               (forceRescan && discoveryActive_)) {
        foregroundDiscoveryTimer_->start();
        runForegroundDiscoverySweep();
    }

    if (activeChanged) { emit discoveryActiveChanged(); }
}

// Windows stops the PC once its suspend broadcast is answered, and a goodbye leaves only while
// this thread's event loop runs. Each suspend notice therefore waits until every satellite has
// been told, and no longer than the single budget set when the sleep began.
void AppModel::letGoodbyesLeave() {
    if (wifi_ == nullptr || !wifi_->isSayingGoodbye() || goodbyeTime_.hasExpired()) { return; }
    QEventLoop loop;
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::goodbyesSaid, &loop,
                     &QEventLoop::quit);
    QTimer::singleShot(goodbyeTime_.remainingTimeAsDuration(), &loop, &QEventLoop::quit);
    const QPointer<AppModel> self(this);
    goodbyeLoops_.push_back(&loop);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (self != nullptr) { std::erase(goodbyeLoops_, &loop); }
}

void AppModel::endGoodbyeWaits() {
    goodbyeTime_.setRemainingTime(0);
    for (QEventLoop* loop : goodbyeLoops_) { loop->quit(); }
}

void AppModel::onSleepEffect(reducer::SleepEffect effect) {
    switch (effect) {
    case reducer::SleepEffect::None:
        break;
    case reducer::SleepEffect::TearDown:
        sleeping_ = true;
        powerBridge_->pauseForSleep();
        connections_->prepareForSleep();
        goodbyeTime_.setRemainingTime(goodbyeWait_);
        reconcileForegroundDiscovery();
        reconcileInputRateTimer();
        reconcileHighRateSession();
        letGoodbyesLeave();
        break;
    case reducer::SleepEffect::Hold:
        letGoodbyesLeave();
        break;
    case reducer::SleepEffect::Reconnect:
        endGoodbyeWaits();
        sleeping_ = false;
        connections_->resumeFromSleep();
        powerBridge_->resumeFromSleep();
        reconcileForegroundDiscovery(/*forceRescan=*/true);
        reconcileInputRateTimer();
        reconcileHighRateSession();
        scheduleUsbScan();
        break;
    }
}

void AppModel::onWifiEvent(const net::ConnectionEvent& evt) {
    switch (evt.kind) {
    case net::ConnectionEventKind::PairingRequired:
        state_.pairingTarget = evt.server;
        emit stateChanged();
        break;
    case net::ConnectionEventKind::Error:
        if (!evt.error.empty()) { emit noticeRaised(evt.error); }
        break;
    }
}

void AppModel::onUsbNotice(const reducer::UsbController& c, reducer::UsbNotice notice) {
    models::UserNoticeKind kind = models::UserNoticeKind::None;
    switch (notice) {
    case reducer::UsbNotice::SwitchToDirectFailed:
        kind = models::UserNoticeKind::UsbSwitchToDirectFailed;
        break;
    case reducer::UsbNotice::NeedsReplug:
        kind = models::UserNoticeKind::UsbNeedsReplug;
        break;
    case reducer::UsbNotice::RolledBackToDirect:
        kind = models::UserNoticeKind::UsbRolledBackToDirect;
        break;
    case reducer::UsbNotice::RestoreFailed:
        kind = models::UserNoticeKind::UsbRestoreFailed;
        break;
    }
    if (kind != models::UserNoticeKind::None) {
        emit noticeRaised(models::UserNotice{kind, c.name});
    }
}

bool AppModel::patchSlotDirectPollRates() {
    bool visibleChange = false;
    for (auto& s : state_.slotList) {
        if (!s.usbDirect) { continue; }
        const int nextHz = usbPollRateHz_.value(s.id, 0);
        if (s.liveRates.directPollHz != nextHz) {
            s.liveRates.directPollHz = nextHz;
            visibleChange = true;
        }
    }
    return visibleChange;
}

// True when a rate moved or a departed pad's rate was dropped. Patches
// state_.slotList in-place and emits the lightweight slotRatesChanged() signal
// so ±1 Hz USB poll jitter NEVER triggers a full AppModel::rebuild() or
// SlotRouter quiescent wait.
bool AppModel::applyUsbPollRates(const DirectPads& pads) {
    source::usb::UsbDeviceGateway* gw = usbGateway_.get();
    return applyUsbPollRatesWithReader(pads, steadyNowMs(), [gw](int id) -> std::int64_t {
        return gw != nullptr ? gw->completionCount(id) : 0;
    });
}

bool AppModel::applyUsbPollRatesWithReader(const DirectPads& pads, std::int64_t nowMs,
                                           const std::function<std::int64_t(int)>& completions) {
    const auto updates = usbPollSampler_.sampleAll(nowMs, directSyntheticIds(pads), completions);
    if (updates.empty()) {
        if (!pruneDeparted(usbPollRateHz_, pads)) { return false; }
        if (patchSlotDirectPollRates()) { emit slotRatesChanged(); }
        return true;
    }

    // The sampler is keyed by syntheticId but the UI's slot id is the pad's, so they are
    // translated here while both are in hand. A first sample emits no update and an idle one
    // emits 0; 0 reads as "pending".
    QHash<int, int> bySyntheticId;
    for (const auto& u : updates) { bySyntheticId.insert(u.deviceId, u.rateHz); }
    bool changed = false;
    for (const auto& pad : pads) {
        const auto it = bySyntheticId.constFind(pad.syntheticId);
        if (it == bySyntheticId.constEnd()) { continue; }
        const QString slotId = padSlotId(pad.key);
        if (usbPollRateHz_.value(slotId, -1) != it.value()) {
            usbPollRateHz_.insert(slotId, it.value());
            changed = true;
        }
    }
    const bool pruned = pruneDeparted(usbPollRateHz_, pads);
    if (!changed && !pruned) { return false; }
    if (patchSlotDirectPollRates()) { emit slotRatesChanged(); }
    return true;
}

void AppModel::scheduleUsbScan() {
    if (usbGateway_ == nullptr || usbManager_ == nullptr) { return; }
    if (usbScanInFlight_) {
        usbScanPending_ = true;
        return;
    }
    usbScanInFlight_ = true;
    usbScanPending_ = false;
    source::usb::UsbDeviceGateway* gw = usbGateway_.get();
    usbScanWatcher_->setFuture(QtConcurrent::run([gw] { return gw->enumerate(); }));
}

void AppModel::onUsbScanFinished() {
    usbScanInFlight_ = false;
    if (usbManager_ == nullptr) { return; }
    const std::vector<source::usb::UsbDeviceInfo> scan = usbScanWatcher_->result();
    usbManager_->reconcileWith(scan);

    const DirectPads pads = usbManager_->directPads();
    applyUsbPollRates(pads);
    syncTrackpadPicks();
    if (pruneDeparted(usbPadBattery_, pads)) { rebuild(); }
    heartbeatDirectBatteries();
    resolveAudioRoutes();

    if (usbManager_->hasPendingDepartureConfirmation()) {
        if (!usbDepartureConfirmTimer_->isActive()) { usbDepartureConfirmTimer_->start(); }
    } else {
        usbDepartureConfirmTimer_->stop();
    }
    syncDirectHealthTimer();

    if (usbScanPending_) { scheduleUsbScan(); }
}

void AppModel::onDirectHealthTick() {
    if (usbManager_ == nullptr) { return; }
    const bool needsRescan = usbManager_->tickDirectHealth();
    const DirectPads pads = usbManager_->directPads();
    applyUsbPollRates(pads);
    if (pruneDeparted(usbPadBattery_, pads)) { rebuild(); }
    heartbeatDirectBatteries();
    if (needsRescan) { scheduleUsbScan(); }
    syncDirectHealthTimer();
}

void AppModel::syncDirectHealthTimer() {
    const bool active =
        started_ && usbManager_ != nullptr && usbManager_->hasActiveDirectOrPending();
    if (active) {
        if (!usbDirectHealthTimer_->isActive()) { usbDirectHealthTimer_->start(); }
    } else if (usbDirectHealthTimer_->isActive()) {
        usbDirectHealthTimer_->stop();
    }
}

void AppModel::reconcileInputRateTimer() {
    const bool streaming = streamingSlotCount_.value() > 0 || moonlight_.hasActiveSession();
    const bool visible = backgroundCoordinator_->windowVisible().value();
    const bool wantRates = started_ && !sleeping_ && !state_.slotList.isEmpty() &&
                           (visible || streaming || inputInspectionActive_);
    if (wantRates) {
        if (!inputRateTimer_->isActive()) { inputRateTimer_->start(); }
    } else if (inputRateTimer_->isActive()) {
        inputRateTimer_->stop();
    }

    if (started_ && !usbNotify_.isHidRegistered()) {
        const bool wantFallback = !sleeping_ && (visible || streaming);
        if (wantFallback) {
            if (!usbFallbackScanTimer_->isActive()) { usbFallbackScanTimer_->start(); }
        } else if (usbFallbackScanTimer_->isActive()) {
            usbFallbackScanTimer_->stop();
        }
    }
}

void AppModel::reconcileHighRateSession() {
    const bool awake = started_ && !sleeping_;
    const bool screenOrSound =
        mediaSupervisor_ != nullptr && mediaSupervisor_->hasActiveScreenOrSound();
    const bool streaming =
        streamingSlotCount_.value() > 0 || moonlight_.hasActiveSession() || screenOrSound;
    const bool benchActive = bench_ != nullptr && bench_->anyRunning();
    const bool wantHighResTimer =
        awake && (streaming || inputInspectionActive_ || inputCaptureActive_ || benchActive);
    highResTimer_.setActive(wantHighResTimer);
    bridge_->setHighRateActive(awake &&
                               (inputInspectionActive_ || inputCaptureActive_ || benchActive));
}

void AppModel::onPadBatteryChanged(const reducer::DirectPadKey& pad, std::uint8_t level,
                                   std::uint8_t status) {
    const QString slotId = padSlotId(pad);
    const reducer::BatterySample sample{level, status};
    if (const auto it = usbPadBattery_.constFind(slotId);
        it != usbPadBattery_.constEnd() && *it == sample) {
        return;
    }
    usbPadBattery_.insert(slotId, sample);
    rebuild();
}

void AppModel::heartbeatDirectBatteries() {
    if (usbManager_ == nullptr) { return; }
    const auto now = std::chrono::steady_clock::now();
    QSet<QString> live;
    for (const auto& directPad : usbManager_->directPads()) {
        const QString slotId = padSlotId(directPad.key);
        live.insert(slotId);
        const auto sentAt = usbBatterySentAt_.constFind(slotId);
        if (sentAt != usbBatterySentAt_.constEnd() &&
            now - *sentAt < std::chrono::seconds(reducer::kBatteryReportIntervalSeconds)) {
            continue;
        }
        usbBatterySentAt_.insert(slotId, now);
        // Forwarded unconditionally on the cadence, like the SDL bridge's:
        // MSG_BATTERY is a heartbeat, and a lost one self-heals next tick.
        const auto host = util::readHostBattery();
        std::optional<reducer::BatterySample> pad;
        if (const auto it = usbPadBattery_.constFind(slotId); it != usbPadBattery_.constEnd()) {
            pad = *it;
        }
        const auto routed =
            reducer::resolveBattery(pad, reducer::BatterySample{host.level, host.status});
        router_->sendBattery(slotId, routed.wire.level, routed.wire.status);
    }
    // A slot that left Direct sends again from its first tick if it comes back.
    for (auto it = usbBatterySentAt_.begin(); it != usbBatterySentAt_.end();) {
        if (live.contains(it.key())) {
            ++it;
        } else {
            it = usbBatterySentAt_.erase(it);
        }
    }
}

void AppModel::onUsbDirectChanged() {
    // Safe to call re-entrantly from a UsbDirectObserver effect: the manager
    // runs effects with its own lock released, and rebuild() only takes a fresh
    // snapshot of controllers().
    rebuild();
    syncTrackpadPicks();
    resolveAudioRoutes();
    syncDirectHealthTimer();

    // A Direct->Standard pick parks the controller in AwaitingFramework, but on
    // Windows the SDL twin never left bridge_->devices(), so
    // syncFrameworkPresence's appearance diff won't re-fire FrameworkUp. QUEUED
    // because this callback came from inside applyEvent's effect dispatch and
    // settling re-enters applyEvent, which would mutate FSM state mid-dispatch.
    // The settle is idempotent, so the queued pass terminates.
    QMetaObject::invokeMethod(
        this, [this] { settleAwaitingFrameworkControllers(); }, Qt::QueuedConnection);
}

void AppModel::settleAwaitingFrameworkControllers() {
    if (usbManager_ == nullptr) { return; }
    // From the LIVE device list, not the last-pass cache, so a genuinely gone
    // device is absent here and left to time out into RestoreStuck/NeedsReplug
    // rather than getting a spurious FrameworkUp.
    QSet<int> present;
    for (const auto& d : bridge_->devices()) {
        if (d.vendorId == 0 || d.productId == 0) { continue; }
        present.insert(bits::packHigh16Low16(d.vendorId, d.productId));
    }
    for (const auto& [key, c] : usbManager_->controllers()) {
        if (reducer::shouldSettleAwaitingFramework(c.phase, present.contains(key))) {
            usbManager_->onFrameworkUp(c.vendorId, c.productId, key);
        }
    }
}

void AppModel::syncFrameworkPresence() {
    if (usbManager_ == nullptr) { return; }
    // The FSM's bind effect needs a frameworkId, so the model's vpKey stands in
    // as a stable surrogate: the Windows path binds by slot-id string, not the
    // numeric id, so only the up/down transitions matter.
    QSet<int> current;
    for (const auto& d : bridge_->devices()) {
        if (d.vendorId == 0 || d.productId == 0) { continue; }
        const int key = bits::packHigh16Low16(d.vendorId, d.productId);
        current.insert(key);
        if (!lastFrameworkVpKeys_.contains(key)) {
            usbManager_->onFrameworkUp(d.vendorId, d.productId, key);
        }
    }
    for (int key : lastFrameworkVpKeys_) {
        if (!current.contains(key)) {
            const std::uint32_t word = bits::asUint32(key);
            const int vendorId = static_cast<int>(word >> 16U);
            const int productId = static_cast<int>(word & 0xFFFFU);
            usbManager_->onFrameworkDown(vendorId, productId);
        }
    }
    lastFrameworkVpKeys_ = current;

    // Level-triggered, not only the appearance edge above: the SDL twin is
    // continuously present while a pad is claimed for Direct, so a controller
    // parked in AwaitingFramework by a release would never see a fresh edge. A
    // genuinely gone device is not in `current`, so its Timeout path is intact.
    for (const auto& [key, c] : usbManager_->controllers()) {
        if (reducer::shouldSettleAwaitingFramework(c.phase, current.contains(key))) {
            usbManager_->onFrameworkUp(c.vendorId, c.productId, key);
        }
    }
}

// Twin-dedup: a pad visible to BOTH SDL/XInput and the raw-HID gateway must stream via exactly
// one path. The hidden set goes into the bridge so those ids never reach the wire, their slots are
// dropped so they get no binding, and the synthetics are added in their place.
std::set<std::string>
AppModel::hideSdlTwinsOfClaimedPads(const DirectPads& pads,
                                    const QList<input::SDLGamepadBridge::Device>& sdlDevices) {
    std::vector<reducer::SyntheticTwin> synthetics;
    synthetics.reserve(pads.size());
    for (const auto& pad : pads) { synthetics.push_back({pad.key.vendorId, pad.key.productId}); }
    std::vector<reducer::RoutedDevice> routed;
    routed.reserve(static_cast<std::size_t>(sdlDevices.size()));
    for (const auto& d : sdlDevices) {
        routed.push_back(
            {d.id.toStdString(), d.vendorId, d.productId, /*disconnecting=*/false, d.bluetooth});
    }
    const std::set<std::string> hidden = reducer::suppressedRoutedIds(synthetics, routed);
    const std::unordered_set<std::string> hiddenSet(hidden.begin(), hidden.end());
    bridge_->setSuppressedDeviceIds(hiddenSet);
    return hidden;
}

void AppModel::appendSdlSlots(const QList<input::SDLGamepadBridge::Device>& sdlDevices,
                              const std::set<std::string>& hidden,
                              const std::map<int, reducer::UsbController>& controllers,
                              QList<models::ControllerSlot>& next,
                              std::vector<reducer::PresentSlot>& presentPads) {
    for (const auto& d : sdlDevices) {
        // Skip the SDL twin of an active USB-direct claim — it streams via raw-HID.
        if (hidden.count(d.id.toStdString()) != 0) { continue; }
        models::ControllerSlot s;
        s.id = d.id;
        s.vendorId = d.vendorId;
        s.productId = d.productId;
        s.hostBuiltIn = reducer::isHostBuiltInPad(d.vendorId, d.productId);
        if (s.hostBuiltIn) {
            s.builtInKind = reducer::isSteamDeckProductName(machine_.model.toStdString())
                                ? models::BuiltInPadKind::SteamDeck
                                : models::BuiltInPadKind::Handheld;
        }
        s.name = d.name;
        s.padIdentity = d.identity;
        s.capabilities.hasMotion = d.motionCapable;
        s.capabilities.hasLightbar = d.hasLightbar;
        s.capabilities.hasTouchpad = d.hasTouchpad;
        s.capabilities.hasRumble = d.hasRumble;
        // Only meaningful on the Direct path, and a Bluetooth pad has none.
        s.verifiedModel = !d.bluetooth && directLayoutKnown(d.vendorId, d.productId);
        s.capabilities.batteryLevel = d.batteryLevel;
        s.capabilities.batteryStatus = d.batteryStatus;
        // Only a raw joystick decodes through the remappable mapJoystick path;
        // synthetics below keep the false default.
        s.remappable = d.isRawJoystick;
        s.bluetooth = d.bluetooth;
        stampSlotPath(s, d.vendorId, d.productId, d.bluetooth, controllers);
        presentPads.push_back({d.id.toStdString(), d.vendorId, d.productId});
        next.append(s);
    }
}

// The model a tracked pad's attach pinned. A pad the manager no longer tracks answers from the
// compiled tables, the model an attach with no database pins.
controllerdb::PadModel AppModel::pinnedModelOf(const reducer::DirectPadKey& pad) const {
    const std::optional<controllerdb::PadModel> pinned =
        usbManager_ != nullptr ? usbManager_->modelFor(pad) : std::nullopt;
    return pinned.value_or(controllerdb::modelWithoutDatabase(pad.vendorId, pad.productId));
}

controllerdb::PadModel AppModel::pinnedModelOf(int vendorId, int productId) const {
    const std::optional<controllerdb::PadModel> pinned =
        usbManager_ != nullptr ? usbManager_->modelOf(vendorId, productId) : std::nullopt;
    return pinned.value_or(controllerdb::modelWithoutDatabase(vendorId, productId));
}

// Whether the Direct path knows a Standard pad's report layout: its pinned model's verdict where
// the raw-HID gateway tracks the pad, the vendor's fast lane where it does not.
bool AppModel::directLayoutKnown(int vendorId, int productId) const {
    return pinnedModelOf(vendorId, productId).autoClaims;
}

void AppModel::appendDirectSlots(const std::map<int, reducer::UsbController>& controllers,
                                 const DirectPads& pads, QList<models::ControllerSlot>& next,
                                 std::vector<reducer::PresentSlot>& presentPads) {
    // One slot per USB-direct pad: a claimed model's own, and each receiver slot
    // with its controller connected. Its id is the pad's slot id the read loop
    // publishes under, so binding it routes the decoded reports through the
    // existing hub machinery.
    for (const auto& pad : pads) {
        const auto cit =
            controllers.find(reducer::slotPathVpKey(pad.key.vendorId, pad.key.productId));
        if (cit == controllers.end()) { continue; }
        const reducer::UsbController& c = cit->second;
        models::ControllerSlot s;
        s.id = padSlotId(pad.key);
        s.name = QString::fromStdString(c.name);
        s.vendorId = c.vendorId;
        s.productId = c.productId;
        const controllerdb::PadModel model = pinnedModelOf(pad.key);
        const auto parser = model.parser;
        s.capabilities.hasMotion = input::usbparse::parserHasImu(parser);
        s.capabilities.hasLightbar = false;
        // The raw-HID decoder reads the DS4 / DualSense touch block directly, so
        // a claimed pad of that family keeps the touchpad its SDL twin had.
        s.capabilities.hasTouchpad = input::usbparse::parserHasTouchpad(parser);
        // The pad's motors, not the path's actuator: the wire fold drops rumble
        // for a Direct claim, but the capability table's input layer still says
        // the hardware exists so the refusal lands on the Link row.
        s.capabilities.hasRumble = input::usbparse::parserHasRumble(parser);
        s.verifiedModel = model.autoClaims;
        s.usbDirect = true;
        s.liveRates.directPollHz = usbPollRateHz_.value(s.id, 0);
        // The pad's own charge from its IN report; unknown until the first
        // report with the status byte lands. The wire carries the lower of
        // this and the host battery (heartbeatDirectBatteries).
        const auto battery = usbPadBattery_.value(s.id, reducer::kUnknownBatterySample);
        s.capabilities.batteryLevel = battery.level;
        s.capabilities.batteryStatus = battery.status;
        // A synthetic IS a USB-direct controller, so it is always
        // path-supported; the mapper reads phase/desired/failure off its
        // model's entry, keyed by vid/pid, which every pad of the model shares.
        stampSlotPath(s, c.vendorId, c.productId, /*bluetooth=*/false, controllers);
        presentPads.push_back({s.id.toStdString(), c.vendorId, c.productId});
        next.append(s);
    }
}

void AppModel::appendAwaitingClaimSlots(const std::map<int, reducer::UsbController>& controllers,
                                        const DirectPads& pads, QList<models::ControllerSlot>& next,
                                        std::vector<reducer::PresentSlot>& presentPads) {
    // A tracked model whose stand-alone identity is not a gamepad (the Steam
    // Controller emulates a keyboard and mouse) never gets an SDL row and has
    // no synthetic until a claim succeeds — without a card of its own there
    // would be nothing to pick Direct from. A model's own pad takes the card's
    // id (reducer::directSlotId); a receiver's pads take their slots' ids, so
    // its card carries no binding, and it stays while none of them is connected.
    for (const auto& [key, c] : controllers) {
        const controllerdb::PadModel model = pinnedModelOf(c.vendorId, c.productId);
        const bool receiver = model.isReceiver();
        const auto card =
            reducer::modelCardFor(c, listsPadOfModel(pads, c.vendorId, c.productId), receiver);
        if (!card.has_value()) { continue; }
        models::ControllerSlot s;
        s.id = QString::fromStdString(std::to_string(key));
        s.waitingForController = card->waitingForController;
        s.bindable = card->bindable;
        s.name = QString::fromStdString(c.name);
        s.vendorId = c.vendorId;
        s.productId = c.productId;
        const auto parser = model.parser;
        s.capabilities.hasMotion = input::usbparse::parserHasImu(parser);
        s.capabilities.hasTouchpad = input::usbparse::parserHasTouchpad(parser);
        s.capabilities.hasRumble = input::usbparse::parserHasRumble(parser);
        s.capabilities.hasLightbar = false;
        stampSlotPath(s, c.vendorId, c.productId, /*bluetooth=*/false, controllers);
        presentPads.push_back({s.id.toStdString(), c.vendorId, c.productId});
        next.append(s);
    }
}

void AppModel::crossReferenceBindings(QList<models::ControllerSlot>& next) {
    const auto bindings = hub_->bindings();
    for (auto& s : next) {
        // The mute control shows exactly where the descriptor claims a mic:
        // the same fold the hub's capability fn makes (route AND toggle), so
        // the card and the wire cannot disagree about whether a microphone
        // exists to mute. The muted flag is the LOCAL truth, host lamp writes
        // notwithstanding.
        s.micArmed = slotCarriesMicSource(s.id) && micEnabledStore_.isEnabled(s.id.toStdString());
        s.micMuted = micMuteStore_.isMuted(s.id.toStdString());
        const auto cid = bindings.value(s.id);
        if (!cid.isEmpty()) {
            s.boundConnectionId = cid;
            s.boundStatus = hub_->summary(cid);
            if (const auto* const conn = wifi_->get(cid)) {
                s.controllerResult = conn->controllerResult(s.id);
            }
            // Server-localized catalog text; left empty, and the suffix
            // omitted, when no catalog row matches.
            const int type = resolveControllerType(s.id);
            for (const auto& t : pickableTypesFor(s.id)) {
                if (t.type == type) {
                    s.emulateName = t.shortName;
                    break;
                }
            }
        }
        // Preserve the measured stream rates across the rebuild. directPollHz
        // was already set on the synthetic above, so keep it.
        const auto rit = liveRatesBySlot_.constFind(s.id);
        if (rit != liveRatesBySlot_.constEnd()) {
            const int keepPoll = s.liveRates.directPollHz;
            s.liveRates = rit.value();
            s.liveRates.directPollHz = keepPoll;
        }
    }
}

// One table for every hot thread, rebuilt from the slots on screen.
void AppModel::republishRouting() {
    QStringList slotIds;
    slotIds.reserve(state_.slotList.size());
    for (const auto& slot : state_.slotList) { slotIds.append(slot.id); }
    router_->republish(slotIds);
}

void AppModel::republishStreamingCount() {
    // The composer's distinct-until-changed plus the inhibitor's idempotent
    // acquire/release keep a noisy hub feed that doesn't move the count from
    // ever touching the OS power portal.
    const int nextStreaming = composer::streamingSlotCount(state_.slotList);
    // A session opening is activity: the pad the user is about to pick up has
    // not reported yet, so the idle window must not already be running down.
    if (nextStreaming > streamingSlotCount_.value()) {
        controllerActivity_.noteActivityAt(steadyNowMs());
    }
    streamingSlotCount_.set(nextStreaming);
}

// Long because it is the order: every pass below is named, and the sequence (slots, then the
// binding cross-reference, publish, converge, notify, presence) is the contract the comments pin.
void AppModel::rebuild() {
    ++rebuildCount_;
    QList<models::ControllerSlot> next;
    // Every slot this pass SHOWS, with the USB identity of the pad behind it. Published before the
    // binding cross-reference, because both the emulation-type seed and the binding-presence gate
    // ask it which pad is actually behind a slot id. Windows seeds no virtual-controller slot.
    std::vector<reducer::PresentSlot> presentPads;

    std::map<int, reducer::UsbController> controllers;
    DirectPads pads;
    if (usbManager_ != nullptr) {
        controllers = usbManager_->controllers();
        pads = usbManager_->directPads();
    }
    const auto sdlDevices = bridge_->devices();
    const std::set<std::string> hidden = hideSdlTwinsOfClaimedPads(pads, sdlDevices);

    appendSdlSlots(sdlDevices, hidden, controllers, next, presentPads);
    appendDirectSlots(controllers, pads, next, presentPads);
    appendAwaitingClaimSlots(controllers, pads, next, presentPads);

    // BEFORE the cross-reference below: resolveControllerType reads this to seed the type off the
    // pad's own USB identity.
    presentPads_ = std::move(presentPads);
    crossReferenceBindings(next);
    state_.slotList = std::move(next);

    syncInputRateDevices();
    reconcileInputRateTimer();

    // Topology rides REST with no per-add UDP ACK poll, so "busy" is a session in its Linking
    // handshake.
    state_.busy = false;
    for (auto* conn : wifi_->connections()) {
        if (conn->state() == net::SessionState::Linking) {
            state_.busy = true;
            break;
        }
    }

    republishRouting();
    republishStreamingCount();
    reconcileHighRateSession();
    republishTrayContext();
    republishTaskbar();

    // Mute is a live control over a present pad: a departed slot's entry is dropped so a replugged
    // pad (which reuses its model-keyed id) comes back live, the way the hardware itself does.
    std::set<std::string> presentIds;
    for (const auto& s : state_.slotList) { presentIds.insert(s.id.toStdString()); }
    micMuteStore_.retainOnly(presentIds);

    // Every input the audio eligibility rules read funnels through this function (bindings,
    // session states, toggles via re-bind, the probe verdict via poolChanged, mute via
    // setSlotMicMuted), so the engines converge here and nowhere else.
    reconcileAudioEngines();

    diagnosticsRecorder_.observeSlots(state_.slotList);
    refreshAttachedIdentities();
    emit stateChanged();

    // Rides the same rebuild the Live transition triggered; the reducer's edge guard makes the
    // steady state free.
    prewarmCatalogs();

    // Last, because it can bind/unbind and therefore re-enter this function.
    applyBindingPresence();
}

std::optional<std::pair<int, int>> AppModel::boundPadIdentity(const QString& slotId) const {
    const std::string id = slotId.toStdString();
    // A slot on screen answers for itself.
    if (const auto shown = reducer::padIdentityFor(id, presentPads_)) { return shown; }
    // A framework twin hidden by an active claim is absent from the slot list
    // but still enumerated by SDL: a pad that MOVED, not one that left.
    for (const auto& d : bridge_->devices()) {
        if (d.id != slotId) { continue; }
        const std::optional<std::pair<int, int>> identity = std::make_pair(d.vendorId, d.productId);
        return reducer::isPadIdentity(identity) ? identity : std::nullopt;
    }
    // A synthetic slot id packs its own (vid, pid), so a just-released claim
    // still names the pad it belonged to. Whether that pad is still here is the
    // gate's question, not this one's. A receiver slot's names none, so its
    // binding leaves with its controller (reducer::departedPadIdentity).
    const std::optional<reducer::DirectPadKey> pad = reducer::parseDirectSlotId(id);
    if (!pad.has_value()) { return std::nullopt; }
    const std::optional<std::pair<int, int>> packed = reducer::departedPadIdentity(*pad);
    if (reducer::isPadIdentity(packed)) { return packed; }
    return std::nullopt;
}

AppModel::SlotHardware AppModel::slotHardware(const QString& slotId) const {
    return router_->slotHardware(slotId);
}

reducer::SlotFeedbackInputs AppModel::feedbackInputs(const QString& slotId) const {
    return router_->feedbackInputs(slotId);
}

bool AppModel::slotCarriesMicSource(const QString& slotId) const {
    return reducer::slotCarriesMicCapture(feedbackInputs(slotId));
}

bool AppModel::slotCarriesSpeakerSink(const QString& slotId) const {
    return reducer::slotCarriesSpeakerPlayout(feedbackInputs(slotId));
}

bool AppModel::slotCarriesHapticSink(const QString& slotId) const {
    return reducer::slotCarriesHapticPlayout(feedbackInputs(slotId));
}

std::uint8_t AppModel::declaredTouchpadMode(const QString& slotId) const {
    if (!featureSettings_->touchpadForwardingEnabled()) { return proto::kTouchpadModeOff; }
    const QString connId = hub_->bindings().value(slotId);
    const auto catalog = connId.isEmpty() ? std::nullopt : catalogRepo_.cached(connId);
    const input::usbparse::SteamTrackpads steam = steamTrackpadsFor(slotId);
    if (steam != input::usbparse::SteamTrackpads::None) {
        return reducer::declaredSteamTouchpadMode(trackpadPickStore_.pickFor(slotId.toStdString()),
                                                  steam, resolveControllerType(slotId), catalog);
    }
    const auto stored =
        connId.isEmpty() ? std::nullopt : touchpadModeStore_.modeFor(connId.toStdString());
    return reducer::declaredTouchpadMode(stored, slotHardware(slotId).hasTouchpad,
                                         resolveControllerType(slotId), catalog);
}

input::usbparse::SteamTrackpads AppModel::steamTrackpadsFor(const QString& slotId) const {
    return slotHardware(slotId).steamTrackpads;
}

input::usbparse::TrackpadPick AppModel::trackpadPickFor(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    const auto catalog = connId.isEmpty() ? std::nullopt : catalogRepo_.cached(connId);
    return reducer::boundTrackpadPick(trackpadPickStore_.pickFor(slotId.toStdString()),
                                      steamTrackpadsFor(slotId), resolveControllerType(slotId),
                                      catalog);
}

void AppModel::setSlotTrackpadPick(const QString& slotId, const std::string& pick) {
    if (slotId.isEmpty()) { return; }
    trackpadPickStore_.setPick(slotId.toStdString(), pick);
    republishSlotCaps(slotId);
}

void AppModel::syncTrackpadPicks() {
    if (usbManager_ == nullptr) { return; }
    for (const auto& directPad : usbManager_->directPads()) {
        const QString slotId = padSlotId(directPad.key);
        if (steamTrackpadsFor(slotId) == input::usbparse::SteamTrackpads::None) { continue; }
        usbManager_->setTrackpadPick(directPad.key, trackpadPickFor(slotId));
    }
}

bool AppModel::benchOffers(const QString& slotId, reducer::BenchItem item) const {
    return reducer::benchOffers(feedbackInputs(slotId), item);
}

reducer::HostAudioVerdict AppModel::hostControllerAudioFor(const QString& hostId) const {
    const auto* conn = wifi_->get(hostId);
    if (conn == nullptr) { return {}; } // conservative: no probe, no audio
    return {conn->hostMicAvailable(), conn->hostSpeakerAvailable(),
            conn->hostHapticAudioAvailable()};
}

void AppModel::deliverRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                             std::uint16_t durationMs) {
    router_->deliverRumble(slotId, strong, weak, durationMs);
}

void AppModel::actuateRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                             std::uint16_t durationMs) {
    router_->actuateRumble(slotId, strong, weak, durationMs);
}

void AppModel::actuateLightbar(const QString& slotId, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b) {
    router_->actuateLightbar(slotId, r, g, b);
}

void AppModel::actuateTriggerEffects(
    const QString& slotId, const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
    router_->actuateTriggerEffects(slotId, left, right);
}

void AppModel::actuatePlayerLeds(const QString& slotId, std::uint8_t ledMask) {
    router_->actuatePlayerLeds(slotId, ledMask);
}

void AppModel::actuateMicLed(const QString& slotId, std::uint8_t state) {
    router_->actuateMicLed(slotId, state);
}

audio::PadAudioRoute AppModel::audioRouteForSlot(const QString& slotId) const {
    return router_->audioRouteForSlot(slotId);
}

void AppModel::resolveAudioRoutes() {
    if (usbManager_ == nullptr) { return; }
    std::vector<audio::AudioPadCandidate> pads;
    for (const auto& [key, c] : usbManager_->controllers()) {
        // Every USB pad the raw-HID gateway enumerated, whichever path owns
        // its HID interface: the record carries the pad's own iProduct string
        // read off the device, and the audio function it is matched against
        // belongs to the OS on both paths. Bluetooth pads never get a record
        // (the gateway skips them), so nothing here can name a BT pad.
        if (!c.usbPresent) { continue; }
        const auto parser = pinnedModelOf(c.vendorId, c.productId).parser;
        pads.push_back(audio::AudioPadCandidate{c.vendorId, c.productId, c.name,
                                                input::usbparse::parserHasUsbAudio(parser),
                                                input::usbparse::parserHasHapticLanes(parser)});
    }
    if (pads.empty()) {
        lastAudioPadCandidates_.clear();
        audioEndpointsDirty_ = false;
        if (!router_->setPadAudioRoutes({})) { return; }
        const auto bindings = hub_->bindings();
        for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
            republishSlotCaps(it.key());
        }
        rebuild();
        return;
    }
    if (!audioEndpointsDirty_ && pads == lastAudioPadCandidates_) { return; }
    lastAudioPadCandidates_ = pads;
    audioEndpointsDirty_ = false;

    // The channel query is per matched endpoint, not per device: asking the
    // audio stack about every sound card only runs when USB pads or audio
    // endpoints actually changed.
    auto routes = audio::resolvePadAudioRoutes(
        pads, audioGateway_.captureDeviceNames(), audioGateway_.playbackDeviceNames(),
        [this](const std::string& name) { return audioGateway_.playbackDeviceChannels(name); });
    if (!router_->setPadAudioRoutes(std::move(routes))) { return; }
    // The caps fold reads the routes, so every bound slot's descriptor has to
    // re-fold and re-PUT — this is the "an endpoint appeared/vanished
    // re-declares the slot" edge, and re-binding is the machinery that
    // already exists for it (attachSlot detects the change and converges via
    // the per-controller PUT; an unchanged fold is a no-op there).
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) { republishSlotCaps(it.key()); }
    rebuild();
}

void AppModel::republishSlotCaps(const QString& slotId) {
    const auto bound = hub_->boundConnection(slotId);
    if (!bound.has_value()) { return; }
    hub_->bind(slotId, bound->id);
}

void AppModel::republishSlotCapsLater(const audio::RefusedSlots& slotIds) {
    for (const auto& slotId : slotIds) {
        const QString id = QString::fromStdString(slotId);
        QMetaObject::invokeMethod(
            this, [this, id] { republishSlotCaps(id); }, Qt::QueuedConnection);
    }
}

net::WifiConnection* AppModel::boundWifiConnection(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return nullptr; }
    return wifi_->get(connId);
}

void AppModel::setSlotMicMuted(const QString& slotId, bool muted) {
    if (slotId.isEmpty()) { return; }
    micMuteStore_.setMuted(slotId.toStdString(), muted);
    const auto pad = reducer::parseDirectSlotId(slotId.toStdString());
    if (pad.has_value() && usbManager_ != nullptr) {
        // Keep the wire latch in step so kXusbMicMute holds the same state the
        // app shows; a no-op when the pad's own button was the writer.
        usbManager_->setPadMicMuted(*pad, muted);
    }
    // The lamp answers immediately and locally — a mute that waits on a host
    // round-trip feels dead. A host MSG_MIC_LED landing later repaints it
    // (last writer wins on the PAD; the UI keeps showing the local truth).
    actuateMicLed(slotId, muted ? proto::kMicLedStateOn : proto::kMicLedStateOff);
    // Restamps the slot card and re-runs the engine reconcile: muted closes
    // the capture device, unmuted reopens it.
    rebuild();
}

void AppModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty()) { return; }
    setSlotMicMuted(slotId, !micMuteStore_.isMuted(slotId.toStdString()));
}

void AppModel::toggleAllMics() {
    // The order is decided against the fold as it stands before the first
    // write: setSlotMicMuted rebuilds, and the rebuild moves the fold.
    const auto order = reducer::micToggleAllFor(armedMicSlotIds_, capturingMicSlots_);
    if (!order.has_value()) { return; }
    for (const auto& slotId : order->slotIds) {
        setSlotMicMuted(QString::fromStdString(slotId), order->muted);
    }
}

void AppModel::onPadMicMuteChanged(const reducer::DirectPadKey& pad, bool muted) {
    // The latch already moved (the decoder owns it); this mirrors the store,
    // drives the lamp and reconciles the engines through the same single door
    // the UI click uses.
    setSlotMicMuted(padSlotId(pad), muted);
}

// Faltering counts as streaming: it is a session riding out missed acks, and tearing audio down
// two seconds before the input stream would flap on every blip.
static bool audioIsStreaming(const net::SessionState state) {
    return state == net::SessionState::Live || state == net::SessionState::Faltering;
}

// The width a voice opens the route's endpoint at: the endpoint's own when the stack reported
// one, so a 4-channel pad gets its stereo on the speaker pair and not spread across the
// actuators; the wire's stereo otherwise. The refusal ledger is keyed on the same figure.
static int playbackWidthOf(const audio::PadAudioRoute& route) {
    return route.playbackChannels > 0 ? route.playbackChannels : proto::kAudioSpeakerChannels;
}

audio::AudioSlotFacts AppModel::micFactsFor(const QString& slotId,
                                            const net::WifiConnection& conn) const {
    const std::string id = slotId.toStdString();
    audio::AudioSlotFacts mic;
    mic.streaming = audioIsStreaming(conn.state());
    mic.toggleOn = micEnabledStore_.isEnabled(id);
    mic.routeMatched = slotCarriesMicSource(slotId);
    mic.hostCarries = conn.hostMicAvailable();
    mic.muted = micMuteStore_.isMuted(id);
    return mic;
}

// The haptic lanes share the speaker's toggle (one endpoint, one switch) but have their own route
// fact and their own host verdict: a host with the speaker off and haptics on still streams them.
audio::AudioSlotFacts AppModel::speakerFactsFor(const QString& slotId,
                                                const net::WifiConnection& conn) const {
    audio::AudioSlotFacts speaker;
    speaker.streaming = audioIsStreaming(conn.state());
    speaker.toggleOn = speakerEnabledStore_.isEnabled(slotId.toStdString());
    speaker.routeMatched = slotCarriesSpeakerSink(slotId);
    speaker.hostCarries = conn.hostSpeakerAvailable();
    return speaker;
}

audio::AudioSlotFacts AppModel::hapticFactsFor(const QString& slotId,
                                               const net::WifiConnection& conn) const {
    audio::AudioSlotFacts haptic;
    haptic.streaming = audioIsStreaming(conn.state());
    haptic.toggleOn = speakerEnabledStore_.isEnabled(slotId.toStdString());
    haptic.routeMatched = slotCarriesHapticSink(slotId);
    haptic.hostCarries = conn.hostHapticAudioAvailable();
    return haptic;
}

// The hub folds these at bind, with the binding already published, so the bound connection is
// the one the slot is being attached to. An unbound slot promises nothing.
bool AppModel::micCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused = micEngine_.captureRefused(slotId.toStdString(), route.captureDeviceName);
    return audio::audioCapAdvertised(audio::audioCapFactsOf(micFactsFor(slotId, *conn), refused));
}

bool AppModel::speakerCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused =
        speakerEngine_.playbackRefused(slotId.toStdString(), source::audio::PlayoutLane::Speaker,
                                       route.playbackDeviceName, playbackWidthOf(route));
    return audio::audioCapAdvertised(
        audio::audioCapFactsOf(speakerFactsFor(slotId, *conn), refused));
}

bool AppModel::hapticAudioCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused =
        speakerEngine_.playbackRefused(slotId.toStdString(), source::audio::PlayoutLane::Haptic,
                                       route.playbackDeviceName, playbackWidthOf(route));
    return audio::audioCapAdvertised(
        audio::audioCapFactsOf(hapticFactsFor(slotId, *conn), refused));
}

void AppModel::collectMicForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                                 const audio::PadAudioRoute& route, AudioReconcile& out) const {
    const std::string slotId = s.id.toStdString();
    const audio::AudioSlotFacts mic = micFactsFor(s.id, conn);

    // The app-wide indicator folds the same facts with mute set aside: a muted slot still has a
    // microphone the user must be able to find.
    audio::AudioSlotFacts armed = mic;
    armed.muted = false;
    const bool isCapturing = audio::micCaptureEligible(mic);
    if (audio::micCaptureEligible(armed)) {
        out.armedMicSlotIds.push_back(slotId);
        if (isCapturing) { ++out.capturingMicSlots; }
    }
    if (!isCapturing) { return; }

    source::audio::MicCaptureTarget target;
    target.slotId = slotId;
    target.captureDeviceName = route.captureDeviceName;
    auto sender = router_->micSenderForSlot(s.id);
    if (!sender) { return; }
    target.send = std::move(sender);
    out.micTargets.push_back(std::move(target));
}

// Null when the slot is unbound, and null when it is bound but the host has not yet answered with
// the controller index every audio frame is addressed by.
std::optional<source::audio::SpeakerVoiceTarget>
AppModel::speakerVoiceFor(const models::ControllerSlot& s, net::WifiConnection& conn,
                          const audio::PadAudioRoute& route,
                          source::audio::PlayoutLane lane) const {
    if (!s.boundConnectionId.has_value()) { return std::nullopt; }
    const auto descriptor = conn.descriptorFor(s.id);
    if (!descriptor.has_value()) { return std::nullopt; }
    source::audio::SpeakerVoiceTarget voice;
    voice.connectionId = s.boundConnectionId->toStdString();
    voice.controllerIndex = descriptor->ctrlIdx;
    voice.slotId = s.id.toStdString();
    voice.playbackDeviceName = route.playbackDeviceName;
    voice.lane = lane;
    voice.deviceChannels = playbackWidthOf(route);
    return voice;
}

void AppModel::collectSpeakerForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                                     const audio::PadAudioRoute& route, AudioReconcile& out) const {
    if (audio::speakerPlayoutEligible(speakerFactsFor(s.id, conn))) {
        if (auto voice = speakerVoiceFor(s, conn, route, source::audio::PlayoutLane::Speaker)) {
            out.speakerVoices.push_back(std::move(*voice));
        }
    }
    if (audio::speakerPlayoutEligible(hapticFactsFor(s.id, conn))) {
        if (auto voice = speakerVoiceFor(s, conn, route, source::audio::PlayoutLane::Haptic)) {
            out.speakerVoices.push_back(std::move(*voice));
        }
    }
}

// A departed device's voices and captures close first, so a replug that lands between two route
// resolves never keeps a dead handle; then the routes re-resolve and the engines re-converge,
// whether or not the routes read the same by name. The device's refusals leave with it, and the
// slots that lost one re-fold AFTER the reconcile, so a device that came back and refused again is
// on record before its descriptor is read: one PUT with the right answer, not one on and one off.
void AppModel::onAudioDevicesChanged() {
    audioEndpointsDirty_ = true;
    const bool anyUsbPads = usbManager_ != nullptr && !usbManager_->controllers().empty();
    if (!anyUsbPads && lastAudioPadCandidates_.empty()) { return; }
    const audio::RefusedSlots lapsedPlayout =
        speakerEngine_.closeOnDevicesAbsent(audioGateway_.playbackDeviceNames());
    const audio::RefusedSlots lapsedCapture =
        micEngine_.closeOnDevicesAbsent(audioGateway_.captureDeviceNames());
    resolveAudioRoutes();
    reconcileAudioEngines();
    for (const auto& slotId : lapsedPlayout) { republishSlotCaps(QString::fromStdString(slotId)); }
    for (const auto& slotId : lapsedCapture) { republishSlotCaps(QString::fromStdString(slotId)); }
}

// Any bound USB pad, Direct or Standard: the engines talk to the pad's audio endpoints, which the
// OS presents whichever path owns HID. A Bluetooth pad has no route to find, so it is skipped
// before the lookup rather than after.
net::WifiConnection* AppModel::audioConnectionFor(const models::ControllerSlot& s) const {
    if (s.bluetooth || !s.boundConnectionId.has_value()) { return nullptr; }
    return wifi_->get(*s.boundConnectionId);
}

void AppModel::reconcileAudioEngines() {
    AudioReconcile out;
    for (const auto& s : state_.slotList) {
        auto* conn = audioConnectionFor(s);
        if (conn == nullptr) { continue; }
        const auto route = audioRouteForSlot(s.id);
        collectMicForSlot(s, *conn, route, out);
        collectSpeakerForSlot(s, *conn, route, out);
    }

    // A refusal that appeared or lapsed moves the slot's caps, and the descriptor follows: the
    // host turns the haptics into rumble, or stops streaming into a voice that is not there.
    republishSlotCapsLater(micEngine_.reconcile(out.micTargets));
    republishSlotCapsLater(speakerEngine_.reconcile(out.speakerVoices));

    armedMicSlotIds_ = std::move(out.armedMicSlotIds);
    capturingMicSlots_ = out.capturingMicSlots;
    micIndicator_ =
        reducer::micIndicatorFor(static_cast<int>(armedMicSlotIds_.size()), capturingMicSlots_);
    republishTrayContext();
}

// Stays long because its steps are one guarded sequence: the notices are read before the detach
// that would erase them, the re-entrancy guard spans the whole, and the toasts wait for it to
// clear. A function per step would hand the guard and the notices back and forth.
void AppModel::applyBindingPresence() {
    if (bindingPresenceInFlight_) { return; }
    const auto bindings = hub_->bindings();
    std::vector<reducer::BoundSlot> rows;
    rows.reserve(static_cast<std::size_t>(bindings.size()));
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        reducer::BoundSlot row;
        row.slotId = it.key().toStdString();
        row.connId = it.value().toStdString();
        row.identity = boundPadIdentity(it.key());
        rows.push_back(std::move(row));
    }
    const auto actions = reducer::resolveBindingPresence(presentPads_, rows);
    if (actions.empty()) { return; }

    bindingPresenceInFlight_ = true;
    // Composed BEFORE the detach: unbind() re-derives the hub's summaries, so
    // the satellite's label must be read while the binding still exists. A
    // migration is silent on purpose — the pad never left, only its slot id
    // changed, and announcing that trains the user to ignore the channel.
    QStringList notices;
    for (const auto& action : actions) {
        if (action.kind == reducer::BindingPresenceKind::Unbind) {
            const auto summary = hub_->summary(QString::fromStdString(action.connId));
            notices.append(summary ? summary->label : QString());
        }
        // unbind() DELETEs the controller on a live session, so the phantom
        // leaves the satellite now rather than at the next reaper timeout.
        hub_->unbind(QString::fromStdString(action.slotId));
        if (action.kind == reducer::BindingPresenceKind::Migrate) {
            // Before the bind, which reads the motion and audio switches into the descriptor.
            source::carrySlotSwitches(slotSwitches_, action.slotId, action.toSlotId);
            hub_->bind(QString::fromStdString(action.toSlotId),
                       QString::fromStdString(action.connId));
        }
    }
    bindingPresenceInFlight_ = false;

    // Only now, with the guard clear and the state settled: a toast is UI, and
    // whatever it reaches must be free to call back into this model.
    for (const auto& label : notices) {
        emit noticeRaised(models::UserNotice{models::UserNoticeKind::ControllerDisconnectedUnbound,
                                             label.toStdString()});
    }
}

void AppModel::syncInputRateDevices() {
    if (!inputRateStore_) { return; }
    QSet<QString> present;
    for (const auto& s : state_.slotList) {
        present.insert(s.id);
        inputRateStore_->addDevice(s.id.toStdString()); // idempotent
    }
    // Drop departed slots so a later re-attach re-baselines from 0 instead of
    // inheriting a stale anchor.
    for (auto it = liveRatesBySlot_.begin(); it != liveRatesBySlot_.end();) {
        if (present.contains(it.key())) {
            ++it;
        } else {
            inputRateStore_->removeDevice(it.key().toStdString());
            it = liveRatesBySlot_.erase(it);
        }
    }
}

void AppModel::onInputRatesChanged(const source::SlotInputRatesMap& rates) {
    // Cached so a later slot-list rebuild keeps the numbers. directPollHz is
    // owned by the USB poll path, not the store, so it is preserved here.
    bool changed = false;
    for (const auto& [slotId, r] : rates) {
        const QString id = QString::fromStdString(slotId);
        models::SlotLiveRates next = liveRatesBySlot_.value(id);
        next.gamepadHz = r.gamepadHz;
        next.gamepadPeakHz = r.gamepadPeakHz;
        next.motionHz = r.motionHz;
        next.motionPeakHz = r.motionPeakHz;
        if (liveRatesBySlot_.value(id) != next) {
            liveRatesBySlot_.insert(id, next);
            changed = true;
        }
    }
    if (!changed) { return; }
    // Patched in place rather than through rebuild(): a pure rate change needs
    // no routing or twin-dedup recompute.
    bool visibleChange = false;
    for (auto& s : state_.slotList) {
        const auto rit = liveRatesBySlot_.constFind(s.id);
        if (rit == liveRatesBySlot_.constEnd()) { continue; }
        models::SlotLiveRates merged = rit.value();
        merged.directPollHz = s.liveRates.directPollHz;
        if (s.liveRates != merged) {
            s.liveRates = merged;
            visibleChange = true;
        }
    }
    if (visibleChange) { emit slotRatesChanged(); }
}

int AppModel::resolveControllerType(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return proto::kControllerTypeXbox; }
    return currentTypeForConnection(connId, slotId);
}

int AppModel::currentTypeFor(const QString& slotId) const { return resolveControllerType(slotId); }

int AppModel::currentTypeForConnection(const QString& connId, const QString& slotId) const {
    if (connId.isEmpty()) { return proto::kControllerTypeXbox; }
    const auto userOverride = typeStore_.typeFor(connId.toStdString(), slotId.toStdString());
    std::optional<models::CatalogDto> cached;
    if (auto* conn = wifi_->get(connId)) { cached = catalogRepo_.cached(conn->server().id()); }
    // The PAD'S OWN USB identity has to reach the seed, or the ladder skips the
    // catalog's `emulates` hints and every pad falls through to the first
    // offered type — which is how a Switch Pro ends up declared as a virtual
    // DualShock 4. SDL exposes no type slug through the bridge, so only the usb
    // half of the hint is matched; an unresolvable pad passes an empty key.
    const auto identity = boundPadIdentity(slotId);
    const QString vidPid =
        identity ? QString::fromStdString(reducer::vidPidKey(identity->first, identity->second))
                 : QString();
    return reducer::seedControllerType(userOverride, cached, /*sdlTypeSlug=*/QString(), vidPid);
}

QList<composer::PickableType> AppModel::pickableTypesFor(const QString& slotId) const {
    return pickableTypesForConnection(hub_->bindings().value(slotId));
}

QList<composer::PickableType> AppModel::pickableTypesForConnection(const QString& connId) const {
    if (connId.isEmpty()) { return {}; }
    if (auto* conn = wifi_->get(connId)) {
        if (auto cached = catalogRepo_.cached(conn->server().id())) {
            return composer::offerableTypes(*cached);
        }
    }
    // Fall back to the last fetched catalog, so a freshly-bound slot still
    // offers the known types.
    return catalogComposer_.state().value();
}

void AppModel::setSlotControllerType(const QString& slotId, int type) {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return; } // unbound: nothing to emulate
    typeStore_.setType(connId.toStdString(), slotId.toStdString(), type);
    // Re-attach so the new descriptor is PUT: bind() re-reads
    // resolveControllerType, which now returns the override.
    hub_->bind(slotId, connId);
    // A Steam slot's pad pick needs the type's surface, so the pick in force can move.
    syncTrackpadPicks();
}

// The repository is keyed on the stable satellite id, which IS the connection
// id the binding surfaces carry, so these need no wifi_ lookup.

bool AppModel::hasCatalogFor(const QString& hostId) const {
    return hostId.isEmpty() ? false : catalogRepo_.cached(hostId).has_value();
}

std::optional<models::CatalogTypeDto> AppModel::catalogTypeFor(const QString& hostId,
                                                               int type) const {
    if (hostId.isEmpty()) { return std::nullopt; }
    const auto cached = catalogRepo_.cached(hostId);
    if (!cached.has_value()) { return std::nullopt; }
    for (const auto& t : cached->controllerTypes) {
        if (t.id == type) { return t; }
    }
    return std::nullopt;
}

QHash<QString, models::CatalogHostFeatureDto>
AppModel::catalogHostFeatures(const QString& hostId) const {
    if (hostId.isEmpty()) { return {}; }
    const auto cached = catalogRepo_.cached(hostId);
    if (!cached.has_value()) { return {}; }
    return cached->hostFeatures;
}

void AppModel::refreshCatalogForSlot(const QString& slotId) {
    refreshCatalogForConnection(hub_->bindings().value(slotId));
}

void AppModel::refreshCatalogForConnection(const QString& connId) {
    if (connId.isEmpty()) { return; }
    auto* conn = wifi_->get(connId);
    if (conn == nullptr) { return; }
    const auto server = conn->server();
    const QString satId = server.id();
    // The satellite falls back to en if it can't serve this chain.
    const QString acceptLanguage = QLocale().bcp47Name();
    // Loading keeps any prior catalog as stale, so the picker shows a spinner
    // over the last-known types rather than an empty list.
    catalogState_ = core::toLoading(catalogState_);
    emit catalogStateChanged();
    catalogRepo_.catalogFor(server, satId, acceptLanguage,
                            [this](const source::CatalogState& state) {
                                catalogState_ = state;
                                // Feed the composer on fresh, 304-revalidated
                                // AND stale-served-on-error data; its
                                // distinct-until-changed suppresses no-ops.
                                if (state.hasData()) {
                                    catalogSnapshot_.set(composer::CatalogSnapshot{*state.data});
                                }
                                emit catalogStateChanged();
                            });
}

void AppModel::prewarmCatalogs() {
    std::vector<reducer::CatalogLink> links;
    const auto conns = wifi_->connections();
    links.reserve(static_cast<std::size_t>(conns.size()));
    for (auto* conn : conns) {
        links.emplace_back(conn->server().id().toStdString(),
                           conn->state() == net::SessionState::Live);
    }
    const auto targets = reducer::catalogPrewarmTargets(links, prewarmedCatalogs_);
    if (targets.empty()) { return; }
    const QString acceptLanguage = QLocale().bcp47Name();
    for (const auto& satIdStd : targets) {
        const QString satId = QString::fromStdString(satIdStd);
        auto* conn = wifi_->get(satId);
        if (conn == nullptr) { continue; }
        // Unlike refreshCatalogForConnection this never touches catalogState_:
        // a background warm must not flip the picker into Loading. The snapshot
        // still updates so an already-open picker sees fresh types.
        catalogRepo_.catalogFor(
            conn->server(), satId, acceptLanguage, [this](const source::CatalogState& state) {
                if (state.hasData()) {
                    catalogSnapshot_.set(composer::CatalogSnapshot{*state.data});
                }
            });
    }
}

// A pad is matched once, when its slot appears: a database that lands later applies at its next
// attach. Only the Direct path observes the hardware, so only a Direct slot is checked.
// A database that lands is a new snapshot for the next attach; a pad already attached keeps the
// model it was pinned to. Only a new active catalog is installed, not every status change.
void AppModel::refreshPadModels() {
    if (controllerDbStore_ == nullptr) { return; }
    const controllerdb::CatalogPtr active = controllerDbStore_->active();
    const bool sameDatabase = padModelsActive_ != nullptr && active == padModelsActive_;
    if (sameDatabase) { return; }
    padModelsActive_ = active;
    padModels_.install(active, controllerDbStore_->fallbackFor(active));
}

// A Direct slot is matched once its hub has answered, which is what names its endpoints; until
// then the slot waits a rebuild or two, never the HID lengths' guess.
void AppModel::refreshAttachedIdentities() {
    const controllerdb::CatalogPtr catalog =
        controllerDbStore_ != nullptr ? controllerDbStore_->active() : nullptr;
    if (catalog == nullptr) {
        attachedIdentities_.clear();
        return;
    }
    std::vector<controllerdb::PadAttach> present;
    for (const auto& slot : state_.slotList) {
        const bool identified = slot.vendorId != 0 || slot.productId != 0;
        if (!identified) { continue; }
        controllerdb::PadAttach pad;
        pad.slotId = slot.id.toStdString();
        pad.id = controllerdb::DeviceId{static_cast<std::uint16_t>(slot.vendorId),
                                        static_cast<std::uint16_t>(slot.productId)};
        pad.bluetooth = slot.bluetooth;
        if (slot.usbDirect) {
            const std::optional<source::usb::UsbDeviceInfo> device = directDeviceFor(slot.id);
            const bool hubPending = device.has_value() && !device->hardwareRead;
            if (hubPending) { continue; }
            if (device.has_value()) { pad.observed = device->observedEndpoints(); }
        }
        present.push_back(std::move(pad));
    }
    attachedIdentities_ = controllerdb::reconcileAttached(attachedIdentities_, present, *catalog);
}

std::optional<controllerdb::AttachedIdentity>
AppModel::attachedIdentity(const QString& slotId) const {
    const auto it = attachedIdentities_.find(slotId.toStdString());
    if (it == attachedIdentities_.end()) { return std::nullopt; }
    return it->second;
}

std::optional<source::usb::UsbDeviceInfo> AppModel::directDeviceFor(const QString& slotId) const {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return std::nullopt; }
    return usbManager_->claimedDevice(*pad);
}

bool AppModel::armDirectCapture(const QString& slotId) {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return false; }
    return usbManager_->armCapture(*pad);
}

std::vector<diagnostics::CapturedReport>
AppModel::directCapturedReports(const QString& slotId) const {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return {}; }
    return usbManager_->capturedReports(*pad);
}

std::optional<diagnostics::WriteVerdict> AppModel::lastDirectWrite(const QString& slotId) const {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return std::nullopt; }
    return usbManager_->lastWrite(*pad);
}

void AppModel::forgetPerPcState(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    const std::string key = pcId.toStdString();
    touchpadModeStore_.clearMode(key);
    typeStore_.clearConnection(key);
    if (powerBridge_ != nullptr) { powerBridge_->forgetPc(pcId); }
}

void AppModel::migratePerPcState(const QString& oldPcId, const QString& newPcId) {
    if (oldPcId.isEmpty() || newPcId.isEmpty() || oldPcId == newPcId) { return; }
    const std::string oldKey = oldPcId.toStdString();
    const std::string newKey = newPcId.toStdString();
    if (const auto mode = touchpadModeStore_.modeFor(oldKey); mode.has_value()) {
        if (!touchpadModeStore_.modeFor(newKey).has_value()) {
            touchpadModeStore_.setMode(newKey, *mode);
        }
        touchpadModeStore_.clearMode(oldKey);
    }
    typeStore_.clearConnection(oldKey);
    if (powerBridge_ != nullptr) { powerBridge_->forgetPc(oldPcId); }
}

} // namespace dish
