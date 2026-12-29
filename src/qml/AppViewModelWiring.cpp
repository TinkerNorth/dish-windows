// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModelWiring.h"

#include "Input/GamepadNavBridge.h"
#include "Network/ConnectionHub.h"
#include "Network/MoonlightSession.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "UI/AdaptiveLayout.h"
#include "app/AppModel.h"
#include "app/FeatureSettings.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/net/DishDeepLink.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/screen/PlayLayout.h"
#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/store/ControllerTypeStore.h"
#include "source/store/TouchpadModeStore.h"
#include "source/store/UiPreferenceStore.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QPoint>
#include <QRect>
#include <QScreen>

#include <cmath>
#include <utility>
#include <vector>

namespace dish::qml {

namespace {

const models::ControllerSlot* findSlotById(const dish::AppModel* model, const QString& slotId) {
    if (model == nullptr) { return nullptr; }
    for (const auto& s : model->state().slotList) {
        if (s.id == slotId) { return &s; }
    }
    return nullptr;
}

CapabilityHardwareFlags readHardwareFlags(const dish::AppModel* model, const QString& slotId) {
    CapabilityHardwareFlags out{};
    if (model == nullptr) { return out; }
    const auto hw = model->slotHardware(slotId);
    out.hasTriggerRumble = hw.hasTriggerRumble;
    out.hasTriggerEffects = hw.hasTriggerEffects;
    out.hasPlayerLeds = hw.hasPlayerLeds;
    out.hasExtendedButtons = hw.hasExtendedButtons;
    out.hasMicLed = hw.hasMicLed;
    out.sdlEffects = hw.sdlEffects;
    out.hasMic = model->slotCarriesMicSource(slotId);
    out.hasSpeaker = model->slotCarriesSpeakerSink(slotId);
    out.hasHapticAudio = model->slotCarriesHapticSink(slotId);
    return out;
}

} // namespace

ConnectionTallySummary computeConnectionTally(const QList<models::ConnectionSummary>& conns) {
    ConnectionTallySummary tally;
    for (const auto& c : conns) {
        if (c.live != models::LinkState::Connected) { continue; }
        ++tally.live;
        if (tally.firstLabel.isEmpty()) { tally.firstLabel = c.label; }
    }
    tally.total = static_cast<int>(conns.size());
    return tally;
}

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

QVariantMap computeRestoredWindowGeometry(const source::UiPreferenceStore& uiPrefs) {
    const source::WindowGeometry saved = uiPrefs.windowGeometry();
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
    return {
        {QStringLiteral("hasSaved"), saved.valid},
        {QStringLiteral("x"), clamped.x},
        {QStringLiteral("y"), clamped.y},
        {QStringLiteral("width"), clamped.width},
        {QStringLiteral("height"), clamped.height},
        {QStringLiteral("maximized"), saved.valid && saved.maximized},
    };
}

QVariantMap computeRestoredPlayWindowGeometry(const source::UiPreferenceStore& uiPrefs, int hostX,
                                              int hostY, int hostW, int hostH) {
    const source::WindowGeometry saved = uiPrefs.playWindowGeometry();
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
    return {
        {QStringLiteral("hasSaved"), saved.valid},  {QStringLiteral("x"), clamped.x},
        {QStringLiteral("y"), clamped.y},           {QStringLiteral("width"), clamped.width},
        {QStringLiteral("height"), clamped.height},
    };
}

reducer::HandheldDetectionInputs collectHandheldInputs(const dish::AppModel& model,
                                                       const source::UiPreferenceStore& uiPrefs,
                                                       dish::input::GamepadNavBridge& gamepadNav,
                                                       bool forceHandheld) {
    reducer::HandheldDetectionInputs in{};
    in.userPreference = reducer::parseLayoutPreference(uiPrefs.layoutPreference().toStdString());
    in.cliForceHandheld = forceHandheld;
    in.dmiProductName = model.machine().model.toStdString();
    for (const auto& s : model.state().slotList) {
        if (reducer::isHostBuiltInPad(s.vendorId, s.productId)) {
            in.hasBuiltInPad = true;
            gamepadNav.setActiveControllerIdentity(s.vendorId, s.productId);
            break;
        }
    }
    if (!in.hasBuiltInPad && !model.state().slotList.isEmpty()) {
        const auto& first = model.state().slotList.first();
        gamepadNav.setActiveControllerIdentity(first.vendorId, first.productId);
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
    in.primaryIsInternalPanel = source::screen::probePrimaryDisplayIsInternalPanel();
    return in;
}

dish::screen::HostStreamCapabilities
computeHostCapabilities(dish::AppModel& model, const QString& pcId, bool isMoonlight) {
    dish::screen::HostStreamCapabilities caps{};
    const bool client444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    if (pcId.isEmpty()) {
        caps.supportsChroma444 = client444;
        return caps;
    }
    if (isMoonlight) {
        caps.isMoonlight = true;
        if (const auto info = model.moonlight()->rememberedHostInfo(pcId); info.has_value()) {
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
    if (const auto* conn = model.wifi()->get(pcId); conn != nullptr) {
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

net::MoonlightStreamOptions
computeMoonlightStreamOptions(dish::AppModel& model, const QString& pcId,
                              const dish::screen::ResolvedStreamSettings& resolved) {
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
        const auto info = model.moonlight()->rememberedHostInfo(pcId);
        opts.virtualDisplay = info.has_value() && info->supportsVirtualDisplay;
    }
    return opts;
}

UpdateViewModelPorts makeUpdatePorts(const AppShellHandles& h) {
    return UpdateViewModelPorts{
        h.model->updates(),
        h.model->updatePreferenceStore(),
        h.openExternalUrl,
    };
}

SettingsViewModelPorts makeSettingsPorts(const AppShellHandles& h) {
    SettingsViewModelPorts p;
    p.themeStore = h.model->themeStore();
    p.crashStore = h.model->crashStore();
    p.backgroundStore = h.model->backgroundStore();
    p.background = h.model->background();
    p.startupGateway = h.model->startupGateway();
    p.keepAwakeStore = h.model->keepAwakeStore();
    p.uiPrefs = h.uiPrefs;
    p.gamepadNav = h.gamepadNav;
    p.defaultDeviceName = [m = h.model] { return m->wifi()->deviceName(); };
    p.applyDeviceName = [m = h.model](const QString& n) { m->wifi()->setDeviceName(n); };
    p.onLayoutPreferenceUpdated = h.refreshHandheldDetection;
    p.onVirtualMouseSwapUpdated = h.syncInputOwnership;
    p.onTelemetryHudChanged = [play = h.play] {
        if (auto* pl = play(); pl != nullptr) { pl->notifyScreenStateChanged(); }
    };
    return p;
}

ConnectionsPorts makeConnectionsPorts(const AppShellHandles& h) {
    ConnectionsPorts p;
    p.connections = h.model->connections();
    p.wifi = h.model->wifi();
    p.moonlight = h.model->moonlight();
    p.powerBridge = h.model->powerBridge();
    p.isDiscoveryActive = [m = h.model] { return m->isDiscoveryActive(); };
    p.setPriorityDiscoveryActive = [m = h.model](bool a) { m->setPriorityDiscoveryActive(a); };
    p.rescanAll = [m = h.model] { m->rescanAll(); };
    p.clearPairingTarget = [m = h.model] { m->clearPairingTarget(); };
    p.allSlots = [m = h.model] { return m->state().slotList; };
    p.satelliteBindings = [m = h.model] { return m->hub()->bindings(); };
    p.bindSatellite = [m = h.model](const QString& sid, const QString& cid) {
        m->hub()->bind(sid, cid);
    };
    p.migrateAvSettingsPcId = [av = h.avSettings](const QString& o, const QString& n) {
        if (av != nullptr) { av->migratePcId(o, n); }
    };
    p.onConnectionForgotten = [lib = h.library, play = h.play](const QString& id) {
        if (lib != nullptr) { lib->purgeConnection(id); }
        if (auto* pl = play(); pl != nullptr) { pl->forgetDestination(id); }
    };
    p.reattachMoonlightBindings = [c = h.controllers] {
        if (auto* ctrl = c(); ctrl != nullptr) { ctrl->reattachMoonlightBindings(); }
    };
    p.hostBoundSlotCount = [s = h.setup](const QString& id) {
        auto* su = s();
        return su != nullptr ? su->hostBoundSlotCount(id) : 0;
    };
    p.moonlightSessionState = [s = h.setup](const QString& id, const QString& sid) {
        auto* su = s();
        return su != nullptr ? su->moonlightSessionState(id, sid) : QStringLiteral("notPaired");
    };
    p.moonlightRunningAppName = [m = h.model](const QString& id) {
        return m->moonlight()->runningAppName(id);
    };
    p.moonlightRefusalMessage = [m = h.model](const QString& id) {
        return m->moonlight()->refusalMessage(id);
    };
    p.streamingSlotCount = [c = h.controllers] {
        auto* ctrl = c();
        return ctrl != nullptr ? ctrl->streamingSlotCount() : 0;
    };
    p.keepAwakeReach = h.keepAwakeReach;
    p.onMoonlightAppListReady = [m = h.model, lib = h.library, libVm = h.libraryVm,
                                 play = h.play](const QString& id, const QStringList& ids,
                                                const QStringList& titles) {
        QList<net::MoonlightApp> apps = m->moonlight()->cachedAppsForHost(id);
        if (apps.isEmpty()) {
            apps.reserve(ids.size());
            for (int i = 0; i < ids.size() && i < titles.size(); ++i) {
                apps.append(net::MoonlightApp{ids.at(i), titles.at(i), false});
            }
        }
        if (lib != nullptr) { lib->storeMoonlightApps(id, std::move(apps)); }
        if (auto* lvm = libVm(); lvm != nullptr) { lvm->notifyMoonlightAppsReady(id); }
        if (auto* pl = play(); pl != nullptr) { pl->notifyScreenStateChanged(); }
    };
    p.onMoonlightChanged = [c = h.controllers](bool always) {
        if (auto* ctrl = c(); ctrl != nullptr) { ctrl->onMoonlightChanged(always); }
    };
    p.onSatelliteRowsUpdated = [c = h.controllers](const std::vector<composer::ConnectionRow>& r) {
        if (auto* ctrl = c(); ctrl != nullptr) { ctrl->onSatelliteRowsChanged(r); }
    };
    p.onNonLatencyChanged = [play = h.play] {
        if (auto* pl = play(); pl != nullptr) { pl->notifyNonLatencyChanged(); }
    };
    p.postErrorMessage = h.postErrorMessage;
    return p;
}

ControllersPorts makeControllersPorts(const AppShellHandles& h) {
    ControllersPorts p;
    p.featureSettings = h.model->featureSettings();
    p.motionStore = h.model->motionEnabledStore();
    p.rumbleStore = h.model->rumbleEnabledStore();
    p.lightbarStore = h.model->lightbarEnabledStore();
    p.micStore = h.model->micEnabledStore();
    p.speakerStore = h.model->speakerEnabledStore();
    p.typeStore = h.model->typeStore();
    p.touchpadModeStore = h.model->touchpadModeStore();
    p.deadzoneRepo = h.model->deadzoneRepository();
    p.usbManager = h.model->usbManager();
    p.bridge = h.model->bridge();
    p.moonlight = h.model->moonlight();
    p.allSlots = [m = h.model] { return m->state().slotList; };
    p.slotById = [m = h.model](const QString& sid) { return findSlotById(m, sid); };
    p.allConnections = [m = h.model] { return m->state().connections; };
    p.satelliteRows = [m = h.model] { return m->connections()->connections().value(); };
    p.wifiConnection = [m = h.model](const QString& id) { return m->wifi()->get(id); };
    p.satelliteBindings = [m = h.model] { return m->hub()->bindings(); };
    p.bindSatellite = [m = h.model](const QString& sid, const QString& cid) {
        m->hub()->bind(sid, cid);
    };
    p.unbindSatellite = [m = h.model](const QString& sid) { m->hub()->unbind(sid); };
    p.setSlotControllerType = [m = h.model](const QString& sid, int t) {
        m->setSlotControllerType(sid, t);
    };
    p.currentTypeForSlot = [m = h.model](const QString& sid) { return m->currentTypeFor(sid); };
    p.pickableTypesForConnection = [m = h.model](const QString& cid) {
        return m->pickableTypesForConnection(cid);
    };
    p.catalogHostFeatures = [m = h.model](const QString& cid) {
        return m->catalogHostFeatures(cid);
    };
    p.slotHardwareFlags = [m = h.model](const QString& sid) { return readHardwareFlags(m, sid); };
    p.declaredTouchpadMode = [m = h.model](const QString& sid) {
        return m->declaredTouchpadMode(sid);
    };
    p.steamTrackpads = [m = h.model](const QString& sid) { return m->steamTrackpadsFor(sid); };
    p.trackpadPick = [m = h.model](const QString& sid) { return m->trackpadPickFor(sid); };
    p.setSlotTrackpadPick = [m = h.model](const QString& sid, const std::string& pk) {
        m->setSlotTrackpadPick(sid, pk);
    };
    p.toggleSlotMicMute = [m = h.model](const QString& sid) { m->toggleSlotMicMute(sid); };
    p.toggleAllMics = [m = h.model] { m->toggleAllMics(); };
    p.micIndicatorState = [m = h.model] { return m->micIndicator(); };
    p.applyDeadzones = [m = h.model](const QString& id, input::deadzone::Deadzones dz) {
        m->applyDeadzones(id, dz);
    };
    p.remapFor = [m = h.model](int vid, int pid) { return m->remapFor(vid, pid); };
    p.setJoystickRemap = [m = h.model](int vid, int pid, const input::JoystickRemap& r) {
        m->setJoystickRemap(vid, pid, r);
    };
    p.clearJoystickRemap = [m = h.model](int vid, int pid) { m->clearJoystickRemap(vid, pid); };
    p.setInputCaptureEnabled = [m = h.model](bool e) { m->setInputCaptureEnabled(e); };
    p.moonlightSessionState = [s = h.setup](const QString& id, const QString& sid) {
        auto* su = s();
        return su != nullptr ? su->moonlightSessionState(id, sid) : QStringLiteral("notPaired");
    };
    p.moonlightBindingType = [s = h.setup](const QString& sid) {
        auto* su = s();
        return su != nullptr ? su->moonlightBindingType(sid) : models::kMoonlightDeviceAuto;
    };
    p.canonicalCapabilityForCandidate = [s = h.setup](const QString& sid, int t, const QString& k,
                                                      const QString& hid, const QString& dp,
                                                      bool mo, bool ru, int tp, bool mi, bool sp) {
        auto* su = s();
        return su != nullptr
                   ? su->canonicalCapabilityForCandidate(sid, t, k, hid, dp, mo, ru, tp, mi, sp)
                   : QVariantList{};
    };
    p.onCaptureStateChanged = h.syncInputOwnership;
    return p;
}

BindingSetupPorts makeBindingSetupPorts(const AppShellHandles& h) {
    BindingSetupPorts p;
    p.bluetoothRadio = h.model->bluetoothRadio();
    p.typeStore = h.model->typeStore();
    p.resolveLiveSlotId = [c = h.controllers](const QString& sid) {
        auto* ctrl = c();
        return ctrl != nullptr ? ctrl->resolveLiveSlotId(sid) : sid;
    };
    p.slotById = [m = h.model](const QString& sid) { return findSlotById(m, sid); };
    p.allSlots = [m = h.model] { return m->state().slotList; };
    p.slotHardwareFlags = [m = h.model](const QString& sid) { return readHardwareFlags(m, sid); };
    p.globalMotionOn = [m = h.model] { return m->featureSettings()->motionForwardingEnabled(); };
    p.globalRumbleOn = [m = h.model] { return m->featureSettings()->rumbleForwardingEnabled(); };
    p.globalTouchpadOn = [m = h.model] {
        return m->featureSettings()->touchpadForwardingEnabled();
    };
    p.globalLightbarOn = [m = h.model] { return m->featureSettings()->lightbarFollowGame(); };
    p.lightbarEnabledFor = [c = h.controllers](const QString& sid) {
        auto* ctrl = c();
        return ctrl == nullptr || ctrl->lightbarEnabledFor(sid);
    };
    p.isMoonlightHost = [cn = h.connections](const QString& id) {
        auto* conn = cn();
        return conn != nullptr && conn->isMoonlightHost(id);
    };
    p.moonlightHostRows = [m = h.model] { return m->moonlight()->hostRows(); };
    p.moonlightBoundHostFor = [m = h.model](const QString& sid) {
        return m->moonlight()->boundHostFor(sid);
    };
    p.moonlightBoundSlotCount = [m = h.model](const QString& id) {
        return m->moonlight()->boundSlotCount(id);
    };
    p.moonlightBinding = [m = h.model](const QString& sid) { return m->moonlight()->binding(sid); };
    p.moonlightSessionInputs = [m = h.model](const QString& id, const QString& sid) {
        return m->moonlight()->sessionUiInputs(id, sid);
    };
    p.moonlightRunningAppName = [m = h.model](const QString& id) {
        return m->moonlight()->runningAppName(id);
    };
    p.moonlightRefusalMessage = [m = h.model](const QString& id) {
        return m->moonlight()->refusalMessage(id);
    };
    p.satelliteRows = [m = h.model] { return m->connections()->connections().value(); };
    p.satelliteOwnSlots = [m = h.model](const QString& id) {
        const auto* c = m->wifi()->get(id);
        return c != nullptr ? c->ownSlots() : 0;
    };
    p.satelliteMaxControllers = [m = h.model](const QString& id) {
        const auto* c = m->wifi()->get(id);
        return c != nullptr ? c->maxControllers() : reducer::kDefaultSatelliteMaxControllers;
    };
    p.satelliteOtherSlots = [m = h.model](const QString& id) {
        const auto* c = m->wifi()->get(id);
        return c != nullptr ? c->otherSlots() : 0;
    };
    p.satelliteHostMicAvailable = [m = h.model](const QString& id) {
        const auto* c = m->wifi()->get(id);
        return c != nullptr && c->hostMicAvailable();
    };
    p.catalogState = [m = h.model] { return m->catalogState(); };
    p.hasCatalogFor = [m = h.model](const QString& id) { return m->hasCatalogFor(id); };
    p.catalogHostFeatures = [m = h.model](const QString& id) { return m->catalogHostFeatures(id); };
    p.hostControllerAudioFor = [m = h.model](const QString& id) {
        return m->hostControllerAudioFor(id);
    };
    p.catalogTypeFor = [m = h.model](const QString& id, int t) { return m->catalogTypeFor(id, t); };
    p.refreshCatalogForConnection = [m = h.model](const QString& id) {
        m->refreshCatalogForConnection(id);
    };
    p.pickableTypesForConnection = [m = h.model](const QString& id) {
        return m->pickableTypesForConnection(id);
    };
    p.currentTypeForConnection = [m = h.model](const QString& id, const QString& sid) {
        return m->currentTypeForConnection(id, sid);
    };
    p.openExternalUrl = h.openExternalUrl;
    return p;
}

composer::ApplyBindingPort makeApplyBindingPort(const AppShellHandles& h) {
    composer::ApplyBindingPort p;
    p.resolveSlotForBind = [c = h.controllers](const QString& id) {
        return c()->resolveSlotIdForBind(id);
    };
    p.resolveLiveSlot = [c = h.controllers](const QString& id) {
        return c()->resolveLiveSlotId(id);
    };
    p.slotById = [m = h.model](const QString& id) -> std::optional<models::ControllerSlot> {
        if (const auto* s = findSlotById(m, id)) { return *s; }
        return std::nullopt;
    };
    p.isMoonlightHost = [cn = h.connections](const QString& id) {
        return cn()->isMoonlightHost(id);
    };
    p.priorMoonlightBinding = [m = h.model](const QString& id) {
        return m->moonlight()->binding(id);
    };
    p.satelliteBindings = [m = h.model] { return m->hub()->bindings(); };
    p.savedControllerType = [m = h.model](const std::string& cid, const std::string& sid) {
        return m->typeStore()->typeFor(cid, sid);
    };
    p.savedTouchpadMode = [m = h.model](const std::string& cid) {
        return m->touchpadModeStore()->modeFor(cid);
    };
    p.motionEnabled = [c = h.controllers](const QString& id) { return c()->motionEnabledFor(id); };
    p.rumbleEnabled = [c = h.controllers](const QString& id) { return c()->rumbleEnabledFor(id); };
    p.micEnabled = [c = h.controllers](const QString& id) { return c()->micEnabledFor(id); };
    p.speakerEnabled = [c = h.controllers](const QString& id) {
        return c()->speakerEnabledFor(id);
    };
    p.setSlotPath = [c = h.controllers](const QString& id, const QString& ch) {
        c()->setSlotPath(id, ch);
    };
    p.setControllerType = [m = h.model](const std::string& cid, const std::string& sid, int t) {
        m->typeStore()->setType(cid, sid, t);
    };
    p.clearControllerType = [m = h.model](const std::string& cid, const std::string& sid) {
        m->typeStore()->clear(cid, sid);
    };
    p.setTouchpadMode = [c = h.controllers](const std::string& cid, const std::string& mode) {
        c()->setTouchpadMode(QString::fromStdString(cid), QString::fromStdString(mode));
    };
    p.clearTouchpadMode = [m = h.model](const std::string& cid) {
        m->touchpadModeStore()->clearMode(cid);
    };
    p.setMotionEnabled = [c = h.controllers](const QString& id, bool on) {
        c()->setMotionEnabled(id, on);
    };
    p.setRumbleEnabled = [c = h.controllers](const QString& id, bool on) {
        c()->setRumbleEnabled(id, on);
    };
    p.setMicEnabled = [c = h.controllers](const QString& id, bool on) {
        c()->setMicEnabled(id, on);
    };
    p.setSpeakerEnabled = [c = h.controllers](const QString& id, bool on) {
        c()->setSpeakerEnabled(id, on);
    };
    p.forgetAndUnbindMoonlight = [m = h.model](const QString& id) {
        m->moonlight()->forgetBinding(id);
        m->moonlight()->unbindSlot(id);
    };
    p.rememberMoonlightAndReattach = [m = h.model,
                                      c = h.controllers](const models::MoonlightBinding& b) {
        m->moonlight()->rememberBinding(b);
        c()->reattachMoonlightBindings();
    };
    p.applyMoonlightBinding = [c = h.controllers](const QString& sid, const QString& hid, int t) {
        return c()->applyMoonlightBinding(sid, hid, t);
    };
    p.bindSatellite = [c = h.controllers](const QString& sid, const QString& cid) {
        c()->bindSlot(sid, cid);
    };
    p.unbindSatellite = [m = h.model](const QString& sid) { m->hub()->unbind(sid); };
    p.setTaskbarApplyInFlight = [m = h.model](bool inFlight) {
        m->setTaskbarApplyInFlight(inFlight);
    };
    return p;
}

AppLibraryPorts makeAppLibraryPorts(const AppShellHandles& h) {
    AppLibraryPorts p;
    p.isMoonlightHost = [cn = h.connections](const QString& id) {
        return cn()->isMoonlightHost(id);
    };
    p.refreshMoonlightApps = [m = h.model](const QString& id) { m->moonlight()->refreshApps(id); };
    p.cachedMoonlightApps = [m = h.model](const QString& id) {
        return m->moonlight()->cachedAppsForHost(id);
    };
    p.moonlightRunningAppName = [m = h.model](const QString& id) {
        return m->moonlight()->runningAppName(id);
    };
    p.moonlightAppsInFlight = [m = h.model](const QString& id) {
        return m->moonlight()->sessionUiInputs(id, QString()).appsInFlight;
    };
    p.isMoonlightPlayActiveFor = [play = h.play](const QString& id) {
        auto* pl = play();
        return pl != nullptr && pl->isMoonlightPlayActiveFor(id);
    };
    p.moonlightPlayAppId = [play = h.play] {
        auto* pl = play();
        return pl != nullptr ? pl->moonlightPlayAppId() : QString();
    };
    p.fetchSatelliteLibrary =
        [m = h.model](const QString& pcId, const QString& lang, const QString& etag,
                      std::function<void(const models::ScreenLibraryDto&)> cb) {
            return m->wifi()->fetchScreenLibrary(pcId, lang, etag, std::move(cb));
        };
    p.satelliteScreenSnapshot = [m = h.model](const QString& pcId) {
        return m->multiStream() != nullptr ? m->multiStream()->snapshotFor(pcId)
                                           : composer::PcScreenView{};
    };
    p.customizedAppIdsForPc = [av = h.avSettings](const QString& pcId) {
        return av->customizedAppIdsForPc(pcId);
    };
    p.notifyScreenStateChanged = [play = h.play] {
        if (auto* pl = play(); pl != nullptr) { pl->notifyScreenStateChanged(); }
    };
    return p;
}

StreamSettingsPorts makeStreamSettingsPorts(const AppShellHandles& h) {
    StreamSettingsPorts p;
    p.targetPlayWindow = [m = h.model]() -> void* {
        return m->mediaSupervisor() != nullptr ? m->mediaSupervisor()->targetPlayWindow() : nullptr;
    };
    p.isMoonlightHost = [cn = h.connections](const QString& id) {
        return cn()->isMoonlightHost(id);
    };
    p.hostCapabilitiesFor = [m = h.model, cn = h.connections](const QString& id) {
        return computeHostCapabilities(*m, id, cn()->isMoonlightHost(id));
    };
    p.buildMoonlightStreamOptions = [m = h.model](const QString& id,
                                                  const dish::screen::ResolvedStreamSettings& r) {
        return computeMoonlightStreamOptions(*m, id, r);
    };
    p.activeAppIdForPc = [play = h.play](const QString& id) {
        auto* pl = play();
        return pl != nullptr ? pl->activeAppIdForPc(id) : QString();
    };
    p.playWindowOpen = [play = h.play] {
        auto* pl = play();
        return pl != nullptr && pl->playWindowOpen();
    };
    p.isMoonlightPlayActiveFor = [play = h.play](const QString& id) {
        auto* pl = play();
        return pl != nullptr && pl->isMoonlightPlayActiveFor(id);
    };
    p.moonlightPlayAppId = [play = h.play] {
        auto* pl = play();
        return pl != nullptr ? pl->moonlightPlayAppId() : QString();
    };
    p.reconfigureMoonlightMedia = [m = h.model,
                                   play = h.play](const QString& pcId, const QString& appId,
                                                  const net::MoonlightStreamOptions& opts) {
        if (auto* pl = play(); pl != nullptr) { pl->setMoonlightSwitchingSettings(true); }
        m->moonlight()->reconfigureActiveMedia(pcId, appId, opts);
    };
    p.applySatelliteLiveQuickSettings =
        [m = h.model](const QString& pcId, const dish::screen::ResolvedStreamSettings& next,
                      dish::screen::LiveApplyPath path) {
            if (auto* ms = m->multiStream(); ms != nullptr) {
                ms->applyLiveQuickSettings(pcId, next, path);
            }
        };
    p.setSatelliteReconfigureNotice = [m = h.model](const QString& pcId, const QString& msg) {
        if (auto* ms = m->multiStream(); ms != nullptr) { ms->setReconfigureNotice(pcId, msg); }
    };
    p.setSessionInputMode = [play = h.play](const QString& mode) {
        if (auto* pl = play(); pl != nullptr) { pl->setSessionInputMode(mode); }
    };
    p.notifyScreenStateChanged = [play = h.play] {
        if (auto* pl = play(); pl != nullptr) { pl->notifyScreenStateChanged(); }
    };
    p.notifyAppLibraryChanged = [libVm = h.libraryVm](const QString& pcId) {
        if (auto* lvm = libVm(); lvm != nullptr) { emit lvm->appLibraryChanged(pcId); }
    };
    return p;
}

PlayViewModelPorts makePlayViewModelPorts(const AppShellHandles& h) {
    PlayViewModelPorts p;
    p.multiStream = h.model->multiStream();
    p.screenRegistry = h.model->screenRegistry();
    p.mediaSupervisor = h.model->mediaSupervisor();
    p.avSettings = h.avSettings;
    p.library = h.library;
    p.uiPrefs = h.uiPrefs;
    p.moonlight = h.model->moonlight();
    p.hasModelActiveScreenOrSound = [m = h.model] { return m->hasActiveScreenOrSound(); };
    p.satelliteRows = [m = h.model] { return m->connections()->connections().value(); };
    p.wifiConnection = [m = h.model](const QString& id) { return m->wifi()->get(id); };
    p.hasPersistedSatellitePairing = [m = h.model](const QString& id) {
        return m->wifi()->hasPersistedPairing(id);
    };
    p.satelliteClient = [m = h.model](const QString& id) -> std::shared_ptr<net::SatelliteClient> {
        auto* c = m->wifi()->get(id);
        return c != nullptr ? c->client() : nullptr;
    };
    p.isMoonlightHost = [cn = h.connections](const QString& id) {
        return cn()->isMoonlightHost(id);
    };
    p.moonlightSessionState = [s = h.setup](const QString& id, const QString& sid) {
        return s()->moonlightSessionState(id, sid);
    };
    p.hostBoundSlotCount = [s = h.setup](const QString& id) { return s()->hostBoundSlotCount(id); };
    p.hostSlotCapacityFor = [s = h.setup](const QString& id) {
        return s()->hostSlotCapacityFor(id);
    };
    p.macAddressForPc = [cn = h.connections](const QString& id) {
        return cn()->macAddressForPc(id);
    };
    p.canWakePc = [cn = h.connections](const QString& id) { return cn()->canWakePc(id); };
    p.allAppsForPc = [libVm = h.libraryVm](const QString& id) {
        auto* lvm = libVm();
        return lvm != nullptr ? lvm->allAppsForPc(id) : QVariantList{};
    };
    p.syncLibraryLiveStates = [libVm = h.libraryVm](const QString& id, bool liveOnly) {
        if (auto* lvm = libVm(); lvm != nullptr) { lvm->syncModelsFor(id, liveOnly); }
    };
    p.hostCapabilitiesFor = [m = h.model, cn = h.connections](const QString& id) {
        return computeHostCapabilities(*m, id, cn()->isMoonlightHost(id));
    };
    p.buildMoonlightStreamOptions = [m = h.model](const QString& id,
                                                  const dish::screen::ResolvedStreamSettings& r) {
        return computeMoonlightStreamOptions(*m, id, r);
    };
    p.releaseAutoBoundControllers = [m = h.model](const QString& pcId) {
        m->releaseAutoBoundControllers(pcId);
    };
    p.undoAutoBoundControllers = [m = h.model] { m->undoAutoBoundControllers(); };
    p.syncInputOwnership = h.syncInputOwnership;
    p.postActionToast = h.postActionToast;
    return p;
}

DiagnosticsPorts makeDiagnosticsPorts(const AppShellHandles& h) {
    DiagnosticsPorts p;
    p.processor = h.model->processor();
    p.router = h.model->router();
    p.speakerEngine = &h.model->speakerEngine();
    p.bridge = h.model->bridge();
    p.bench = h.model->bench();
    p.handoff = h.model->diagnosticsHandoff();
    p.controllerDbPrefs = h.model->controllerDbPrefs();
    p.padOutcomes = h.model->padOutcomes();
    p.diagnosticsLog = &h.model->diagnosticsLog();
    p.controllerDbStatus = &h.model->controllerDbStatus();
    p.clock = h.model->screenClock();
    p.scheduler = h.model->screenScheduler();
    p.machine = h.model->machine();
    p.checkControllerDbNow = [m = h.model] { m->checkControllerDbNow(); };
    p.benchOffers = [m = h.model](const QString& sid, reducer::BenchItem item) {
        return m->benchOffers(sid, item);
    };
    p.slotById = [m = h.model](const QString& sid) { return findSlotById(m, sid); };
    p.allSlots = [m = h.model] { return m->state().slotList; };
    p.satelliteRows = [m = h.model] { return m->connections()->connections().value(); };
    p.wifiConnection = [m = h.model](const QString& id) { return m->wifi()->get(id); };
    p.fetchConnectionDiagnostics =
        [m = h.model](const QString& key, int timeoutMs,
                      const source::ConnectionSnapshotGateway::RawReply& reply) {
            return m->wifi()->fetchConnectionDiagnostics(key, timeoutMs, reply);
        };
    p.moonlightHostRows = [m = h.model] { return m->moonlight()->hostRows(); };
    p.moonlightBoundHostFor = [m = h.model](const QString& sid) {
        return m->moonlight()->boundHostFor(sid);
    };
    p.moonlightBindingType = [s = h.setup](const QString& sid) {
        return s()->moonlightBindingType(sid);
    };
    p.moonlightServerAppVersion = [m = h.model](const QString& id) {
        return m->moonlight()->serverAppVersion(id);
    };
    p.moonlightBindings = [m = h.model] { return m->moonlight()->bindings(); };
    p.currentTypeForConnection = [m = h.model](const QString& cid, const QString& sid) {
        return m->currentTypeForConnection(cid, sid);
    };
    p.pickableTypesForConnection = [m = h.model](const QString& cid) {
        return m->pickableTypesForConnection(cid);
    };
    p.touchpadModeFor = [c = h.controllers](const QString& cid) {
        return c()->touchpadModeFor(cid);
    };
    p.motionEnabledFor = [c = h.controllers](const QString& sid) {
        return c()->motionEnabledFor(sid);
    };
    p.rumbleEnabledFor = [c = h.controllers](const QString& sid) {
        return c()->rumbleEnabledFor(sid);
    };
    p.micEnabledFor = [c = h.controllers](const QString& sid) { return c()->micEnabledFor(sid); };
    p.speakerEnabledFor = [c = h.controllers](const QString& sid) {
        return c()->speakerEnabledFor(sid);
    };
    p.capabilityForCandidate = [s = h.setup](const QString& sid, int t, const QString& k,
                                             const QString& hid, const QString& dp, bool mo,
                                             bool ru, int tp, bool mi, bool sp) {
        return s()->capabilityForCandidate(sid, t, k, hid, dp, mo, ru, tp, mi, sp);
    };
    p.controllerCatalog = [m = h.model] { return m->controllerCatalog(); };
    p.attachedIdentity = [m = h.model](const QString& sid) { return m->attachedIdentity(sid); };
    p.cachedCatalog = [m = h.model](const QString& cid) { return m->cachedCatalog(cid); };
    p.directDeviceFor = [m = h.model](const QString& sid) { return m->directDeviceFor(sid); };
    p.lastDirectWrite = [m = h.model](const QString& sid) { return m->lastDirectWrite(sid); };
    p.setInputInspectionActive = [m = h.model](bool a) { m->setInputInspectionActive(a); };
    p.armDirectCapture = [m = h.model](const QString& sid) { return m->armDirectCapture(sid); };
    p.directCapturedReports = [m = h.model](const QString& sid) {
        return m->directCapturedReports(sid);
    };
    p.readPowerStatus = [m = h.model] { return m->readPowerStatus(); };
    p.countUsbHostControllers = [m = h.model] { return m->countUsbHostControllers(); };
    p.onInspectionChanged = h.syncInputOwnership;
    return p;
}

} // namespace dish::qml
