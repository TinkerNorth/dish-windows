// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Models.h"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>

namespace dish::models {

namespace {

QString optString(const QJsonObject& obj, const char* key) {
    const auto v = obj.value(QLatin1String(key));
    return v.isString() ? v.toString() : QString();
}

int intOr(const QJsonObject& obj, const char* key, int fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (v.isDouble()) { return v.toInt(fallback); }
    return fallback;
}

std::uint32_t u32Or(const QJsonObject& obj, const char* key, std::uint32_t fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (!v.isDouble()) { return fallback; }
    const double d = v.toDouble();
    if (d < 0.0 || d > 4294967295.0) { return fallback; }
    return static_cast<std::uint32_t>(d);
}

std::uint64_t u64Or(const QJsonObject& obj, const char* key, std::uint64_t fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (!v.isDouble()) { return fallback; }
    const double d = v.toDouble();
    if (d < 0.0 || d > 9007199254740992.0) { return fallback; }
    return static_cast<std::uint64_t>(d);
}

double doubleOr(const QJsonObject& obj, const char* key, double fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (v.isDouble()) { return v.toDouble(fallback); }
    return fallback;
}

bool boolOr(const QJsonObject& obj, const char* key, bool fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (v.isBool()) { return v.toBool(fallback); }
    return fallback;
}

void setIfNonEmpty(std::optional<QString>& slot, const QJsonObject& obj, const char* key) {
    if (auto v = optString(obj, key); !v.isEmpty()) { slot = v; }
}

// Inverse of ControllerDescriptor::toJson's caps fold. Unknown keys are ignored
// so a newer server can add caps without breaking older clients.
std::uint16_t capsWordFromJson(const QJsonObject& caps) {
    std::uint16_t word = 0;
    if (boolOr(caps, "rumble", false)) { word |= proto::kCapRumble; }
    if (boolOr(caps, "motion", false)) { word |= proto::kCapMotion; }
    if (boolOr(caps, "analogTriggers", false)) { word |= proto::kCapAnalogTriggers; }
    if (boolOr(caps, "lightbar", false)) { word |= proto::kCapLightbar; }
    if (boolOr(caps, "triggerEffects", false)) { word |= proto::kCapTriggerEffects; }
    if (boolOr(caps, "playerLeds", false)) { word |= proto::kCapPlayerLeds; }
    if (boolOr(caps, "mic", false)) { word |= proto::kCapMic; }
    if (boolOr(caps, "speaker", false)) { word |= proto::kCapSpeaker; }
    if (boolOr(caps, "hapticAudio", false)) { word |= proto::kCapHapticAudio; }
    if (boolOr(caps, "extendedButtons", false)) { word |= proto::kCapExtendedButtons; }
    return word;
}

HostCapabilityDto hostCapabilityFromJson(const QJsonObject& obj) {
    HostCapabilityDto d;
    d.supported = boolOr(obj, "supported", false);
    const auto avail = obj.value(QLatin1String("available"));
    if (avail.isBool()) { d.available = avail.toBool(); }
    return d;
}

} // namespace

QJsonObject DiscoveredServer::toJson() const {
    return QJsonObject{
        {"name", name},         {"ip", ip},
        {"udpPort", udpPort},   {"pairPort", pairPort},
        {"httpPort", httpPort}, {"machineId", machineId},
    };
}

DiscoveredServer DiscoveredServer::fromJson(const QJsonObject& obj) {
    DiscoveredServer s;
    s.name = optString(obj, "name");
    s.ip = optString(obj, "ip");
    s.udpPort = intOr(obj, "udpPort", kDefaultUdpPort);
    s.pairPort = intOr(obj, "pairPort", kDefaultPairPort);
    s.httpPort = intOr(obj, "httpPort", kDefaultHttpPort);
    // The beacon calls it "machineId", mDNS TXT calls it "mid". Accept either so
    // both discovery transports populate the keying identity.
    s.machineId = optString(obj, "machineId");
    if (s.machineId.isEmpty()) { s.machineId = optString(obj, "mid"); }
    return s;
}

PairResponse PairResponse::fromJson(const QJsonObject& obj) {
    PairResponse r;
    r.ok = boolOr(obj, "ok", false);
    r.pending = boolOr(obj, "pending", false);
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.sharedKey, obj, "sharedKey");
    r.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    // Only on the 409 body; 0 means the server did not name a range.
    r.supportedProtocol = intOr(obj, "supported", 0);
    r.supportedProtocolMin = intOr(obj, "supportedMin", 0);
    r.pinBurned = boolOr(obj, "pinBurned", false);
    if (!r.pinBurned && r.error.has_value() &&
        (r.error->compare(QLatin1String("pinBurned"), Qt::CaseInsensitive) == 0 ||
         r.error->compare(QLatin1String("PIN_BURNED"), Qt::CaseInsensitive) == 0)) {
        r.pinBurned = true;
    }
    r.retryAfterSec = std::max(0, intOr(obj, "retryAfterSec", intOr(obj, "retryAfter", 0)));
    // A JSON body parsed, so the server is reachable even when ok=false.
    // HTTPClient sets reachable=false on every network-error path.
    r.reachable = true;
    return r;
}

PairResponse PairResponse::fromStatusJson(const QJsonObject& obj) {
    PairResponse r;
    r.ok = boolOr(obj, "ok", false);
    if (auto st = optString(obj, "status"); !st.isEmpty()) { r.status = st; }
    setIfNonEmpty(r.sharedKey, obj, "sharedKey");
    setIfNonEmpty(r.error, obj, "error");
    r.retryAfterSec = std::max(0, intOr(obj, "retryAfterSec", intOr(obj, "retryAfter", 0)));
    r.reachable = true;
    return r;
}

ControllerApplyDto ControllerApplyDto::fromJson(const QJsonObject& obj) {
    ControllerApplyDto d;
    d.ctrlIdx = intOr(obj, "ctrlIdx", 0);
    d.result = optString(obj, "result");
    d.resultCode = proto::applyResultFromName(d.result.toStdString());
    d.appliedType = intOr(obj, "appliedType", proto::kControllerTypeXbox);
    const auto motion = obj.value(QLatin1String("motion")).toObject();
    d.motionSinkSupportedForType = boolOr(motion, "sinkSupportedForType", false);
    d.motionBackendOk = boolOr(motion, "backendOk", false);
    return d;
}

HostFeatureGrant HostFeatureGrant::fromJson(const QJsonObject& obj) {
    HostFeatureGrant g;
    g.granted = boolOr(obj, "granted", false);
    if (auto reason = optString(obj, "reason"); !reason.isEmpty()) { g.reason = reason; }
    return g;
}

