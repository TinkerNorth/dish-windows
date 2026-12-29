// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/MultiStreamMaps.h"

#include <QCoreApplication>

namespace dish::qml {

QString discoverySourceLabel(models::DiscoverySource source) {
    switch (source) {
    case models::DiscoverySource::Broadcast:
        return QCoreApplication::translate("dish::qml::DiscoverySource", "UDP broadcast");
    case models::DiscoverySource::Mdns:
        return QCoreApplication::translate("dish::qml::DiscoverySource", "mDNS");
    case models::DiscoverySource::Both:
        return QCoreApplication::translate("dish::qml::DiscoverySource", "mDNS + broadcast");
    }
    return {};
}

QString inputPolicyDisplayLabel(const QString& policy) {
    const QString lower = policy.trimmed().toLower();
    if (lower == QLatin1String("interactive")) {
        return QCoreApplication::translate("dish::qml::InputPolicy", "Interactive");
    }
    if (lower == QLatin1String("gamepad_only")) {
        return QCoreApplication::translate("dish::qml::InputPolicy", "Gamepad only");
    }
    if (lower == QLatin1String("view_only")) {
        return QCoreApplication::translate("dish::qml::InputPolicy", "View only");
    }
    return QCoreApplication::translate("dish::qml::InputPolicy", "View only");
}

QString streamCtaToken(dish::reducer::StreamCtaKind kind) {
    switch (kind) {
    case dish::reducer::StreamCtaKind::Play:
        return QStringLiteral("play");
    case dish::reducer::StreamCtaKind::JoinStream:
        return QStringLiteral("joinStream");
    case dish::reducer::StreamCtaKind::StartNewScreen:
        return QStringLiteral("startNewScreen");
    case dish::reducer::StreamCtaKind::ReturnToStream:
        return QStringLiteral("returnToStream");
    case dish::reducer::StreamCtaKind::LeaveStream:
        return QStringLiteral("leaveStream");
    case dish::reducer::StreamCtaKind::OpenRemote:
        return QStringLiteral("openRemote");
    case dish::reducer::StreamCtaKind::PullHere:
        return QStringLiteral("pullHere");
    case dish::reducer::StreamCtaKind::StopCasting:
        return QStringLiteral("stopCasting");
    case dish::reducer::StreamCtaKind::None:
        break;
    }
    return {};
}

QVariantMap multiStreamInfoToVariantMap(const composer::MultiStreamInfoView& info) {
    QVariantMap out;
    out[QStringLiteral("supported")] = info.supported;
    out[QStringLiteral("activeStreams")] = info.activeStreams;
    out[QStringLiteral("activeViewerCount")] = info.activeViewerCount;
    out[QStringLiteral("primaryCta")] = streamCtaToken(info.primaryCta);
    out[QStringLiteral("secondaryCta")] = streamCtaToken(info.secondaryCta);
    out[QStringLiteral("showBareStopButton")] = info.showBareStopButton;
    out[QStringLiteral("maxStreams")] = info.maxStreams;
    out[QStringLiteral("maxVirtualDisplays")] = info.maxVirtualDisplays;
    out[QStringLiteral("activeVirtualDisplays")] = info.activeVirtualDisplays;
    out[QStringLiteral("supportsVirtualDisplays")] = info.supportsVirtualDisplays;
    out[QStringLiteral("canCreateVirtualDisplay")] = info.canCreateVirtualDisplay;
    out[QStringLiteral("hasUnusedPhysicalDisplay")] = info.hasUnusedPhysicalDisplay;
    out[QStringLiteral("canStartSeparateScreen")] = info.canStartSeparateScreen;
    out[QStringLiteral("virtualDisplayUnavailableReason")] = info.virtualDisplayUnavailableReason;
    out[QStringLiteral("separateScreenReason")] = info.separateScreenReason;
    out[QStringLiteral("virtualDisplayDriver")] = QVariantMap{
        {QStringLiteral("installed"), info.virtualDisplayDriver.installed},
        {QStringLiteral("version"), info.virtualDisplayDriver.version},
        {QStringLiteral("bundledVersion"), info.virtualDisplayDriver.bundledVersion},
        {QStringLiteral("versionState"), info.virtualDisplayDriver.versionState},
        {QStringLiteral("ready"), info.virtualDisplayDriver.ready},
    };
    out[QStringLiteral("myRole")] = info.myRole;
    out[QStringLiteral("myStreamId")] = info.myStreamId;
    out[QStringLiteral("myInputPolicy")] = info.myInputPolicy;
    out[QStringLiteral("myInputPolicyLabel")] = inputPolicyDisplayLabel(info.myInputPolicy);

    QVariantList displays;
    for (const auto& d : info.displays) {
        displays.append(QVariantMap{
            {QStringLiteral("id"), d.id},
            {QStringLiteral("label"), d.label},
            {QStringLiteral("width"), d.width},
            {QStringLiteral("height"), d.height},
            {QStringLiteral("refreshHz"), d.refreshHz},
            {QStringLiteral("hdr10"), d.hdr10},
            {QStringLiteral("primary"), d.primary},
            {QStringLiteral("isVirtual"), d.isVirtual},
            {QStringLiteral("attachCount"), d.attachCount},
            {QStringLiteral("ownerDeviceId"), d.ownerDeviceId},
            {QStringLiteral("ownerStreamId"), d.ownerStreamId},
        });
    }
    out[QStringLiteral("displays")] = displays;

    QVariantList sessions;
    for (const auto& s : info.sessions) {
        sessions.append(QVariantMap{
            {QStringLiteral("displayId"), s.displayId},
            {QStringLiteral("displayLabel"), s.displayLabel},
            {QStringLiteral("displayKind"), s.displayKind},
            {QStringLiteral("activeAppId"), s.activeAppId},
            {QStringLiteral("activeAppName"), s.activeAppName},
            {QStringLiteral("activeAppState"), s.activeAppState},
            {QStringLiteral("viewerCount"), s.viewerCount},
            {QStringLiteral("joinable"), s.joinable},
            {QStringLiteral("isOwn"), s.isOwn},
            {QStringLiteral("hasAudio"), s.hasAudio},
            {QStringLiteral("includesCast"), s.includesCast},
            {QStringLiteral("castTargetName"), s.castTargetName},
        });
    }
    out[QStringLiteral("sessions")] = sessions;

    QVariantList streams;
    for (const auto& s : info.streams) {
        streams.append(QVariantMap{
            {QStringLiteral("streamId"), s.streamId},
            {QStringLiteral("deviceId"), s.deviceId},
            {QStringLiteral("deviceName"), s.deviceName},
            {QStringLiteral("role"), s.role},
            {QStringLiteral("displayId"), s.displayId},
            {QStringLiteral("displayLabel"), s.displayLabel},
            {QStringLiteral("isVirtualDisplay"), s.isVirtualDisplay},
            {QStringLiteral("inputPolicy"), s.inputPolicy},
            {QStringLiteral("inputPolicyLabel"), inputPolicyDisplayLabel(s.inputPolicy)},
            {QStringLiteral("audioRoute"), s.audioRoute},
            {QStringLiteral("isSelf"), s.isSelf},
            {QStringLiteral("appId"), s.appId},
            {QStringLiteral("appName"), s.appName},
        });
    }
    out[QStringLiteral("streams")] = streams;
    out[QStringLiteral("hasOtherActiveViewer")] = info.hasOtherActiveViewer;
    out[QStringLiteral("otherActiveViewerName")] = info.otherActiveViewerName;
    out[QStringLiteral("otherActiveStreamId")] = info.otherActiveStreamId;
    out[QStringLiteral("otherActiveDisplayId")] = info.otherActiveDisplayId;

    QVariantList roster;
    for (const auto& r : info.roster) {
        roster.append(QVariantMap{
            {QStringLiteral("deviceId"), r.deviceId},
            {QStringLiteral("deviceName"), r.deviceName},
            {QStringLiteral("role"), r.role},
            {QStringLiteral("streamId"), r.streamId},
            {QStringLiteral("inputPolicy"), r.inputPolicy},
            {QStringLiteral("inputPolicyLabel"), inputPolicyDisplayLabel(r.inputPolicy)},
            {QStringLiteral("inputPaused"), r.inputPaused},
            {QStringLiteral("isSelf"), r.isSelf},
            {QStringLiteral("controllersBound"), r.controllersBound},
        });
    }
    out[QStringLiteral("roster")] = roster;
    return out;
}

QVariantList castTargetsToVariantList(const std::vector<composer::CastTargetView>& targets) {
    QVariantList out;
    for (const auto& t : targets) {
        out.append(QVariantMap{
            {QStringLiteral("id"), t.id},
            {QStringLiteral("kind"), t.kind},
            {QStringLiteral("name"), t.name},
            {QStringLiteral("model"), t.model},
            {QStringLiteral("nativeDish"), t.nativeDish},
            {QStringLiteral("online"), t.online},
            {QStringLiteral("capabilityTier"), t.capabilityTier},
        });
    }
    return out;
}

} // namespace dish::qml
