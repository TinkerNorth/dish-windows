// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/diagnostics/DiagnosticsBundleJson.h"

#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/HostIdentity.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/model/Protocol.h"
#include "source/system/DiagnosticsHandoff.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dish::source {

namespace {

using namespace dish::composer;

constexpr int kBundleVersion = 1;
constexpr const char* kFlavor = "github";
constexpr int kWordDigits = 4;
constexpr int kLongDigits = 8;
constexpr int kByteDigits = 2;

QString qs(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QJsonValue orNullText(const std::string& text) {
    return text.empty() ? QJsonValue::Null : QJsonValue(qs(text));
}

QJsonValue orNullOpt(const std::optional<std::string>& text) {
    return text.has_value() ? QJsonValue(qs(*text)) : QJsonValue::Null;
}

QJsonValue orNullOpt(const std::optional<int>& v) {
    return v.has_value() ? QJsonValue(*v) : QJsonValue::Null;
}

QJsonValue orNullOpt(const std::optional<bool>& v) {
    return v.has_value() ? QJsonValue(*v) : QJsonValue::Null;
}

QJsonValue roundMs(double v) {
    if (!std::isfinite(v)) { return QJsonValue::Null; }
    const double r = std::round(v * 1000.0) / 1000.0;
    return r == 0.0 ? 0.0 : r;
}

QString hexText(std::uint64_t value, int digits) {
    return QString::number(value, 16).rightJustified(digits, QLatin1Char('0'));
}

bool isWordByte(char ch) {
    const auto byte = static_cast<unsigned char>(ch);
    return std::isalnum(byte) != 0 || byte >= 0x80;
}

bool isDigit(char ch) { return ch >= '0' && ch <= '9'; }

bool standsAlone(std::string_view text, std::size_t at, std::size_t end, std::string_view name) {
    const bool startsWithAWord = isWordByte(name.front());
    const bool endsWithAWord = isWordByte(name.back());
    const bool wordBefore = at > 0 && isWordByte(text[at - 1]);
    const bool numberBefore =
        at > 1 && text[at - 1] == '.' && isDigit(text[at - 2]) && isDigit(name.front());
    const bool wordAfter = end < text.size() && isWordByte(text[end]);
    const bool numberAfter =
        end + 1 < text.size() && text[end] == '.' && isDigit(text[end + 1]) && isDigit(name.back());
    return (!startsWithAWord || (!wordBefore && !numberBefore)) &&
           (!endsWithAWord || (!wordAfter && !numberAfter));
}

class HostAliases {
  public:
    HostAliases(const std::vector<std::string>& labels, const std::vector<std::string>& addresses)
        : listed_(std::max(labels.size(), addresses.size())) {
        addNames(labels);
        addNames(addresses);
        std::stable_sort(names_.begin(), names_.end(), [](const Name& a, const Name& b) {
            return a.text.size() > b.text.size();
        });
    }

    std::string aliasFor(const std::string& name) {
        const auto listed = std::find_if(names_.begin(), names_.end(),
                                         [&name](const Name& n) { return n.text == name; });
        if (listed != names_.end()) { return hostAlias(listed->host); }
        const auto seen = std::find(unlisted_.begin(), unlisted_.end(), name);
        const auto offset = static_cast<std::size_t>(std::distance(unlisted_.begin(), seen));
        if (seen == unlisted_.end()) { unlisted_.push_back(name); }
        return hostAlias(listed_ + offset);
    }

    std::string scrubbed(std::string_view text) const {
        std::string out;
        std::size_t at = 0;
        while (at < text.size()) {
            const Name* found = nameAt(text, at);
            if (found == nullptr) {
                out.push_back(text[at++]);
                continue;
            }
            out += hostAlias(found->host);
            at += found->text.size();
        }
        return out;
    }

  private:
    struct Name {
        std::string text;
        std::size_t host = 0;
    };

    void addNames(const std::vector<std::string>& texts) {
        for (std::size_t host = 0; host < texts.size(); ++host) {
            if (!texts[host].empty()) { names_.push_back(Name{texts[host], host}); }
        }
    }

    const Name* nameAt(std::string_view text, std::size_t at) const {
        for (const Name& name : names_) {
            const std::size_t end = at + name.text.size();
            if (text.compare(at, name.text.size(), name.text) == 0 &&
                standsAlone(text, at, end, name.text)) {
                return &name;
            }
        }
        return nullptr;
    }

    std::size_t listed_ = 0;
    std::vector<Name> names_;
    std::vector<std::string> unlisted_;
};

QJsonArray interfacesArray(const std::vector<diagnostics::UsbInterface>& interfaces) {
    QJsonArray out;
    for (const diagnostics::UsbInterface& intf : interfaces) {
        QJsonArray endpoints;
        for (const diagnostics::UsbEndpoint& ep : intf.endpoints) {
            endpoints.append(QJsonObject{
                {QStringLiteral("address"), qs(diagnostics::hexOf(&ep.address, 1))},
                {QStringLiteral("type"), qs(diagnostics::endpointTypeToken(ep.type))},
                {QStringLiteral("maxPacketSize"), static_cast<int>(ep.maxPacketSize)},
                {QStringLiteral("interval"), static_cast<int>(ep.interval)},
            });
        }
        out.append(QJsonObject{
            {QStringLiteral("number"), static_cast<int>(intf.number)},
            {QStringLiteral("alternate"), static_cast<int>(intf.alternate)},
            {QStringLiteral("class"), qs(diagnostics::hexOf(&intf.interfaceClass, 1))},
            {QStringLiteral("subclass"), qs(diagnostics::hexOf(&intf.subclass, 1))},
            {QStringLiteral("protocol"), qs(diagnostics::hexOf(&intf.protocol, 1))},
            {QStringLiteral("endpoints"), std::move(endpoints)},
        });
    }
    return out;
}

QJsonObject captureObject(const diagnostics::UsbHardwareFacts& hardware,
                          const std::vector<diagnostics::RestReport>& reports) {
    const auto hexOrNull = [](const diagnostics::DescriptorBytes& b) -> QJsonValue {
        return b.empty() ? QJsonValue::Null : QJsonValue(qs(diagnostics::hexOf(b)));
    };
    QJsonArray reportDescs;
    if (hardware.reportDescriptor.has_value()) {
        const auto& d = *hardware.reportDescriptor;
        reportDescs.append(QJsonObject{
            {QStringLiteral("interface"), d.interfaceNumber},
            {QStringLiteral("hex"), qs(diagnostics::hexOf(d.bytes))},
            {QStringLiteral("source"), qs(diagnostics::descriptorSourceToken(d.source))},
        });
    }
    QJsonArray restReports;
    for (const auto& r : reports) {
        restReports.append(QJsonObject{
            {QStringLiteral("atMs"), static_cast<qint64>(r.atMs)},
            {QStringLiteral("hex"), qs(diagnostics::hexOf(r.bytes))},
        });
    }
    return QJsonObject{
        {QStringLiteral("format"), qs(diagnostics::kCaptureFormat)},
        {QStringLiteral("device"), hexOrNull(hardware.raw.device)},
        {QStringLiteral("configuration"), hexOrNull(hardware.raw.configuration)},
        {QStringLiteral("strings"),
         QJsonObject{{QStringLiteral("manufacturer"), orNullOpt(hardware.strings.manufacturer)},
                     {QStringLiteral("product"), orNullOpt(hardware.strings.product)}}},
        {QStringLiteral("hidReportDescriptors"), std::move(reportDescs)},
        {QStringLiteral("restReports"), std::move(restReports)},
    };
}

QJsonValue lastWriteJson(const std::optional<diagnostics::WriteVerdict>& verdict) {
    if (!verdict.has_value()) { return QJsonValue::Null; }
    return QJsonObject{
        {QStringLiteral("route"), qs(diagnostics::writeRouteToken(verdict->route))},
        {QStringLiteral("reportId"), qs(diagnostics::reportIdText(verdict->reportId))},
        {QStringLiteral("ok"), verdict->ok},
        {QStringLiteral("err"), orNullText(diagnostics::osErrorName(verdict->osError))},
        {QStringLiteral("atMs"), static_cast<qint64>(verdict->atMs)},
    };
}

using LastValueFn = QJsonObject (*)(std::uint64_t);

QJsonObject laneJson(const BundleLane& lane, LastValueFn lastValue) {
    QJsonValue last = QJsonValue::Null;
    if (lane.sample.lastAtMs > 0) {
        QJsonObject obj = lastValue(lane.sample.last);
        obj.insert(QStringLiteral("atMs"), static_cast<qint64>(lane.sample.lastAtMs));
        last = std::move(obj);
    }
    return QJsonObject{
        {QStringLiteral("count"), static_cast<qint64>(lane.sample.count)},
        {QStringLiteral("target"), qs(lane.target)},
        {QStringLiteral("last"), std::move(last)},
    };
}

QJsonValue voiceJson(const std::optional<BundleVoice>& voice) {
    if (!voice.has_value()) { return QJsonValue::Null; }
    const bool open = voice->state == diagnostics::VoiceState::Open;
    return QJsonObject{
        {QStringLiteral("voice"), qs(diagnostics::voiceStateToken(voice->state))},
        {QStringLiteral("device"),
         open && voice->onPad ? QJsonValue(QStringLiteral("pad")) : QJsonValue::Null},
        {QStringLiteral("frames"), QJsonValue::Null},
    };
}

QJsonObject controllerJson(const BundleController& c) {
    const auto& hw = c.hardware;
    QJsonValue endpoints = QJsonValue::Null;
    if (hw.endpointsRead) {
        endpoints = QJsonObject{
            {QStringLiteral("in"), hw.endpointIn.has_value()
                                       ? QJsonValue(hexText(*hw.endpointIn, kByteDigits))
                                       : QJsonValue::Null},
            {QStringLiteral("out"), hw.endpointOut.has_value()
                                        ? QJsonValue(hexText(*hw.endpointOut, kByteDigits))
                                        : QJsonValue::Null},
        };
    }
    QJsonObject hardware{
        {QStringLiteral("vid"), qs(controllerdb::hexWordText(hw.vendorId))},
        {QStringLiteral("pid"), qs(controllerdb::hexWordText(hw.productId))},
        {QStringLiteral("bcdDevice"), hw.bcdDevice.has_value()
                                          ? QJsonValue(qs(diagnostics::bcdText(*hw.bcdDevice)))
                                          : QJsonValue::Null},
        {QStringLiteral("product"), orNullText(hw.product)},
        {QStringLiteral("manufacturer"), orNullText(hw.manufacturer)},
        {QStringLiteral("interfaces"), hw.interfaces.has_value()
                                           ? QJsonValue(interfacesArray(*hw.interfaces))
                                           : QJsonValue::Null},
        {QStringLiteral("endpoints"), std::move(endpoints)},
        {QStringLiteral("descriptorSha256"), orNullOpt(hw.descriptorSha256)},
        {QStringLiteral("firmware"), QJsonValue::Null},
        {QStringLiteral("inputReportBytes"), orNullOpt(hw.inputReportBytes)},
        {QStringLiteral("outputReportBytes"), orNullOpt(hw.outputReportBytes)},
    };
    QJsonArray mismatches;
    for (const auto& m : c.expectMismatch) { mismatches.append(qs(m)); }
    QJsonArray outcomes;
    for (const auto& o : c.outcomes) {
        outcomes.append(QJsonObject{{QStringLiteral("test"), qs(o.test)},
                                    {QStringLiteral("result"), qs(o.result)},
                                    {QStringLiteral("atMs"), static_cast<qint64>(o.atMs)}});
    }
    QJsonValue captureVal = QJsonValue::Null;
    if (c.capture.has_value()) {
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(*c.capture));
        if (doc.isObject()) { captureVal = doc.object(); }
    }
    QJsonValue inputVal = QJsonValue::Null;
    if (c.input.has_value()) {
        QJsonValue last = QJsonValue::Null;
        if (c.input->last.has_value()) {
            const auto& s = *c.input->last;
            last = QJsonObject{{QStringLiteral("buttons"), hexText(s.buttons, kWordDigits)},
                               {QStringLiteral("lx"), static_cast<int>(s.lx)},
                               {QStringLiteral("ly"), static_cast<int>(s.ly)},
                               {QStringLiteral("rx"), static_cast<int>(s.rx)},
                               {QStringLiteral("ry"), static_cast<int>(s.ry)},
                               {QStringLiteral("lt"), static_cast<int>(s.lt)},
                               {QStringLiteral("rt"), static_cast<int>(s.rt)},
                               {QStringLiteral("ext"), hexText(s.ext, kLongDigits)}};
        }
        inputVal = QJsonObject{{QStringLiteral("frames"), static_cast<qint64>(c.input->frames)},
                               {QStringLiteral("rateHz"), c.input->rateHz},
                               {QStringLiteral("last"), std::move(last)}};
    }
    QJsonValue outputVal = QJsonValue::Null;
    if (c.output.has_value()) {
        const auto& o = *c.output;
        QJsonObject rumble = laneJson(o.rumble, [](std::uint64_t p) {
            return QJsonObject{
                {QStringLiteral("strong"), static_cast<int>(diagnostics::rumbleStrongOf(p))},
                {QStringLiteral("weak"), static_cast<int>(diagnostics::rumbleWeakOf(p))}};
        });
        rumble.insert(QStringLiteral("lastWrite"), lastWriteJson(c.lastWrite));
        outputVal = QJsonObject{
            {QStringLiteral("rumble"), std::move(rumble)},
            {QStringLiteral("triggerRumble"), QJsonValue::Null},
            {QStringLiteral("lightbar"),
             laneJson(o.lightbar,
                      [](std::uint64_t p) {
                          return QJsonObject{
                              {QStringLiteral("r"), static_cast<int>(diagnostics::rgbRedOf(p))},
                              {QStringLiteral("g"), static_cast<int>(diagnostics::rgbGreenOf(p))},
                              {QStringLiteral("b"), static_cast<int>(diagnostics::rgbBlueOf(p))}};
                      })},
            {QStringLiteral("playerLeds"),
             laneJson(o.playerLeds,
                      [](std::uint64_t p) {
                          return QJsonObject{{QStringLiteral("mask"), hexText(p, kByteDigits)}};
                      })},
            {QStringLiteral("triggerEffects"),
             laneJson(o.triggerEffects, [](std::uint64_t) { return QJsonObject{}; })},
            {QStringLiteral("micLed"), laneJson(o.micLed,
                                                [](std::uint64_t p) {
                                                    return QJsonObject{{QStringLiteral("state"),
                                                                        static_cast<qint64>(p)}};
                                                })},
            {QStringLiteral("speaker"), voiceJson(o.speaker)},
            {QStringLiteral("haptics"), voiceJson(o.haptics)},
        };
    }
    QJsonValue btVal = QJsonValue::Null;
    if (c.bluetooth.has_value()) {
        btVal = QJsonObject{
            {QStringLiteral("profile"), qs(c.bluetooth->profile)},
            {QStringLiteral("transportLayer"), orNullText(c.bluetooth->transportLayer)}};
    }
    return QJsonObject{
        {QStringLiteral("record"), orNullOpt(c.record)},
        {QStringLiteral("verification"), orNullOpt(c.verification)},
        {QStringLiteral("transport"), qs(c.transport)},
        {QStringLiteral("path"), qs(c.path)},
        {QStringLiteral("hardware"), std::move(hardware)},
        {QStringLiteral("expectMismatch"), std::move(mismatches)},
        {QStringLiteral("lastFeedback"), QJsonValue::Null},
        {QStringLiteral("lastWrite"), lastWriteJson(c.lastWrite)},
        {QStringLiteral("outcomes"), std::move(outcomes)},
        {QStringLiteral("capture"), std::move(captureVal)},
        {QStringLiteral("input"), std::move(inputVal)},
        {QStringLiteral("output"), std::move(outputVal)},
        {QStringLiteral("bluetooth"), std::move(btVal)},
    };
}

template <typename Kind, std::size_t N>
QJsonObject wireCountsJson(const std::array<diagnostics::WireKindRow<Kind>, N>& rows,
                           const std::array<std::uint64_t, N>& counts) {
    QJsonObject out;
    for (std::size_t i = 0; i < N; ++i) {
        out.insert(qs(rows[i].token), static_cast<qint64>(counts[i]));
    }
    return out;
}

QJsonValue scrubbedJson(const QJsonValue& value, const HostAliases& aliases) {
    if (value.isString()) { return qs(aliases.scrubbed(value.toString().toStdString())); }
    if (value.isArray()) {
        QJsonArray out;
        for (const auto& item : value.toArray()) { out.append(scrubbedJson(item, aliases)); }
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject obj = value.toObject();
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            out.insert(qs(aliases.scrubbed(it.key().toStdString())),
                       scrubbedJson(it.value(), aliases));
        }
        return out;
    }
    return value;
}