SessionResponse SessionResponse::fromJson(const QJsonObject& obj) {
    SessionResponse r;
    setIfNonEmpty(r.connectionId, obj, "connectionId");
    setIfNonEmpty(r.token, obj, "token");
    setIfNonEmpty(r.sessionSalt, obj, "sessionSalt");
    r.epoch = intOr(obj, "epoch", 0);
    r.maxControllers = intOr(obj, "maxControllers", 16);
    r.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    // Only on the 409 body; 0 means the server did not name a range.
    r.supportedProtocol = intOr(obj, "supported", 0);
    r.supportedProtocolMin = intOr(obj, "supportedMin", 0);
    for (const auto& v : obj.value(QLatin1String("controllers")).toArray()) {
        if (v.isObject()) { r.controllers.append(ControllerApplyDto::fromJson(v.toObject())); }
    }
    const auto hf = obj.value(QLatin1String("hostFeatures")).toObject();
    r.mouseControl = HostFeatureGrant::fromJson(hf.value(QLatin1String("mouseControl")).toObject());
    const auto screenVal = hf.value(QLatin1String("screen"));
    if (screenVal.isObject()) {
        r.screen = HostFeatureGrant::fromJson(screenVal.toObject());
        r.screenGrantPresent = true;
    }
    const auto kbdVal = hf.value(QLatin1String("keyboardControl"));
    if (kbdVal.isObject()) {
        r.keyboardControl = HostFeatureGrant::fromJson(kbdVal.toObject());
        r.keyboardGrantPresent = true;
    }
    const auto clipVal = hf.value(QLatin1String("clipboard"));
    if (clipVal.isObject()) {
        r.clipboard = HostFeatureGrant::fromJson(clipVal.toObject());
        r.clipboardGrantPresent = true;
    }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

ControllerPutResponse ControllerPutResponse::fromJson(const QJsonObject& obj) {
    ControllerPutResponse r;
    r.epoch = intOr(obj, "epoch", 0);
    const auto ctrl = obj.value(QLatin1String("controller"));
    if (ctrl.isObject()) { r.controller = ControllerApplyDto::fromJson(ctrl.toObject()); }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

SessionViewControllerDto SessionViewControllerDto::fromJson(const QJsonObject& obj) {
    SessionViewControllerDto d;
    d.ctrlIdx = intOr(obj, "ctrlIdx", 0);
    d.active = boolOr(obj, "active", false);
    d.appliedType = intOr(obj, "appliedType", proto::kControllerTypeXbox);
    d.touchpadMode = optString(obj, "touchpadMode");
    const auto caps = obj.value(QLatin1String("caps"));
    if (caps.isObject()) {
        d.caps = capsWordFromJson(caps.toObject());
        d.capsPresent = true;
    }
    const auto motion = obj.value(QLatin1String("motion"));
    if (motion.isObject()) {
        const auto mo = motion.toObject();
        const auto sink = mo.value(QLatin1String("sinkSupportedForType"));
        if (sink.isBool()) { d.motionSinkSupportedForType = sink.toBool(); }
        const auto ok = mo.value(QLatin1String("backendOk"));
        if (ok.isBool()) { d.motionBackendOk = ok.toBool(); }
    }
    return d;
}

SessionViewDto SessionViewDto::fromJson(const QJsonObject& obj) {
    SessionViewDto r;
    setIfNonEmpty(r.connectionId, obj, "connectionId");
    r.epoch = intOr(obj, "epoch", 0);
    r.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    r.maxControllers = intOr(obj, "maxControllers", 16);
    for (const auto& v : obj.value(QLatin1String("controllers")).toArray()) {
        if (v.isObject()) {
            r.controllers.append(SessionViewControllerDto::fromJson(v.toObject()));
        }
    }
    const auto hf = obj.value(QLatin1String("hostFeatures")).toObject();
    r.mouseControl = HostFeatureGrant::fromJson(hf.value(QLatin1String("mouseControl")).toObject());
    const auto screenVal = hf.value(QLatin1String("screen"));
    if (screenVal.isObject()) {
        r.screen = HostFeatureGrant::fromJson(screenVal.toObject());
        r.screenGrantPresent = true;
    }
    const auto kbdVal = hf.value(QLatin1String("keyboardControl"));
    if (kbdVal.isObject()) {
        r.keyboardControl = HostFeatureGrant::fromJson(kbdVal.toObject());
        r.keyboardGrantPresent = true;
    }
    const auto clipVal = hf.value(QLatin1String("clipboard"));
    if (clipVal.isObject()) {
        r.clipboard = HostFeatureGrant::fromJson(clipVal.toObject());
        r.clipboardGrantPresent = true;
    }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

namespace {

// The one backend the host is actually using, named separately from the list below it: a host may
// know of several and be running only this one.
void readActiveBackend(const QJsonObject& obj, CapabilitiesDto& c) {
    const auto backend = obj.value(QLatin1String("backend")).toObject();
    c.backendId = optString(backend, "id");
    c.backendSupported = boolOr(backend, "supported", false);
    c.backendAvailable = boolOr(backend, "available", false);
    c.capabilitiesBackendAvailable =
        c.backendId.isEmpty() ? std::nullopt : std::optional<bool>(c.backendAvailable);
    if (auto ec = optString(backend, "errorCode"); !ec.isEmpty()) { c.backendErrorCode = ec; }
}

// Every backend the host knows of, in its own order. Entries that are not objects are skipped
// rather than appended empty, so a malformed one cannot present itself as an unnamed backend.
void readBackendList(const QJsonObject& obj, CapabilitiesDto& c) {
    for (const auto& v : obj.value(QLatin1String("backends")).toArray()) {
        if (!v.isObject()) { continue; }
        const auto bo = v.toObject();
        CapabilitiesBackendDto b;
        b.id = optString(bo, "id");
        b.supported = boolOr(bo, "supported", false);
        b.available = boolOr(bo, "available", false);
        b.audio = boolOr(bo, "audio", false);
        c.backends.append(b);
    }
}

// PRESENCE, not truthiness: an absent block is UNKNOWN and falls back to the per-backend audio flag
// (reducer/HostAudioVerdict.h), while a present block with false fields is a host that switched
// audio off. The two are different answers and `hasControllerAudioBlock` is what tells them apart.
void readControllerAudio(const QJsonObject& obj, CapabilitiesDto& c) {
    const auto controllerAudio = obj.value(QLatin1String("controllerAudio"));
    if (!controllerAudio.isObject()) { return; }
    const auto ao = controllerAudio.toObject();
    c.hasControllerAudioBlock = true;
    c.controllerAudioEnabled = boolOr(ao, "enabled", false);
    c.controllerAudioMic = boolOr(ao, "mic", false);
    c.controllerAudioSpeaker = boolOr(ao, "speaker", false);
    // Protocol 3; absent on an older host, which reads false: that host never sends the stream
    // either.
    c.controllerAudioHapticAudio = boolOr(ao, "hapticAudio", false);
}

// Same presence rule as the block above: `hasHostBlock` separates a host that answered "none of
// these" from one too old to have been asked.
void readHostBlock(const QJsonObject& obj, CapabilitiesDto& c) {
    const auto host = obj.value(QLatin1String("host"));
    if (!host.isObject()) { return; }
    const auto ho = host.toObject();
    c.hasHostBlock = true;
    c.hostCatalog = hostCapabilityFromJson(ho.value(QLatin1String("catalog")).toObject());
    c.hostMouseControl = hostCapabilityFromJson(ho.value(QLatin1String("mouseControl")).toObject());
    c.hostKeyboardControl =
        hostCapabilityFromJson(ho.value(QLatin1String("keyboardControl")).toObject());
    c.hostRumble = hostCapabilityFromJson(ho.value(QLatin1String("rumble")).toObject());
    const auto screenVal = ho.value(QLatin1String("screen"));
    if (screenVal.isObject()) {
        const auto screenObj = screenVal.toObject();
        c.hasHostScreen = true;
        c.hostScreen = hostCapabilityFromJson(screenObj);
        c.hostScreenDetail = HostScreenCapabilitiesDto::fromJson(screenObj);
    }
    const auto soundVal = ho.value(QLatin1String("sound"));
    if (soundVal.isObject()) {
        const auto soundObj = soundVal.toObject();
        c.hasHostSound = true;
        c.hostSound = hostCapabilityFromJson(soundObj);
        c.hostSoundDetail = HostSoundCapabilitiesDto::fromJson(soundObj);
    }
}

} // namespace

HostStrategyOptionDto HostStrategyOptionDto::fromJson(const QJsonObject& obj) {
    HostStrategyOptionDto s;
    s.id = optString(obj, "id");
    s.supported = boolOr(obj, "supported", false);
    s.available = boolOr(obj, "available", false);
    setIfNonEmpty(s.reason, obj, "reason");
    return s;
}

HostVirtualDisplayDriverDto HostVirtualDisplayDriverDto::fromJson(const QJsonObject& obj) {
    HostVirtualDisplayDriverDto d;
    d.id = optString(obj, "id");
    d.installed = boolOr(obj, "installed", false);
    setIfNonEmpty(d.version, obj, "version");
    setIfNonEmpty(d.bundledVersion, obj, "bundledVersion");
    d.versionState = optString(obj, "versionState");
    d.inDriverEncode = boolOr(obj, "inDriverEncode", false);
    d.maxRefreshHz = intOr(obj, "maxRefreshHz", 0);
    return d;
}

HostDisplayDto HostDisplayDto::fromJson(const QJsonObject& obj) {
    HostDisplayDto d;
    d.id = optString(obj, "id");
    d.label = optString(obj, "label");
    d.width = intOr(obj, "width", 0);
    d.height = intOr(obj, "height", 0);
    d.refreshHz = intOr(obj, "refreshHz", 0);
    d.hdr10 = boolOr(obj, "hdr10", false);
    d.primary = boolOr(obj, "primary", false);
    d.isVirtual = boolOr(obj, "virtual", false);
    return d;
}

HostScreenCapabilitiesDto HostScreenCapabilitiesDto::fromJson(const QJsonObject& obj) {
    HostScreenCapabilitiesDto d;
    d.supported = boolOr(obj, "supported", false);
    const auto avail = obj.value(QLatin1String("available"));
    if (avail.isBool()) { d.available = avail.toBool(); }

    d.strategyConfigured = optString(obj, "strategyConfigured");
    if (d.strategyConfigured.isEmpty()) {
        d.strategyConfigured = optString(obj, "displayStrategy");
    }
    d.strategyActive = optString(obj, "strategyActive");
    if (d.strategyActive.isEmpty()) { d.strategyActive = optString(obj, "activeDisplayMode"); }

    for (const auto& v : obj.value(QLatin1String("strategies")).toArray()) {
        if (v.isObject()) { d.strategies.append(HostStrategyOptionDto::fromJson(v.toObject())); }
    }
    const auto vddVal = obj.value(QLatin1String("virtualDisplayDriver"));
    if (vddVal.isObject()) {
        d.virtualDisplayDriver = HostVirtualDisplayDriverDto::fromJson(vddVal.toObject());
    } else if (obj.value(QLatin1String("driverInstalled")).isBool()) {
        HostVirtualDisplayDriverDto vdd;
        vdd.installed = obj.value(QLatin1String("driverInstalled")).toBool();
        d.virtualDisplayDriver = vdd;
    }

    d.hdrMode = optString(obj, "hdrMode");
    d.hdr10Supported = boolOr(obj, "hdr10Supported", false);
    const auto hdrActVal = obj.value(QLatin1String("hdrActive"));
    if (hdrActVal.isBool()) { d.hdrActive = hdrActVal.toBool(); }
    d.matchClientMode = boolOr(obj, "matchClientMode", false);
    d.refreshMultiplier = optString(obj, "refreshMultiplier");
    d.blankPhysicalSupported = boolOr(obj, "blankPhysicalSupported", false);
    d.blankPhysicalEnabled = boolOr(obj, "blankPhysicalEnabled", false);
    d.encoderName = optString(obj, "encoderName");
    if (d.encoderName.isEmpty()) { d.encoderName = optString(obj, "encoderBackend"); }
    d.softwareEncoder = boolOr(obj, "softwareEncoder", false);

    for (const auto& v : obj.value(QLatin1String("displays")).toArray()) {
        if (v.isObject()) { d.displays.append(HostDisplayDto::fromJson(v.toObject())); }
    }

    for (const auto& v : obj.value(QLatin1String("codecs")).toArray()) {
        if (v.isString()) { d.codecs.append(v.toString().toLower()); }
    }
    for (const auto& v : obj.value(QLatin1String("encoders")).toArray()) {
        if (v.isString()) { d.encoders.append(v.toString()); }
    }
    d.chroma444 = boolOr(obj, "chroma444", false);
    d.pyrowave = boolOr(obj, "pyrowave", false);
    d.virtualDisplayMaxWidth = std::max(0, intOr(obj, "virtualDisplayMaxWidth", 0));
    d.virtualDisplayMaxHeight = std::max(0, intOr(obj, "virtualDisplayMaxHeight", 0));
    d.virtualDisplayMaxRefreshHz = std::max(0, intOr(obj, "virtualDisplayMaxRefreshHz", 0));
    d.physicalMaxRefreshHz = std::max(0, intOr(obj, "physicalMaxRefreshHz", 0));
    if (const auto liveRec = obj.value(QLatin1String("liveReconfigureSupported"));
        liveRec.isBool()) {
        d.liveReconfigureSupported = liveRec.toBool();
        d.hasLiveReconfigureField = true;
    }
    for (const auto& v : obj.value(QLatin1String("pacingModes")).toArray()) {
        if (v.isString()) { d.pacingModes.append(v.toString().toLower()); }
    }
    d.maxAudioChannels = std::max(0, intOr(obj, "maxAudioChannels", 0));
    d.hasD103Capabilities =
        obj.contains(QLatin1String("codecs")) || obj.contains(QLatin1String("encoders")) ||
        obj.contains(QLatin1String("chroma444")) || obj.contains(QLatin1String("pyrowave")) ||
        obj.contains(QLatin1String("virtualDisplayMaxWidth")) ||
        obj.contains(QLatin1String("virtualDisplayMaxHeight")) ||
        obj.contains(QLatin1String("virtualDisplayMaxRefreshHz")) ||
        obj.contains(QLatin1String("physicalMaxRefreshHz")) || d.hasLiveReconfigureField ||
        obj.contains(QLatin1String("pacingModes"));

    d.hasStrategyMetadata =
        !d.strategyConfigured.isEmpty() || !d.strategyActive.isEmpty() || !d.strategies.isEmpty() ||
        d.virtualDisplayDriver.has_value() || !d.hdrMode.isEmpty() || d.hdrActive.has_value() ||
        !d.encoderName.isEmpty() || obj.contains(QLatin1String("softwareEncoder")) ||
        obj.contains(QLatin1String("hdr10Supported"));
    return d;
}

HostSoundCapabilitiesDto HostSoundCapabilitiesDto::fromJson(const QJsonObject& obj) {
    HostSoundCapabilitiesDto d;
    d.supported = boolOr(obj, "supported", false);
    const auto avail = obj.value(QLatin1String("available"));
    if (avail.isBool()) { d.available = avail.toBool(); }

    d.strategyConfigured = optString(obj, "strategyConfigured");
    if (d.strategyConfigured.isEmpty()) { d.strategyConfigured = optString(obj, "soundStrategy"); }
    d.strategyActive = optString(obj, "strategyActive");
    const auto virtAudio = obj.value(QLatin1String("virtualAudioActive"));
    if (virtAudio.isBool()) {
        d.virtualAudioActive = virtAudio.toBool();
        if (d.strategyActive.isEmpty()) {
            d.strategyActive = *d.virtualAudioActive ? QStringLiteral("virtual_sink")
                                                     : QStringLiteral("loopback_shared");
        }
    }
    for (const auto& v : obj.value(QLatin1String("strategies")).toArray()) {
        if (v.isObject()) { d.strategies.append(HostStrategyOptionDto::fromJson(v.toObject())); }
    }
    d.periodMs = doubleOr(obj, "periodMs", 0.0);
    d.hasStrategyMetadata = !d.strategyConfigured.isEmpty() || !d.strategyActive.isEmpty() ||
                            !d.strategies.isEmpty() || d.virtualAudioActive.has_value() ||
                            obj.contains(QLatin1String("periodMs"));
    return d;
}

CapabilitiesDto CapabilitiesDto::fromJson(const QJsonObject& obj) {
    CapabilitiesDto c;
    c.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    c.serverVersion = optString(obj, "serverVersion");
    c.maxControllers = intOr(obj, "maxControllers", 16);
    readActiveBackend(obj, c);
    c.motionAvailable = boolOr(obj.value(QLatin1String("motion")).toObject(), "available", false);
    readBackendList(obj, c);
    readControllerAudio(obj, c);
    readHostBlock(obj, c);
    c.macAddress = optString(obj, "macAddress");
    for (const auto& mv : obj.value(QLatin1String("macAddresses")).toArray()) {
        if (mv.isString()) { c.macAddresses.append(mv.toString()); }
    }
    if (const auto hostObj = obj.value(QLatin1String("host")).toObject(); !hostObj.isEmpty()) {
        const auto readCap = [&](const char* key) {
            HostCapabilityDto cap;
            if (const auto v = hostObj.value(QLatin1String(key)); v.isObject()) {
                const auto o = v.toObject();
                cap.supported = boolOr(o, "supported", false);
                if (const auto av = o.value(QLatin1String("available")); av.isBool()) {
                    cap.available = av.toBool();
                }
            }
            return cap;
        };
        c.hostClipboard = readCap("clipboard");
        c.hostTouchPen = readCap("touchPen");
        if (const auto pv = hostObj.value(QLatin1String("power")); pv.isObject()) {
            const auto po = pv.toObject();
            c.hostSleepSupported = boolOr(po, "sleepSupported", false);
            c.hostSleepAllowed = boolOr(po, "sleepAllowed", false);
        }
        if (const auto gv = hostObj.value(QLatin1String("gamestreamHost")); gv.isObject()) {
            c.hostGamestreamEnabled = boolOr(gv.toObject(), "enabled", false);
        }
    }
    c.reachable = true;
    return c;
}

CatalogTypeDto CatalogTypeDto::fromJson(const QJsonObject& obj) {
    CatalogTypeDto t;
    t.id = intOr(obj, "id", 0);
    t.slug = optString(obj, "slug");
    t.name = optString(obj, "name");
    t.shortName = optString(obj, "shortName");
    t.description = optString(obj, "description");
    const auto image = obj.value(QLatin1String("image")).toObject();
    t.imageHref = optString(image, "href");
    t.imageEtag = optString(image, "etag");
    const auto features = obj.value(QLatin1String("features")).toObject();
    for (auto it = features.begin(); it != features.end(); ++it) {
        const auto fo = it.value().toObject();
        CatalogFeatureDto f;
        f.supported = boolOr(fo, "supported", false);
        if (auto req = optString(fo, "requires"); !req.isEmpty()) { f.requires_ = req; }
        for (const auto& m : fo.value(QLatin1String("modes")).toArray()) {
            if (m.isString()) { f.modes.append(m.toString()); }
        }
        t.features.insert(it.key(), f);
    }
    const auto emulates = obj.value(QLatin1String("emulates"));
    if (emulates.isObject()) {
        const auto eo = emulates.toObject();
        CatalogEmulatesDto e;
        e.sdlType = optString(eo, "sdlType");
        for (const auto& u : eo.value(QLatin1String("usb")).toArray()) {
            if (u.isString()) { e.usb.append(u.toString().toLower()); }
        }
        t.emulates = e;
    }
    return t;
}

CatalogDto CatalogDto::fromJson(const QJsonObject& obj) {
    CatalogDto c;
    c.locale = optString(obj, "locale");
    c.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    // Absent = the legacy v1 catalog per contract; never default to current.
    c.catalogVersion = intOr(obj, "catalogVersion", 1);
    c.serverVersion = optString(obj, "serverVersion");
    for (const auto& v : obj.value(QLatin1String("controllerTypes")).toArray()) {
        if (v.isObject()) { c.controllerTypes.append(CatalogTypeDto::fromJson(v.toObject())); }
    }
    const auto hf = obj.value(QLatin1String("hostFeatures")).toObject();
    for (auto it = hf.begin(); it != hf.end(); ++it) {
        const auto fo = it.value().toObject();
        CatalogHostFeatureDto f;
        f.supported = boolOr(fo, "supported", false);
        for (const auto& m : fo.value(QLatin1String("modes")).toArray()) {
            if (m.isString()) { f.modes.append(m.toString()); }
        }
        c.hostFeatures.insert(it.key(), f);
    }
    c.reachable = true;
    return c;
}

QJsonObject ControllerDescriptor::toJson() const {
    return QJsonObject{
        {"ctrlIdx", ctrlIdx},
        {"type", static_cast<int>(type)},
        {"caps",
         QJsonObject{
             {"rumble", (caps & proto::kCapRumble) != 0},
             {"motion", (caps & proto::kCapMotion) != 0},
             {"analogTriggers", (caps & proto::kCapAnalogTriggers) != 0},
             {"lightbar", (caps & proto::kCapLightbar) != 0},
             {"triggerEffects", (caps & proto::kCapTriggerEffects) != 0},
             {"playerLeds", (caps & proto::kCapPlayerLeds) != 0},
             {"mic", (caps & proto::kCapMic) != 0},
             {"speaker", (caps & proto::kCapSpeaker) != 0},
             {"hapticAudio", (caps & proto::kCapHapticAudio) != 0},
             {"extendedButtons", (caps & proto::kCapExtendedButtons) != 0},
         }},
        {"touchpadMode",
         QString::fromUtf8(proto::touchpadModeName(touchpadMode).data(),
                           static_cast<int>(proto::touchpadModeName(touchpadMode).size()))},
    };
}

QJsonArray controllersJson(const QList<ControllerDescriptor>& descriptors) {
    QJsonArray arr;
    for (const auto& d : descriptors) { arr.append(d.toJson()); }
    return arr;
}

DiscoveredServer RememberedWifi::toDiscovered() const {
    DiscoveredServer s;
    s.name = name;
    s.ip = ip;
    s.udpPort = udpPort;
    s.pairPort = pairPort;
    s.httpPort = httpPort;
    s.machineId = machineId;
    s.hostname = hostname;
    return s;
}

QJsonObject RememberedWifi::toJson() const {
    QJsonObject o{
        {"id", id},
        {"name", name},
        {"ip", ip},
        {"udpPort", udpPort},
        {"pairPort", pairPort},
        {"httpPort", httpPort},
        {"machineId", machineId},
        {"hostname", hostname},
    };
    if (!macAddress.isEmpty()) { o.insert(QStringLiteral("macAddress"), macAddress); }
    return o;
}

RememberedWifi RememberedWifi::fromJson(const QJsonObject& obj) {
    RememberedWifi r;
    r.id = optString(obj, "id");
    r.name = optString(obj, "name");
    r.ip = optString(obj, "ip");
    r.udpPort = intOr(obj, "udpPort", kDefaultUdpPort);
    r.pairPort = intOr(obj, "pairPort", kDefaultPairPort);
    r.httpPort = intOr(obj, "httpPort", kDefaultHttpPort);
    r.machineId = optString(obj, "machineId");
    r.hostname = optString(obj, "hostname");
    r.macAddress = optString(obj, "macAddress");
    return r;
}

QJsonArray rememberedListToJson(const QList<RememberedWifi>& list) {
    QJsonArray arr;
    for (const auto& r : list) { arr.append(r.toJson()); }
    return arr;
}

QList<RememberedWifi> rememberedListFromJson(const QJsonArray& arr) {
    QList<RememberedWifi> out;
    out.reserve(arr.size());
    for (const auto& v : arr) {
        if (v.isObject()) { out.append(RememberedWifi::fromJson(v.toObject())); }
    }
    return out;
}

QJsonObject ScreenAppArtVariantDto::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("available"), available);
    if (!etag.isEmpty()) { o.insert(QStringLiteral("etag"), etag); }
    if (!aspect.isEmpty()) { o.insert(QStringLiteral("aspect"), aspect); }
    return o;
}

ScreenAppArtVariantDto ScreenAppArtVariantDto::fromJson(const QJsonObject& obj) {
    ScreenAppArtVariantDto v;
    v.available = boolOr(obj, "available", false);
    v.etag = optString(obj, "etag");
    v.aspect = optString(obj, "aspect");
    return v;
}

QJsonObject ScreenAppArtDto::toJson() const {
    QJsonObject o;
    if (cover.available || !cover.etag.isEmpty()) {
        o.insert(QStringLiteral("cover"), cover.toJson());
    }
    if (hero.available || !hero.etag.isEmpty()) { o.insert(QStringLiteral("hero"), hero.toJson()); }
    if (logo.available || !logo.etag.isEmpty()) { o.insert(QStringLiteral("logo"), logo.toJson()); }
    if (icon.available || !icon.etag.isEmpty()) { o.insert(QStringLiteral("icon"), icon.toJson()); }
    return o;
}

ScreenAppArtDto ScreenAppArtDto::fromJson(const QJsonObject& obj) {
    ScreenAppArtDto a;
    if (const auto v = obj.value(QLatin1String("cover")); v.isObject()) {
        a.cover = ScreenAppArtVariantDto::fromJson(v.toObject());
    }
    if (const auto v = obj.value(QLatin1String("hero")); v.isObject()) {
        a.hero = ScreenAppArtVariantDto::fromJson(v.toObject());
    }
    if (const auto v = obj.value(QLatin1String("logo")); v.isObject()) {
        a.logo = ScreenAppArtVariantDto::fromJson(v.toObject());
    }
    if (const auto v = obj.value(QLatin1String("icon")); v.isObject()) {
        a.icon = ScreenAppArtVariantDto::fromJson(v.toObject());
    }
    return a;
}

QJsonObject ScreenAppDto::toJson() const {
    QJsonObject o{
        {"id", id},
        {"kind", kind},
        {"name", name},
        {"running", running},
    };
    if (closing) { o.insert(QStringLiteral("closing"), true); }
    if (!closeState.isEmpty()) { o.insert(QStringLiteral("closeState"), closeState); }
    if (!source.isEmpty()) { o.insert(QStringLiteral("source"), source); }
    if (!category.isEmpty()) { o.insert(QStringLiteral("category"), category); }
    if (steamAppId > 0) { o.insert(QStringLiteral("steamAppId"), steamAppId); }
    if (hasArt) { o.insert(QStringLiteral("hasArt"), true); }
    if (!artEtag.isEmpty()) { o.insert(QStringLiteral("artEtag"), artEtag); }
    if (stillRunning) { o.insert(QStringLiteral("stillRunning"), true); }
    const bool defaultClosable = (id != QLatin1String("desktop"));
    if (closable != defaultClosable) { o.insert(QStringLiteral("closable"), closable); }
    if (!sessionModeHint.isEmpty()) {
        o.insert(QStringLiteral("sessionModeHint"), sessionModeHint);
    }
    if (!sortTitle.isEmpty()) { o.insert(QStringLiteral("sortTitle"), sortTitle); }
    if (!installed) { o.insert(QStringLiteral("installed"), false); }
    if (lastPlayedEpochSec > 0) {
        o.insert(QStringLiteral("lastPlayed"),
                 QDateTime::fromSecsSinceEpoch(lastPlayedEpochSec, QTimeZone::utc())
                     .toString(Qt::ISODate));
    }
    if (playtimeMinutes > 0) { o.insert(QStringLiteral("playtimeMinutes"), playtimeMinutes); }
    if (sizeOnDiskBytes > 0) { o.insert(QStringLiteral("sizeOnDiskBytes"), sizeOnDiskBytes); }
    if (releaseYear > 0) { o.insert(QStringLiteral("releaseYear"), releaseYear); }
    if (!genres.isEmpty()) {
        QJsonArray arr;
        for (const auto& g : genres) { arr.append(g); }
        o.insert(QStringLiteral("genres"), arr);
    }
    if (favorite) { o.insert(QStringLiteral("favorite"), true); }
    if (hidden) { o.insert(QStringLiteral("hidden"), true); }
    if (hdrSupported) { o.insert(QStringLiteral("hdrSupported"), true); }
    if (art.hasAny()) { o.insert(QStringLiteral("art"), art.toJson()); }
    return o;
}

ScreenAppDto ScreenAppDto::fromJson(const QJsonObject& obj) {
    ScreenAppDto a;
    a.id = optString(obj, "id");
    a.kind = optString(obj, "kind");
    a.name = optString(obj, "name");
    a.running = boolOr(obj, "running", false);
    a.closing = boolOr(obj, "closing", false);
    a.closeState = optString(obj, "closeState");
    a.source = optString(obj, "source");
    a.category = optString(obj, "category");
    a.steamAppId = intOr(obj, "steamAppId", 0);
    a.hasArt = boolOr(obj, "hasArt", false);
    a.artEtag = optString(obj, "artEtag");
    a.stillRunning = boolOr(obj, "stillRunning", false);
    a.closable = boolOr(obj, "closable", a.id != QLatin1String("desktop"));
    a.sessionModeHint = optString(obj, "sessionModeHint");
    a.sortTitle = optString(obj, "sortTitle");
    a.installed = boolOr(obj, "installed", true);
    if (const auto lp = obj.value(QLatin1String("lastPlayed")); lp.isString()) {
        const QDateTime dt = QDateTime::fromString(lp.toString(), Qt::ISODate);
        if (dt.isValid()) { a.lastPlayedEpochSec = dt.toSecsSinceEpoch(); }
    } else if (lp.isDouble()) {
        const double d = lp.toDouble();
        if (d > 0.0) { a.lastPlayedEpochSec = static_cast<qint64>(d); }
    }
    a.playtimeMinutes = std::max(0, intOr(obj, "playtimeMinutes", 0));
    if (const auto sz = obj.value(QLatin1String("sizeOnDiskBytes")); sz.isDouble()) {
        const double d = sz.toDouble();
        if (d > 0.0) { a.sizeOnDiskBytes = static_cast<qint64>(d); }
    }
    a.releaseYear = std::max(0, intOr(obj, "releaseYear", 0));
    for (const auto& gv : obj.value(QLatin1String("genres")).toArray()) {
        if (gv.isString()) {
            const QString s = gv.toString().trimmed();
            if (!s.isEmpty()) { a.genres.append(s); }
        }
    }
    a.favorite = boolOr(obj, "favorite", false);
    a.hidden = boolOr(obj, "hidden", false);
    a.hdrSupported = boolOr(obj, "hdrSupported", false);
    if (const auto artVal = obj.value(QLatin1String("art")); artVal.isObject()) {
        a.art = ScreenAppArtDto::fromJson(artVal.toObject());
    }
    if (!a.art.cover.available && a.hasArt) {
        a.art.cover.available = true;
        a.art.cover.etag = a.artEtag;
        a.art.cover.aspect = QStringLiteral("2:3");
    } else if (a.art.cover.available) {
        a.hasArt = true;
        if (a.artEtag.isEmpty()) { a.artEtag = a.art.cover.etag; }
    }
    if (a.closeState.isEmpty()) {
        if (a.stillRunning || boolOr(obj, "closeTimedOut", false)) {
            a.closeState = QStringLiteral("stillRunning");
        } else if (a.closing) {
            a.closeState = QStringLiteral("closing");
        }
    }
    return a;
}

ScreenLibraryDto ScreenLibraryDto::fromJson(const QJsonObject& obj) {
    ScreenLibraryDto lib;
    lib.schemaVersion = intOr(obj, "schemaVersion", 1);
    lib.scanning = boolOr(obj, "scanning", false);
    for (const auto& v : obj.value(QLatin1String("apps")).toArray()) {
        if (v.isObject()) { lib.apps.append(ScreenAppDto::fromJson(v.toObject())); }
    }
    lib.reachable = true;
    return lib;
}

CurrentAppDto CurrentAppDto::fromJson(const QJsonObject& obj) {
    CurrentAppDto c;
    c.id = optString(obj, "id");
    c.state = optString(obj, "state");
    return c;
}

ScreenPlaceDto ScreenPlaceDto::fromJson(const QJsonObject& obj) {
    ScreenPlaceDto p;
    p.on = optString(obj, "on");
    p.target = optString(obj, "target");
    p.name = optString(obj, "name");
    p.sentBy = optString(obj, "sentBy");
    return p;
}

ScreenSoundDto ScreenSoundDto::fromJson(const QJsonObject& obj) {
    ScreenSoundDto s;
    s.on = optString(obj, "on");
    s.route = optString(obj, "route");
    return s;
}

StreamVideoDto StreamVideoDto::fromJson(const QJsonObject& obj) {
    StreamVideoDto v;
    v.codec = optString(obj, "codec");
    v.width = intOr(obj, "width", 0);
    v.height = intOr(obj, "height", 0);
    v.fps = intOr(obj, "fps", 0);
    v.hdr = optString(obj, "hdr");
    v.bitDepth = intOr(obj, "bitDepth", 8);
    v.colorSpace = optString(obj, "colorSpace");
    v.displayMode = optString(obj, "displayMode");
    v.virtualRefreshHz = intOr(obj, "virtualRefreshHz", 0);
    v.cursorChannel = boolOr(obj, "cursorChannel", false);
    return v;
}

StreamAudioDto StreamAudioDto::fromJson(const QJsonObject& obj) {
    StreamAudioDto a;
    a.codec = optString(obj, "codec");
    a.channels = intOr(obj, "channels", 2);
    a.capturedChannels = std::max(0, intOr(obj, "capturedChannels", 0));
    a.sampleRate = intOr(obj, "sampleRate", 48000);
    a.frameUs = intOr(obj, "frameUs", 5000);
    a.bitrateKbps = std::max(0, intOr(obj, "bitrateKbps", 0));
    a.soundStrategy = optString(obj, "soundStrategy");
    a.recovering = boolOr(obj, "recovering", false);
    a.soundStrategyLocked = boolOr(obj, "soundStrategyLocked", false);
    return a;
}

StreamTelemetryDto StreamTelemetryDto::fromJson(const QJsonObject& obj) {
    StreamTelemetryDto t;
    t.captureUs = u32Or(obj, "captureUs", 0U);
    t.encodeUs = u32Or(obj, "encodeUs", 0U);
    t.hostQueueUs = u32Or(obj, "hostQueueUs", 0U);
    t.networkRttUs = u32Or(obj, "networkRttUs", 0U);
    t.clientDecodeUs = u32Or(obj, "clientDecodeUs", 0U);
    t.clientPipelineUs = u32Or(obj, "clientPipelineUs", 0U);
    t.fps = intOr(obj, "fps", 0);
    t.bitrateBps = u64Or(obj, "bitrateBps", 0ULL);
    t.targetBitrateBps = u64Or(obj, "targetBitrateBps", 0ULL);
    const auto lossVal = obj.value(QLatin1String("lossPerMillion"));
    if (lossVal.isDouble()) {
        const double d = lossVal.toDouble();
        if (d >= 0.0 && d <= 1'000'000.0) { t.lossPerMillion = static_cast<std::uint32_t>(d); }
    }
    t.codec = optString(obj, "codec");
    t.hdr = optString(obj, "hdr");
    t.displayMode = optString(obj, "displayMode");
    t.strategyActive = optString(obj, "strategyActive");
    t.soundStrategyActive = optString(obj, "soundStrategyActive");
    t.encoderName = optString(obj, "encoderName");
    if (t.encoderName.isEmpty()) { t.encoderName = optString(obj, "encoderBackend"); }
    const auto swVal = obj.value(QLatin1String("softwareEncoder"));
    if (swVal.isBool()) {
        t.softwareEncoder = swVal.toBool();
        t.hasSoftwareEncoder = true;
    }
    return t;
}

ScreenStreamDto ScreenStreamDto::fromJson(const QJsonObject& obj) {
    ScreenStreamDto s;
    s.id = u32Or(obj, "id", 0U);
    s.port = intOr(obj, "port", proto::kDefaultScreenUdpPort);
    s.salt = optString(obj, "salt");
    s.viewerTag = optString(obj, "viewerTag");
    s.aead = optString(obj, "aead");
    s.captureStrategy = optString(obj, "captureStrategy");
    const auto videoVal = obj.value(QLatin1String("video"));
    if (videoVal.isObject()) { s.video = StreamVideoDto::fromJson(videoVal.toObject()); }
    const auto audioVal = obj.value(QLatin1String("audio"));
    if (audioVal.isObject()) { s.audio = StreamAudioDto::fromJson(audioVal.toObject()); }
    s.reportEveryFrames = intOr(obj, "reportEveryFrames", 1);
    s.maxFrameBytes = u32Or(obj, "maxFrameBytes", 4'194'304U);
    const auto telVal = obj.value(QLatin1String("telemetry"));
    if (telVal.isObject()) { s.telemetry = StreamTelemetryDto::fromJson(telVal.toObject()); }
    return s;
}

EndedViewingDto EndedViewingDto::fromJson(const QJsonObject& obj) {
    EndedViewingDto e;
    e.reason = optString(obj, "reason");
    e.what = optString(obj, "what");
    e.app = optString(obj, "app");
    e.epoch = u32Or(obj, "epoch", 0U);
    return e;
}

namespace {

// Reads a stream identifier that Satellite emits as an unsigned integer (e.g.
// `streamId: 7`) or that legacy/test payloads may emit as a string (`"7"`).
QString idStringOr(const QJsonObject& obj, const char* key) {
    const QJsonValue v = obj.value(QLatin1String(key));
    if (v.isString()) { return v.toString(); }
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (d >= 0.0) { return QString::number(static_cast<qulonglong>(d)); }
    }
    return {};
}

QString mapDisplayRequestMode(const QString& mode) {
    if (mode == QLatin1String("virtual") || mode == QLatin1String("create_virtual")) {
        return QStringLiteral("create_virtual");
    }
    if (mode == QLatin1String("join") || mode == QLatin1String("attach")) {
        return QStringLiteral("attach");
    }
    if (mode == QLatin1String("none")) { return QStringLiteral("none"); }
    return QStringLiteral("auto");
}

} // namespace

