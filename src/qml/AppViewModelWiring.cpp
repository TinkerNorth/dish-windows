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
#include "source/net/DeepLinkCodec.h"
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
    p.migrateAvSettingsPcId = [m = h.model, av = h.avSettings](const QString& o, const QString& n) {
        if (av != nullptr) { av->migratePcId(o, n); }
        m->migratePerPcState(o, n);
    };
    p.onConnectionForgotten = [m = h.model, av = h.avSettings, lib = h.library,
                               play = h.play](const QString& id) {
        if (av != nullptr) { av->forgetPc(id); }
        m->forgetPerPcState(id);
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

} // namespace dish::qml