QJsonValue sessionJson(const std::optional<BundleSession>& session) {
    if (!session.has_value()) { return QJsonValue::Null; }
    QJsonArray slotsArr;
    for (const auto& s : session->controllerSlots) {
        slotsArr.append(QJsonObject{{QStringLiteral("index"), orNullOpt(s.index)},
                                    {QStringLiteral("record"), orNullOpt(s.record)},
                                    {QStringLiteral("requestedType"), orNullOpt(s.requestedType)},
                                    {QStringLiteral("appliedType"), orNullOpt(s.appliedType)},
                                    {QStringLiteral("backend"), orNullOpt(s.backend)},
                                    {QStringLiteral("result"), orNullOpt(s.result)},
                                    {QStringLiteral("touchpadMode"), orNullOpt(s.touchpadMode)}});
    }
    QJsonValue ack = QJsonValue::Null;
    if (session->ack.has_value()) {
        ack = QJsonObject{
            {QStringLiteral("backendAvailable"), session->ack->backendAvailable},
            {QStringLiteral("activeControllers"), session->ack->activeControllers},
            {QStringLiteral("epoch"), session->ack->epoch},
            {QStringLiteral("activeBitmap"), hexText(session->ack->activeBitmap, kWordDigits)}};
    }
    QJsonValue rtt = QJsonValue::Null;
    if (session->rtt.has_value()) {
        rtt = QJsonObject{{QStringLiteral("p50Ms"), roundMs(session->rtt->p50Ms)},
                          {QStringLiteral("p99Ms"), roundMs(session->rtt->p99Ms)},
                          {QStringLiteral("samples"), session->rtt->samples}};
    }
    return QJsonObject{
        {QStringLiteral("slots"), std::move(slotsArr)},
        {QStringLiteral("ack"), std::move(ack)},
        {QStringLiteral("rtt"), std::move(rtt)},
        {QStringLiteral("sent"),
         session->wire.has_value()
             ? QJsonValue(wireCountsJson(diagnostics::kSentKinds, session->wire->sent))
             : QJsonValue::Null},
        {QStringLiteral("received"),
         session->wire.has_value()
             ? QJsonValue(wireCountsJson(diagnostics::kReceivedKinds, session->wire->received))
             : QJsonValue::Null},
    };
}