ScreenVirtualDisplayDriverDto ScreenVirtualDisplayDriverDto::fromJson(const QJsonObject& obj) {
    ScreenVirtualDisplayDriverDto drv;
    drv.id = optString(obj, "id");
    drv.installed = boolOr(obj, "installed", false);
    drv.version = optString(obj, "version");
    drv.bundledVersion = optString(obj, "bundledVersion");
    drv.versionState = optString(obj, "versionState");
    if (drv.versionState.isEmpty()) {
        drv.versionState =
            drv.installed ? QStringLiteral("unknown") : QStringLiteral("notInstalled");
    }
    drv.inDriverEncode = boolOr(obj, "inDriverEncode", false);
    drv.maxRefreshHz = std::max(0, intOr(obj, "maxRefreshHz", 0));
    drv.maxDisplays = std::max(0, intOr(obj, "maxDisplays", 0));
    return drv;
}

ScreenSessionSummaryDto ScreenSessionSummaryDto::fromJson(const QJsonObject& obj) {
    ScreenSessionSummaryDto s;
    s.displayId = optString(obj, "displayId");
    s.displayLabel = optString(obj, "displayLabel");
    s.displayKind = optString(obj, "displayKind");
    if (const auto appVal = obj.value(QLatin1String("activeApp")); appVal.isObject()) {
        const QJsonObject appObj = appVal.toObject();
        s.activeAppId = optString(appObj, "id");
        s.activeAppName = optString(appObj, "name");
        s.activeAppState = optString(appObj, "state");
    } else {
        s.activeAppId = optString(obj, "appId");
        s.activeAppName = optString(obj, "appName");
    }
    s.viewerCount = std::max(0, intOr(obj, "viewerCount", 0));
    s.joinable = boolOr(obj, "joinable", s.viewerCount > 0);
    s.isOwn = boolOr(obj, "isOwn", boolOr(obj, "includesSelf", false));
    s.hasAudio = boolOr(obj, "hasAudio", false);
    s.includesCast = boolOr(obj, "includesCast", false);
    s.castTargetName = optString(obj, "castTargetName");
    return s;
}

