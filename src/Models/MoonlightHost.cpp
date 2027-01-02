// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Models/MoonlightHost.h"

#include "core/input/PadIdentity.h"

namespace dish::models {

QJsonObject MoonlightHost::toJson() const {
    QJsonObject obj;
    obj[QStringLiteral("name")] = name;
    obj[QStringLiteral("ip")] = ip;
    obj[QStringLiteral("httpPort")] = httpPort;
    obj[QStringLiteral("httpsPort")] = httpsPort;
    obj[QStringLiteral("uuid")] = uuid;
    obj[QStringLiteral("paired")] = paired;
    obj[QStringLiteral("lastAppId")] = lastAppId;
    obj[QStringLiteral("lastAppName")] = lastAppName;
    obj[QStringLiteral("deviceType")] = deviceType;
    if (!macAddress.isEmpty()) { obj[QStringLiteral("macAddress")] = macAddress; }
    if (!vendorToken.isEmpty()) { obj[QStringLiteral("vendorToken")] = vendorToken; }
    if (codecModeSupport != 0U) {
        obj[QStringLiteral("codecModeSupport")] = static_cast<qint64>(codecModeSupport);
    }
    obj[QStringLiteral("maxControllers")] = maxControllers;
    obj[QStringLiteral("supportsOtpPairing")] = supportsOtpPairing;
    obj[QStringLiteral("supportsVirtualDisplay")] = supportsVirtualDisplay;
    obj[QStringLiteral("supportsDoubleRefresh")] = supportsDoubleRefresh;
    obj[QStringLiteral("supportsClipboard")] = supportsClipboard;
    return obj;
}

MoonlightHost MoonlightHost::fromJson(const QJsonObject& obj) {
    MoonlightHost h;
    h.name = obj.value(QStringLiteral("name")).toString();
    h.ip = obj.value(QStringLiteral("ip")).toString();
    h.httpPort = obj.value(QStringLiteral("httpPort")).toInt(kMoonlightHttpPort);
    h.httpsPort = obj.value(QStringLiteral("httpsPort")).toInt(kMoonlightHttpsPort);
    h.uuid = obj.value(QStringLiteral("uuid")).toString();
    h.paired = obj.value(QStringLiteral("paired")).toBool();
    h.lastAppId = obj.value(QStringLiteral("lastAppId")).toString();
    h.lastAppName = obj.value(QStringLiteral("lastAppName")).toString();
    h.deviceType =
        migrateDevicePick(obj.value(QStringLiteral("deviceType")).toInt(kMoonlightDeviceAuto));
    h.macAddress = obj.value(QStringLiteral("macAddress")).toString();
    h.vendorToken = obj.value(QStringLiteral("vendorToken")).toString();
    h.codecModeSupport =
        static_cast<std::uint32_t>(obj.value(QStringLiteral("codecModeSupport")).toInteger(0));
    h.maxControllers = obj.value(QStringLiteral("maxControllers")).toInt(4);
    h.supportsOtpPairing = obj.value(QStringLiteral("supportsOtpPairing")).toBool(false);
    h.supportsVirtualDisplay = obj.value(QStringLiteral("supportsVirtualDisplay")).toBool(false);
    h.supportsDoubleRefresh = obj.value(QStringLiteral("supportsDoubleRefresh")).toBool(false);
    h.supportsClipboard = obj.value(QStringLiteral("supportsClipboard")).toBool(false);
    return h;
}

QJsonObject MoonlightBinding::toJson() const {
    QJsonObject obj;
    obj[QStringLiteral("slotId")] = slotId;
    obj[QStringLiteral("hostId")] = hostId;
    obj[QStringLiteral("controllerType")] = controllerType;
    obj[QStringLiteral("padIdentity")] = padIdentity;
    return obj;
}

MoonlightBinding MoonlightBinding::fromJson(const QJsonObject& obj) {
    MoonlightBinding b;
    b.slotId = obj.value(QStringLiteral("slotId")).toString();
    b.hostId = obj.value(QStringLiteral("hostId")).toString();
    b.controllerType =
        migrateDevicePick(obj.value(QStringLiteral("controllerType")).toInt(kMoonlightDeviceAuto));
    b.padIdentity = QString::fromStdString(input::currentPadIdentity(
        obj.value(QStringLiteral("padIdentity")).toString().toStdString()));
    return b;
}

} // namespace dish::models