QJsonObject hostJson(const BundleHost& host, std::size_t index, const HostAliases& aliases) {
    QJsonValue snapshot = QJsonValue::Null;
    if (host.moonlight.has_value()) {
        snapshot =
            QJsonObject{{QStringLiteral("format"), qs(diagnostics::kMoonlightSnapshotFormat)},
                        {QStringLiteral("appVersion"), orNullOpt(host.moonlight->appVersion)},
                        {QStringLiteral("state"), orNullOpt(host.moonlight->state)},
                        {QStringLiteral("pairStatus"), orNullOpt(host.moonlight->pairStatus)}};
    } else if (host.hostSnapshot.has_value()) {
        const QJsonDocument doc =
            QJsonDocument::fromJson(QByteArray::fromStdString(*host.hostSnapshot));
        if (doc.isObject()) { snapshot = scrubbedJson(doc.object(), aliases); }
    } else if (host.capabilities.has_value()) {
        const auto& caps = *host.capabilities;
        QJsonArray backends;
        for (const auto& b : caps.backends) {
            backends.append(QJsonObject{{QStringLiteral("id"), qs(b.id)},
                                        {QStringLiteral("supported"), b.supported},
                                        {QStringLiteral("available"), b.available},
                                        {QStringLiteral("audio"), b.audio}});
        }
        QJsonValue audio = QJsonValue::Null;
        if (caps.controllerAudio.has_value()) {
            audio = QJsonObject{{QStringLiteral("enabled"), caps.controllerAudio->enabled},
                                {QStringLiteral("mic"), caps.controllerAudio->mic},
                                {QStringLiteral("speaker"), caps.controllerAudio->speaker},
                                {QStringLiteral("hapticAudio"), caps.controllerAudio->hapticAudio}};
        }
        snapshot = QJsonObject{
            {QStringLiteral("format"), qs(diagnostics::kCapabilitiesSnapshotFormat)},
            {QStringLiteral("serverVersion"), orNullText(caps.serverVersion)},
            {QStringLiteral("protocol"), QJsonArray{proto::kProtocolVersionMin, caps.protocol}},
            {QStringLiteral("backends"), std::move(backends)},
            {QStringLiteral("controllerAudio"), std::move(audio)},
            {QStringLiteral("catalogVersion"), orNullOpt(caps.catalogVersion)}};
    }
    QJsonValue version = QJsonValue::Null;
    if (host.version.has_value()) {
        version = qs(*host.version);
    } else if (host.capabilities.has_value()) {
        version = orNullText(host.capabilities->serverVersion);
    }
    const auto err = diagnostics::snapshotErrorToken(host.snapshotError);
    return QJsonObject{
        {QStringLiteral("alias"), qs(hostAlias(index))},
        {QStringLiteral("kind"), qs(host.kind)},
        {QStringLiteral("version"), std::move(version)},
        {QStringLiteral("protocol"),
         host.protocol > 0 ? QJsonValue(host.protocol) : QJsonValue::Null},
        {QStringLiteral("link"), qs(host.link)},
        {QStringLiteral("grants"),
         host.grantsKnown
             ? QJsonValue(QJsonObject{{QStringLiteral("mic"), host.mic},
                                      {QStringLiteral("speaker"), host.speaker},
                                      {QStringLiteral("hapticAudio"), host.hapticAudio}})
             : QJsonValue::Null},
        {QStringLiteral("session"), sessionJson(host.session)},
        {QStringLiteral("snapshot"), std::move(snapshot)},
        {QStringLiteral("snapshotError"),
         err.has_value() ? QJsonValue(qs(*err)) : QJsonValue::Null},
    };
}

} // namespace