ScreenMultiStreamCapacityDto ScreenMultiStreamCapacityDto::fromJson(const QJsonObject& obj) {
    ScreenMultiStreamCapacityDto c;
    c.maxStreams = std::max(1, intOr(obj, "maxStreams", 1));
    c.activeStreams = std::max(0, intOr(obj, "activeStreamCount", intOr(obj, "activeStreams", 0)));
    c.activeViewerCount = std::max(0, intOr(obj, "activeViewerCount", c.activeStreams));
    c.activeVideoStreams = std::max(0, intOr(obj, "activeVideoStreams", 0));
    c.otherActiveVideoStreams = std::max(0, intOr(obj, "otherActiveVideoStreams", 0));
    c.maxCastLanes = std::max(0, intOr(obj, "maxCastLanes", 0));
    c.maxVirtualDisplays = std::max(0, intOr(obj, "maxVirtualDisplays", 0));
    c.activeVirtualDisplays = std::max(0, intOr(obj, "activeVirtualDisplays", 0));
    c.canCreateVirtualDisplay = boolOr(obj, "canCreateVirtualDisplay", false);
    c.hasUnusedPhysicalDisplay = boolOr(obj, "hasUnusedPhysicalDisplay", false);
    c.canJoinActiveStream = boolOr(obj, "canJoinActiveStream", false);
    c.canStartSeparateScreen = boolOr(obj, "canStartSeparateScreen",
                                      c.canCreateVirtualDisplay || c.hasUnusedPhysicalDisplay);
    c.supportsVirtualDisplays = boolOr(obj, "supportsVirtualDisplays",
                                       c.canCreateVirtualDisplay || c.maxVirtualDisplays > 0);
    c.supportsSimultaneousCast = boolOr(obj, "supportsSimultaneousCast", c.maxCastLanes > 0);
    c.separateScreenReason = optString(obj, "separateScreenReason");
    c.virtualDisplayUnavailableReason = optString(obj, "virtualDisplayUnavailableReason");
    c.panicMutedGuests = boolOr(obj, "panicMutedGuests", false);
    return c;
}

ScreenDisplayInfoDto ScreenDisplayInfoDto::fromJson(const QJsonObject& obj) {
    ScreenDisplayInfoDto d;
    d.id = optString(obj, "id");
    d.label = optString(obj, "label");
    d.width = std::max(0, intOr(obj, "width", 0));
    d.height = std::max(0, intOr(obj, "height", 0));
    d.refreshHz = std::max(0, intOr(obj, "refreshHz", 0));
    d.hdr10 = boolOr(obj, "hdr10", false);
    d.primary = boolOr(obj, "primary", false);
    const QString kind = optString(obj, "kind");
    d.isVirtual = (kind == QLatin1String("virtual")) ||
                  boolOr(obj, "virtual", boolOr(obj, "isVirtual", false));
    d.attachCount = std::max(0, intOr(obj, "attachCount", 0));
    d.ownerDeviceId = optString(obj, "ownerDeviceId");
    d.ownerStreamId = idStringOr(obj, "ownerStreamId");
    return d;
}

ScreenStreamSummaryDto ScreenStreamSummaryDto::fromJson(const QJsonObject& obj) {
    ScreenStreamSummaryDto s;
    s.streamId = idStringOr(obj, "streamId");
    if (s.streamId.isEmpty()) { s.streamId = idStringOr(obj, "id"); }
    s.numericId = u32Or(obj, "numericId", u32Or(obj, "streamNumericId", 0U));
    if (s.numericId == 0U && !s.streamId.isEmpty()) {
        bool ok = false;
        const std::uint32_t parsed = s.streamId.toUInt(&ok);
        if (ok) { s.numericId = parsed; }
    }
    s.deviceId = optString(obj, "deviceId");
    s.deviceName = optString(obj, "deviceName");
    // Live Satellite emits "ownerRole"; keep "role" fallback for compatibility.
    s.role = optString(obj, "ownerRole");
    if (s.role.isEmpty()) { s.role = optString(obj, "role"); }
    // Live Satellite emits "displaySourceId" + "displayKind": "virtual"|"physical".
    s.displayId = optString(obj, "displaySourceId");
    if (s.displayId.isEmpty()) { s.displayId = optString(obj, "displayId"); }
    s.displayLabel = optString(obj, "displayLabel");
    const QString displayKind = optString(obj, "displayKind");
    s.isVirtualDisplay = (displayKind == QLatin1String("virtual")) ||
                         boolOr(obj, "virtualDisplay", boolOr(obj, "isVirtualDisplay", false));
    s.inputPolicy = optString(obj, "inputPolicy");
    s.audioRoute = optString(obj, "audioRoute");
    s.kind = optString(obj, "kind");
    if (s.kind.isEmpty()) { s.kind = optString(obj, "transport"); }
    s.isSelf = boolOr(obj, "self", boolOr(obj, "isSelf", s.kind == QLatin1String("self")));
    s.appId = optString(obj, "appId");
    s.appName = optString(obj, "appName");
    return s;
}