std::string interfacesJsonString(const std::vector<diagnostics::UsbInterface>& interfaces) {
    return QJsonDocument(interfacesArray(interfaces)).toJson(QJsonDocument::Compact).toStdString();
}

std::string captureJsonString(const diagnostics::UsbHardwareFacts& hardware,
                              const std::vector<diagnostics::RestReport>& reports) {
    return QJsonDocument(captureObject(hardware, reports))
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

std::string buildDiagnosticsBundle(const BundleFacts& facts) {
    HostAliases aliases(facts.hostLabels, facts.hostAddresses);
    QJsonValue battery = QJsonValue::Null;
    if (facts.power.battery.has_value()) {
        battery = QJsonObject{{QStringLiteral("level"), orNullOpt(facts.power.battery->level)},
                              {QStringLiteral("charging"), facts.power.battery->charging}};
    }
    QJsonArray controllers;
    for (const auto& c : facts.controllers) { controllers.append(controllerJson(c)); }
    QJsonArray hosts;
    for (std::size_t i = 0; i < facts.hosts.size(); ++i) {
        hosts.append(hostJson(facts.hosts[i], i, aliases));
    }
    QJsonArray logArr;
    for (const auto& ev : facts.log) {
        std::string msg =
            ev.subjectIsHost ? aliases.aliasFor(ev.subject) : aliases.scrubbed(ev.subject);
        for (const auto& d : ev.details) {
            if (!d.empty()) {
                msg += ' ';
                msg += aliases.scrubbed(d);
            }
        }
        if (!ev.host.empty()) {
            msg += ' ';
            msg += aliases.aliasFor(ev.host);
        }
        logArr.append(QJsonObject{{QStringLiteral("atMs"), static_cast<qint64>(ev.atMs)},
                                  {QStringLiteral("tag"), qs(ev.kind)},
                                  {QStringLiteral("message"), qs(msg)}});
    }
    QJsonObject bundle{
        {QStringLiteral("bundle"), kBundleVersion},
        {QStringLiteral("createdAt"), qs(isoUtc(facts.createdAtMs))},
        {QStringLiteral("app"),
         QJsonObject{{QStringLiteral("name"), qs(diagnostics::kAppName)},
                     {QStringLiteral("version"), qs(facts.appVersion)},
                     {QStringLiteral("build"), qs(diagnostics::buildCodeOf(facts.appVersion))},
                     {QStringLiteral("flavor"), QString::fromLatin1(kFlavor)}}},
        {QStringLiteral("device"),
         QJsonObject{{QStringLiteral("model"), qs(facts.model)},
                     {QStringLiteral("os"), qs(facts.os)},
                     {QStringLiteral("arch"), qs(facts.arch)},
                     {QStringLiteral("battery"), std::move(battery)},
                     {QStringLiteral("thermal"), QJsonValue::Null},
                     {QStringLiteral("powerSave"), orNullOpt(facts.power.powerSave)},
                     {QStringLiteral("wifi"), QJsonValue::Null},
                     {QStringLiteral("usbHost"), orNullOpt(facts.usbHost)}}},
        {QStringLiteral("controllerDb"),
         QJsonObject{
             {QStringLiteral("bundledVersion"), facts.controllerDb.bundledVersion},
             {QStringLiteral("activeVersion"), facts.controllerDb.activeVersion},
             {QStringLiteral("source"), qs(facts.controllerDb.source)},
             {QStringLiteral("lastCheckAt"),
              facts.controllerDb.lastCheckAtMs > 0
                  ? QJsonValue(qs(isoUtc(facts.controllerDb.lastCheckAtMs)))
                  : QJsonValue::Null},
             {QStringLiteral("lastCheckResult"), orNullText(facts.controllerDb.lastCheckResult)}}},
        {QStringLiteral("controllers"), std::move(controllers)},
        {QStringLiteral("hosts"), std::move(hosts)},
        {QStringLiteral("log"), std::move(logArr)},
    };
    if (facts.report.has_value()) {
        bundle.insert(
            QStringLiteral("report"),
            QJsonObject{{QStringLiteral("category"), qs(facts.report->category)},
                        {QStringLiteral("text"), qs(facts.report->text)},
                        {QStringLiteral("controller"), orNullOpt(facts.report->controller)}});
    }
    return QJsonDocument(bundle).toJson(QJsonDocument::Indented).toStdString();
}

} // namespace dish::source