ScreenRosterEntryDto ScreenRosterEntryDto::fromJson(const QJsonObject& obj) {
    ScreenRosterEntryDto r;
    r.deviceId = optString(obj, "deviceId");
    r.deviceName = optString(obj, "deviceName");
    r.role = optString(obj, "ownerRole");
    if (r.role.isEmpty()) { r.role = optString(obj, "role"); }
    r.streamId = idStringOr(obj, "streamId");
    r.inputPolicy = optString(obj, "inputPolicy");
    r.inputPaused = boolOr(obj, "inputPaused", false);
    r.isSelf = boolOr(obj, "self", boolOr(obj, "isSelf", false));
    r.controllersBound = std::max(0, intOr(obj, "controllersBound", 0));
    return r;
}

ScreenDisplaysDto ScreenDisplaysDto::fromJson(const QJsonObject& obj) {
    ScreenDisplaysDto d;
    d.maxVirtualDisplays = std::max(0, intOr(obj, "maxVirtualDisplays", 0));
    d.activeVirtualDisplays = std::max(0, intOr(obj, "activeVirtualDisplays", 0));
    bool driverReady = false;
    if (const auto drv = obj.value(QLatin1String("virtualDisplayDriver")); drv.isObject()) {
        d.virtualDisplayDriver = ScreenVirtualDisplayDriverDto::fromJson(drv.toObject());
        driverReady = d.virtualDisplayDriver->isReady();
        if (d.maxVirtualDisplays == 0 && d.virtualDisplayDriver->maxDisplays > 0) {
            d.maxVirtualDisplays = d.virtualDisplayDriver->maxDisplays;
        }
    }
    d.virtualDisplayUnavailableReason = optString(obj, "virtualDisplayUnavailableReason");
    d.separateScreenReason = optString(obj, "separateScreenReason");
    d.canCreateVirtualDisplay = boolOr(obj, "canCreateVirtualDisplay",
                                       driverReady && d.maxVirtualDisplays > 0 &&
                                           d.activeVirtualDisplays < d.maxVirtualDisplays);
    d.supportsVirtualDisplays =
        boolOr(obj, "supportsVirtualDisplays", driverReady || d.maxVirtualDisplays > 0);
    for (const auto& v : obj.value(QLatin1String("displays")).toArray()) {
        if (v.isObject()) {
            auto disp = ScreenDisplayInfoDto::fromJson(v.toObject());
            if (!disp.isVirtual && disp.attachCount == 0) { d.hasUnusedPhysicalDisplay = true; }
            d.displays.append(std::move(disp));
        }
    }
    d.hasUnusedPhysicalDisplay =
        boolOr(obj, "hasUnusedPhysicalDisplay", d.hasUnusedPhysicalDisplay);
    d.canStartSeparateScreen = boolOr(obj, "canStartSeparateScreen",
                                      d.canCreateVirtualDisplay || d.hasUnusedPhysicalDisplay);
    setIfNonEmpty(d.error, obj, "error");
    setIfNonEmpty(d.code, obj, "code");
    d.reachable = true;
    return d;
}

ScreenStreamsListDto ScreenStreamsListDto::fromJson(const QJsonObject& obj) {
    ScreenStreamsListDto out;
    out.callerRole = optString(obj, "callerRole");
    if (out.callerRole.isEmpty()) { out.callerRole = QStringLiteral("guest"); }
    out.panicMutedGuests = boolOr(obj, "panicMutedGuests", false);
    out.activeViewerCount = intOr(obj, "activeViewerCount", 0);
    for (const auto& v : obj.value(QLatin1String("streams")).toArray()) {
        if (v.isObject()) { out.streams.append(ScreenStreamSummaryDto::fromJson(v.toObject())); }
    }
    for (const auto& v : obj.value(QLatin1String("displays")).toArray()) {
        if (v.isObject()) { out.displays.append(ScreenDisplayInfoDto::fromJson(v.toObject())); }
    }
    for (const auto& v : obj.value(QLatin1String("sessions")).toArray()) {
        if (v.isObject()) { out.sessions.append(ScreenSessionSummaryDto::fromJson(v.toObject())); }
    }
    for (const auto& v : obj.value(QLatin1String("roster")).toArray()) {
        if (v.isObject()) { out.roster.append(ScreenRosterEntryDto::fromJson(v.toObject())); }
    }
    if (out.roster.isEmpty() && !out.streams.isEmpty()) {
        for (const auto& st : out.streams) {
            ScreenRosterEntryDto r;
            r.deviceId = st.deviceId;
            r.deviceName = st.deviceName;
            r.role = st.role.isEmpty() ? QStringLiteral("guest") : st.role;
            r.streamId = st.streamId;
            r.inputPolicy = st.inputPolicy;
            r.inputPaused = out.panicMutedGuests && (r.role != QLatin1String("admin"));
            r.isSelf = st.isSelf;
            out.roster.append(std::move(r));
        }
    }
    setIfNonEmpty(out.error, obj, "error");
    setIfNonEmpty(out.code, obj, "code");
    out.reachable = true;
    return out;
}

ScreenStateDto ScreenStateDto::fromJson(const QJsonObject& obj) {
    ScreenStateDto s;
    s.epoch = u32Or(obj, "epoch", 0U);
    s.sessionMode = optString(obj, "sessionMode");
    s.onGameExit = optString(obj, "onGameExit");
    s.cursorSeparate = boolOr(obj, "cursorSeparate", false);
    for (const auto& v : obj.value(QLatin1String("apps")).toArray()) {
        if (v.isObject()) { s.apps.append(ScreenAppDto::fromJson(v.toObject())); }
    }
    const auto appVal = obj.value(QLatin1String("app"));
    if (appVal.isObject()) { s.app = CurrentAppDto::fromJson(appVal.toObject()); }
    const auto videoVal = obj.value(QLatin1String("video"));
    if (videoVal.isObject()) { s.video = ScreenPlaceDto::fromJson(videoVal.toObject()); }
    const auto audioVal = obj.value(QLatin1String("audio"));
    if (audioVal.isObject()) { s.audio = ScreenSoundDto::fromJson(audioVal.toObject()); }
    const auto streamVal = obj.value(QLatin1String("stream"));
    if (streamVal.isObject()) { s.stream = ScreenStreamDto::fromJson(streamVal.toObject()); }
    const auto endedVal = obj.value(QLatin1String("ended"));
    if (endedVal.isObject()) { s.ended = EndedViewingDto::fromJson(endedVal.toObject()); }

    // Live Satellite Protocol v8 emits nested `"multiStream": { maxStreams, maxCastLanes,
    // maxVirtualDisplays, activeVirtualDisplays, panicMutedGuests, streams:[...], displays:[...]
    // }`. Also support flat/boolean form for forward/test compatibility.
    const auto msVal = obj.value(QLatin1String("multiStream"));
    if (msVal.isObject()) {
        const QJsonObject msObj = msVal.toObject();
        s.multiStream = boolOr(msObj, "supported", true);
        ScreenMultiStreamCapacityDto cap = ScreenMultiStreamCapacityDto::fromJson(msObj);
        if (const auto drvVal = msObj.value(QLatin1String("virtualDisplayDriver"));
            drvVal.isObject()) {
            s.virtualDisplayDriver = ScreenVirtualDisplayDriverDto::fromJson(drvVal.toObject());
        }
        for (const auto& v : msObj.value(QLatin1String("displays")).toArray()) {
            if (v.isObject()) { s.displays.append(ScreenDisplayInfoDto::fromJson(v.toObject())); }
        }
        for (const auto& v : msObj.value(QLatin1String("sessions")).toArray()) {
            if (v.isObject()) {
                s.sessions.append(ScreenSessionSummaryDto::fromJson(v.toObject()));
            }
        }
        for (const auto& v : msObj.value(QLatin1String("streams")).toArray()) {
            if (v.isObject()) {
                auto entry = ScreenStreamSummaryDto::fromJson(v.toObject());
                if (s.stream.has_value() && s.stream->id != 0U && entry.numericId == s.stream->id) {
                    entry.isSelf = true;
                }
                s.streams.append(std::move(entry));
            }
        }
        if (cap.activeStreams == 0 && !s.streams.isEmpty()) {
            cap.activeStreams = static_cast<int>(s.streams.size());
        }
        s.otherActiveVideoStreams = cap.otherActiveVideoStreams;
        s.activeViewerCount = cap.activeViewerCount;
        s.activeVideoStreams = cap.activeVideoStreams;
        s.canJoinActiveStream = cap.canJoinActiveStream;
        s.canStartSeparateScreen = cap.canStartSeparateScreen;
        s.canCreateVirtualDisplay = cap.canCreateVirtualDisplay;
        s.hasUnusedPhysicalDisplay = cap.hasUnusedPhysicalDisplay;
        s.separateScreenReason = cap.separateScreenReason;
        s.virtualDisplayUnavailableReason = cap.virtualDisplayUnavailableReason;
        s.myRole = optString(msObj, "callerRole");
        s.capacity = cap;
        for (const auto& v : msObj.value(QLatin1String("roster")).toArray()) {
            if (v.isObject()) { s.roster.append(ScreenRosterEntryDto::fromJson(v.toObject())); }
        }
    } else {
        s.multiStream = boolOr(obj, "multiStream", false);
    }

    if (!s.capacity.has_value()) {
        if (const auto capVal = obj.value(QLatin1String("capacity")); capVal.isObject()) {
            s.capacity = ScreenMultiStreamCapacityDto::fromJson(capVal.toObject());
            if (s.capacity->maxStreams > 1) { s.multiStream = true; }
        }
    }
    if (s.displays.isEmpty()) {
        for (const auto& v : obj.value(QLatin1String("displays")).toArray()) {
            if (v.isObject()) { s.displays.append(ScreenDisplayInfoDto::fromJson(v.toObject())); }
        }
    }
    if (s.streams.isEmpty()) {
        for (const auto& v : obj.value(QLatin1String("streams")).toArray()) {
            if (v.isObject()) { s.streams.append(ScreenStreamSummaryDto::fromJson(v.toObject())); }
        }
    }
    if (s.roster.isEmpty()) {
        for (const auto& v : obj.value(QLatin1String("roster")).toArray()) {
            if (v.isObject()) { s.roster.append(ScreenRosterEntryDto::fromJson(v.toObject())); }
        }
    }
    // Live Satellite exposes active viewers via multiStream.streams rather than a separate
    // top-level roster array; synthesize roster entries from streams when roster is absent.
    if (s.roster.isEmpty() && !s.streams.isEmpty()) {
        const bool panicMuted = s.capacity.has_value() && s.capacity->panicMutedGuests;
        for (const auto& st : s.streams) {
            ScreenRosterEntryDto r;
            r.deviceId = st.deviceId;
            r.deviceName = st.deviceName;
            r.role = st.role;
            r.streamId = st.streamId;
            r.inputPolicy = st.inputPolicy;
            r.inputPaused = panicMuted && (st.role != QLatin1String("admin"));
            r.isSelf = st.isSelf;
            s.roster.append(std::move(r));
        }
    }

    if (s.myRole.isEmpty()) { s.myRole = optString(obj, "callerRole"); }
    if (s.myRole.isEmpty()) { s.myRole = optString(obj, "myRole"); }
    s.myStreamId = idStringOr(obj, "myStreamId");
    s.myInputPolicy = optString(obj, "myInputPolicy");
    // Infer own stream metadata when Satellite identifies our active stream via stream.id.
    if (s.myStreamId.isEmpty() && s.stream.has_value() && s.stream->id != 0U) {
        s.myStreamId = QString::number(s.stream->id);
    }
    for (const auto& st : s.streams) {
        if (st.isSelf || (!s.myStreamId.isEmpty() && st.streamId == s.myStreamId)) {
            if (s.myStreamId.isEmpty()) { s.myStreamId = st.streamId; }
            if (s.myRole.isEmpty()) { s.myRole = st.role; }
            if (s.myInputPolicy.isEmpty()) { s.myInputPolicy = st.inputPolicy; }
            break;
        }
    }
    // Least-privilege default (ERR-WIRE-07, MS-WIN-04): NEVER default missing role to admin.
    if (s.multiStream && s.myRole.isEmpty()) { s.myRole = QStringLiteral("guest"); }
    s.overlayMode = optString(obj, "overlayMode");
    if (s.overlayMode.isEmpty()) { s.overlayMode = optString(obj, "overlay"); }
    setIfNonEmpty(s.error, obj, "error");
    setIfNonEmpty(s.code, obj, "code");
    s.reachable = true;
    return s;
}

CastTargetDto CastTargetDto::fromJson(const QJsonObject& obj) {
    CastTargetDto t;
    t.id = optString(obj, "id");
    t.kind = optString(obj, "kind");
    t.name = optString(obj, "name");
    t.model = optString(obj, "model");
    // Live Satellite emits `"nativeDish": { deviceId, name, online, platform } | null`.
    const QJsonValue ndVal = obj.value(QLatin1String("nativeDish"));
    if (ndVal.isObject()) {
        const QJsonObject ndObj = ndVal.toObject();
        t.nativeDish = true;
        t.deviceId = optString(ndObj, "deviceId");
        t.nativeDishName = optString(ndObj, "name");
        t.nativeDishOnline = boolOr(ndObj, "online", false);
        t.nativeDishPlatform = optString(ndObj, "platform");
    } else if (ndVal.isBool()) {
        t.nativeDish = ndVal.toBool();
    } else {
        t.nativeDish = (t.kind == QLatin1String("dish_tv"));
    }
    t.capabilityTier = optString(obj, "capabilityTier");
    if (t.deviceId.isEmpty()) { t.deviceId = optString(obj, "deviceId"); }
    t.ip = optString(obj, "ip");
    t.port = std::max(0, intOr(obj, "port", 0));
    return t;
}

CastTargetsDto CastTargetsDto::fromJson(const QJsonObject& obj) {
    CastTargetsDto t;
    t.searching = boolOr(obj, "searching", false);
    for (const auto& v : obj.value(QLatin1String("targets")).toArray()) {
        if (v.isObject()) { t.targets.append(CastTargetDto::fromJson(v.toObject())); }
    }
    setIfNonEmpty(t.error, obj, "error");
    setIfNonEmpty(t.code, obj, "code");
    t.reachable = true;
    return t;
}

QJsonObject ViewerVideoDto::toJson() const {
    QJsonArray chromaArr{QStringLiteral("420")};
    if (chroma444) { chromaArr.append(QStringLiteral("444")); }
    return QJsonObject{
        {"codec", codec},   {"maxWidth", maxWidth}, {"maxHeight", maxHeight},
        {"maxFps", maxFps}, {"hdr10", hdr10},       {"chroma", chromaArr},
    };
}

QJsonObject ViewerDisplayDto::toJson() const {
    QJsonObject o{
        {"width", width},
        {"height", height},
        {"refreshHz", refreshHz},
        {"hdr10", hdr10},
    };
    if (refreshRateX100 > 0) { o.insert(QStringLiteral("refreshRateX100"), refreshRateX100); }
    if (hdrCapable) { o.insert(QStringLiteral("hdrCapable"), true); }
    if (maxLuminanceNits > 0) { o.insert(QStringLiteral("maxLuminanceNits"), maxLuminanceNits); }
    return o;
}

QJsonObject ViewerAudioDto::toJson() const {
    QJsonArray codecArr;
    for (const auto& c : codecs) { codecArr.append(c); }
    return QJsonObject{
        {"codecs", codecArr},
        {"maxChannels", maxChannels},
        {"preferredChannels", std::clamp(preferredChannels, 2, 8)},
    };
}

QJsonObject ViewerDto::toJson() const {
    QJsonArray videoArr;
    for (const auto& v : video) { videoArr.append(v.toJson()); }
    QJsonArray aeadArr;
    for (const auto& a : aead) { aeadArr.append(a); }
    QJsonObject o{
        {"port", port},
        {"salt", salt},
        {"video", videoArr},
        {"display", display.toJson()},
        {"audio", audio.toJson()},
        {"aead", aeadArr},
        {"link", link},
        {"liveCodecSwitch", liveCodecSwitch},
        {"liveAudioSwitch", liveAudioSwitch},
    };
    if (cursor) { o.insert(QStringLiteral("cursor"), true); }
    return o;
}

QJsonObject ScreenQuickSettingsPostDto::toJson() const {
    QJsonObject o;
    if (maxWidth.has_value()) { o.insert(QStringLiteral("maxWidth"), *maxWidth); }
    if (maxHeight.has_value()) { o.insert(QStringLiteral("maxHeight"), *maxHeight); }
    if (maxFps.has_value()) { o.insert(QStringLiteral("maxFps"), *maxFps); }
    if (maxBitrateKbps.has_value()) { o.insert(QStringLiteral("maxBitrateKbps"), *maxBitrateKbps); }
    if (hdr.has_value()) {
        // ERR-WIRE-05 / RES-5: Emit canonical "hdr10" | "sdr" | "auto" (never "on" | "off").
        const QString h = hdr->trimmed().toLower();
        const QString canonical =
            (h == QLatin1String("hdr10") || h == QLatin1String("on"))  ? QStringLiteral("hdr10")
            : (h == QLatin1String("sdr") || h == QLatin1String("off")) ? QStringLiteral("sdr")
                                                                       : QStringLiteral("auto");
        o.insert(QStringLiteral("hdr"), canonical);
    }
    if (codec.has_value()) { o.insert(QStringLiteral("codec"), *codec); }
    if (chroma.has_value()) { o.insert(QStringLiteral("chroma"), *chroma); }
    if (audioChannels.has_value()) { o.insert(QStringLiteral("audioChannels"), *audioChannels); }
    if (pacingMode.has_value()) { o.insert(QStringLiteral("pacingMode"), *pacingMode); }
    if (displayStrategy.has_value()) {
        o.insert(QStringLiteral("displayStrategy"), *displayStrategy);
    }
    if (soundStrategy.has_value()) { o.insert(QStringLiteral("soundStrategy"), *soundStrategy); }
    if (sessionMode.has_value()) { o.insert(QStringLiteral("sessionMode"), *sessionMode); }
    return o;
}

QJsonObject ScreenPostDto::toJson() const {
    QJsonObject o;
    if (app.has_value()) { o.insert(QStringLiteral("app"), *app); }
    if (video.has_value()) { o.insert(QStringLiteral("video"), *video); }
    if (audio.has_value()) { o.insert(QStringLiteral("audio"), *audio); }
    if (keep.has_value()) { o.insert(QStringLiteral("keep"), static_cast<qint64>(*keep)); }
    if (viewer.has_value()) { o.insert(QStringLiteral("viewer"), viewer->toJson()); }
    if (sessionMode.has_value()) { o.insert(QStringLiteral("sessionMode"), *sessionMode); }
    if (quickSettings.has_value() && !quickSettings->isEmpty()) {
        o.insert(QStringLiteral("quickSettings"), quickSettings->toJson());
    }
    return o;
}

QJsonObject ScreenStreamCreateDto::toJson() const {
    // Live Satellite schema (`screen_json.cpp:parseCreateStreamRequest`):
    // { takeOver, app, target, displaySource: { mode, displayId, width, height, refreshHz, hdr10 },
    //   audio: { route, source, soundStrategy }, inputPolicy, viewer, sessionMode, quickSettings }.
    QJsonObject o;
    const QString mappedMode = mode.isEmpty() ? QString() : mapDisplayRequestMode(mode);
    const bool isAttach = (mappedMode == QLatin1String("attach"));
    if (mode == QLatin1String("takeover")) { o.insert(QStringLiteral("takeOver"), true); }
    // ERR-WIRE-08 / MS-WIN-04: On mode "attach" (Join), MUST omit `app`.
    if (!isAttach && app.has_value() && !app->isEmpty()) { o.insert(QStringLiteral("app"), *app); }
    if (castTarget.has_value() && !castTarget->isEmpty()) {
        o.insert(QStringLiteral("target"), *castTarget);
    }

    QJsonObject ds;
    if (!mappedMode.isEmpty()) { ds.insert(QStringLiteral("mode"), mappedMode); }
    if (displayId.has_value() && !displayId->isEmpty()) {
        ds.insert(QStringLiteral("displayId"), *displayId);
    }
    if (mappedMode == QLatin1String("create_virtual")) {
        if (virtualWidth.has_value() && *virtualWidth > 0) {
            ds.insert(QStringLiteral("width"), *virtualWidth);
        }
        if (virtualHeight.has_value() && *virtualHeight > 0) {
            ds.insert(QStringLiteral("height"), *virtualHeight);
        }
        if (virtualRefreshHz.has_value() && *virtualRefreshHz > 0) {
            ds.insert(QStringLiteral("refreshHz"), *virtualRefreshHz);
        }
        if (virtualHdr10.has_value()) { ds.insert(QStringLiteral("hdr10"), *virtualHdr10); }
    }
    if (!ds.isEmpty()) { o.insert(QStringLiteral("displaySource"), ds); }

    QJsonObject au;
    if (audioRoute.has_value() && !audioRoute->isEmpty()) {
        au.insert(QStringLiteral("route"), *audioRoute);
    }
    if (audioSource.has_value() && !audioSource->isEmpty()) {
        au.insert(QStringLiteral("source"), *audioSource);
    }
    if (quickSettings.has_value() && quickSettings->soundStrategy.has_value() &&
        !quickSettings->soundStrategy->isEmpty()) {
        au.insert(QStringLiteral("soundStrategy"), *quickSettings->soundStrategy);
    }
    if (!au.isEmpty()) { o.insert(QStringLiteral("audio"), au); }

    if (inputPolicy.has_value() && !inputPolicy->isEmpty()) {
        o.insert(QStringLiteral("inputPolicy"), *inputPolicy);
    }
    if (sessionMode.has_value() && !sessionMode->isEmpty()) {
        o.insert(QStringLiteral("sessionMode"), *sessionMode);
    }
    if (viewer.has_value()) { o.insert(QStringLiteral("viewer"), viewer->toJson()); }
    if (quickSettings.has_value() && !quickSettings->isEmpty()) {
        o.insert(QStringLiteral("quickSettings"), quickSettings->toJson());
    }
    return o;
}

QJsonObject ScreenStreamPatchDto::toJson() const {
    // Live Satellite schema (`screen_json.cpp:parsePatchStreamRequest`):
    // { displaySource: { mode, displayId }, audio: { route, source, soundStrategy },
    //   sessionMode, quickSettings }.
    QJsonObject o;
    QJsonObject ds;
    if (displayMode.has_value() && !displayMode->isEmpty()) {
        ds.insert(QStringLiteral("mode"), mapDisplayRequestMode(*displayMode));
    }
    if (displayId.has_value() && !displayId->isEmpty()) {
        ds.insert(QStringLiteral("displayId"), *displayId);
    }
    if (!ds.isEmpty()) { o.insert(QStringLiteral("displaySource"), ds); }

    QJsonObject au;
    if (audioRoute.has_value() && !audioRoute->isEmpty()) {
        au.insert(QStringLiteral("route"), *audioRoute);
    }
    if (audioSource.has_value() && !audioSource->isEmpty()) {
        au.insert(QStringLiteral("source"), *audioSource);
    }
    if (quickSettings.has_value() && quickSettings->soundStrategy.has_value() &&
        !quickSettings->soundStrategy->isEmpty()) {
        au.insert(QStringLiteral("soundStrategy"), *quickSettings->soundStrategy);
    }
    if (!au.isEmpty()) { o.insert(QStringLiteral("audio"), au); }

    if (sessionMode.has_value() && !sessionMode->isEmpty()) {
        o.insert(QStringLiteral("sessionMode"), *sessionMode);
    }
    if (viewer.has_value()) { o.insert(QStringLiteral("viewer"), viewer->toJson()); }
    if (quickSettings.has_value() && !quickSettings->isEmpty()) {
        o.insert(QStringLiteral("quickSettings"), quickSettings->toJson());
    }
    return o;
}

ScreenStreamResponseDto ScreenStreamResponseDto::fromJson(const QJsonObject& obj) {
    // ERR-WIRE-05: Decode all 13 canonical 201 Created / 200 OK fields:
    // ok, stream, port, salt (32-hex String), viewerTag (16-hex String), aead,
    // reportEveryFrames, maxFrameBytes, audioChannels, capturedChannels,
    // fastPath (int 1|2|3 with bool fallback), displayId, inputPolicy.
    ScreenStreamResponseDto r;
    r.streamId = idStringOr(obj, "streamId");
    const QJsonValue fpVal = obj.value(QLatin1String("fastPath"));
    if (fpVal.isDouble()) {
        r.fastPath = std::max(0, static_cast<int>(fpVal.toDouble()));
    } else if (fpVal.isBool()) {
        r.fastPath = fpVal.toBool() ? 1 : 0;
    }
    r.audioChannels = std::max(0, intOr(obj, "audioChannels", 0));
    r.capturedChannels = std::max(0, intOr(obj, "capturedChannels", 0));
    r.displayId = optString(obj, "displayId");
    r.inputPolicy = optString(obj, "inputPolicy");
    r.fallbackAttachDisplayId = optString(obj, "fallbackAttachDisplayId");
    r.installedVersion = optString(obj, "installedVersion");
    r.bundledVersion = optString(obj, "bundledVersion");

    if (const auto stVal = obj.value(QLatin1String("stream")); stVal.isObject()) {
        const QJsonObject stObj = stVal.toObject();
        r.streamEntry = ScreenStreamSummaryDto::fromJson(stObj);
        if (r.streamId.isEmpty() && !r.streamEntry->streamId.isEmpty()) {
            r.streamId = r.streamEntry->streamId;
        }
        ScreenStreamDto st = ScreenStreamDto::fromJson(stObj);
        if (st.id == 0U && r.streamEntry->numericId != 0U) { st.id = r.streamEntry->numericId; }
        if (obj.contains(QLatin1String("port"))) { st.port = intOr(obj, "port", st.port); }
        if (st.salt.isEmpty()) { st.salt = optString(obj, "salt"); }
        if (st.viewerTag.isEmpty()) { st.viewerTag = optString(obj, "viewerTag"); }
        if (st.aead.isEmpty()) { st.aead = optString(obj, "aead"); }
        if (obj.contains(QLatin1String("reportEveryFrames"))) {
            st.reportEveryFrames =
                std::max(1, intOr(obj, "reportEveryFrames", st.reportEveryFrames));
        }
        if (obj.contains(QLatin1String("maxFrameBytes"))) {
            st.maxFrameBytes = u32Or(obj, "maxFrameBytes", st.maxFrameBytes);
        }
        if (r.audioChannels > 0) {
            if (!st.audio.has_value()) { st.audio = StreamAudioDto{}; }
            st.audio->channels = r.audioChannels;
            if (r.capturedChannels > 0) { st.audio->capturedChannels = r.capturedChannels; }
        }
        if (r.displayId.isEmpty() && !r.streamEntry->displayId.isEmpty()) {
            r.displayId = r.streamEntry->displayId;
        }
        if (r.inputPolicy.isEmpty() && !r.streamEntry->inputPolicy.isEmpty()) {
            r.inputPolicy = r.streamEntry->inputPolicy;
        }
        r.stream = std::move(st);
        if (r.streamId.isEmpty() && r.stream->id != 0U) {
            r.streamId = QString::number(r.stream->id);
        }
    }
    if (const auto scrVal = obj.value(QLatin1String("screen")); scrVal.isObject()) {
        r.screen = ScreenStateDto::fromJson(scrVal.toObject());
    } else if (obj.contains(QLatin1String("video")) &&
               obj.value(QLatin1String("video")).isObject() &&
               obj.contains(QLatin1String("audio"))) {
        r.screen = ScreenStateDto::fromJson(obj);
    }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

QJsonObject ScreenOverlayPostDto::toJson() const {
    // Live Satellite (`screen_json.cpp:parseOverlayRequest`) reads `"overlay"`.
    QJsonObject o{{"overlay", mode}};
    if (target.has_value() && !target->isEmpty()) { o.insert(QStringLiteral("target"), *target); }
    return o;
}

QString legacyAudioRouteToV8(const QString& legacyRoute) {
    const QString lower = legacyRoute.trimmed().toLower();
    if (lower == QLatin1String("picture") || lower == QLatin1String("with_stream")) {
        return QStringLiteral("with_stream");
    }
    if (lower == QLatin1String("device") || lower == QLatin1String("self") ||
        lower == QLatin1String("device_only")) {
        return QStringLiteral("device_only");
    }
    if (lower == QLatin1String("pc_only")) { return QStringLiteral("pc_only"); }
    if (lower == QLatin1String("both")) { return QStringLiteral("both"); }
    return QStringLiteral("off");
}

QString v8AudioRouteToLegacy(const QString& v8Route) {
    const QString lower = v8Route.trimmed().toLower();
    if (lower == QLatin1String("with_stream") || lower == QLatin1String("both") ||
        lower == QLatin1String("picture")) {
        return QStringLiteral("picture");
    }
    if (lower == QLatin1String("device_only") || lower == QLatin1String("device") ||
        lower == QLatin1String("self")) {
        return QStringLiteral("device");
    }
    return QStringLiteral("none");
}

QString inputPolicyDisplayLabel(const QString& policy) {
    const QString lower = policy.trimmed().toLower();
    if (lower == QLatin1String("interactive")) {
        return QCoreApplication::translate("dish::models::InputPolicy", "Interactive");
    }
    if (lower == QLatin1String("gamepad_only")) {
        return QCoreApplication::translate("dish::models::InputPolicy", "Gamepad only");
    }
    if (lower == QLatin1String("view_only")) {
        return QCoreApplication::translate("dish::models::InputPolicy", "View only");
    }
    return QCoreApplication::translate("dish::models::InputPolicy", "View only");
}

QJsonObject RememberedScreenGrant::toJson() const {
    QJsonArray appArr;
    for (const auto& a : apps) { appArr.append(a.toJson()); }
    return QJsonObject{
        {"id", id},
        {"granted", granted},
        {"apps", appArr},
    };
}

RememberedScreenGrant RememberedScreenGrant::fromJson(const QJsonObject& obj) {
    RememberedScreenGrant g;
    g.id = optString(obj, "id");
    g.granted = boolOr(obj, "granted", false);
    for (const auto& v : obj.value(QLatin1String("apps")).toArray()) {
        if (v.isObject()) { g.apps.append(ScreenAppDto::fromJson(v.toObject())); }
    }
    return g;
}

} // namespace dish::models
