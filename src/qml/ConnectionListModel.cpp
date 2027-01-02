// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ConnectionListModel.h"

#include "core/reducer/ConnectionRows.h"
#include "core/reducer/LatencyWindow.h"
#include "qml/ModelListDiff.h"
#include "qml/RenderTokens.h"

#include <algorithm>
#include <optional>

namespace dish::qml {

namespace {

namespace rd = dish::reducer;
using tokens::chipToken;
using tokens::compatToken;
using tokens::dotToken;
using tokens::glyphToken;
using tokens::linkStateToken;
using tokens::satelliteTrustToken;
using tokens::tierToken;

QList<int> changedConnectionRoles(const composer::ConnectionRow& a,
                                  const composer::ConnectionRow& b) {
    QList<int> roles;
    if (a.id != b.id) { roles.push_back(ConnectionListModel::IdRole); }
    if (a.label != b.label) { roles.push_back(ConnectionListModel::LabelRole); }
    if (a.ip != b.ip) { roles.push_back(ConnectionListModel::IpRole); }
    if (a.udpPort != b.udpPort) { roles.push_back(ConnectionListModel::UdpPortRole); }
    if (a.live != b.live) {
        roles.push_back(ConnectionListModel::LinkStateRole);
        roles.push_back(ConnectionListModel::LiveLinkRole);
    }
    if (a.trust != b.trust) { roles.push_back(ConnectionListModel::TrustRole); }
    if (a.chip != b.chip) { roles.push_back(ConnectionListModel::ChipRole); }
    if (a.dotColor != b.dotColor) { roles.push_back(ConnectionListModel::DotColorRole); }
    if (a.glyph != b.glyph) { roles.push_back(ConnectionListModel::GlyphRole); }
    if (a.boundSlotId != b.boundSlotId) { roles.push_back(ConnectionListModel::BoundSlotIdRole); }
    if (a.latencySamples != b.latencySamples ||
        (b.latencySamples > 0 && a.latencyOneWayMs != b.latencyOneWayMs)) {
        roles.push_back(ConnectionListModel::LatencyTextRole);
        roles.push_back(ConnectionListModel::LatencySamplesRole);
    }
    if (a.tier != b.tier) { roles.push_back(ConnectionListModel::TierRole); }
    if (a.compat != b.compat) { roles.push_back(ConnectionListModel::CompatRole); }
    if (a.maxControllers != b.maxControllers) {
        roles.push_back(ConnectionListModel::MaxControllersRole);
    }
    if (a.ownSlots != b.ownSlots) { roles.push_back(ConnectionListModel::OwnSlotsRole); }
    if (a.otherSlots != b.otherSlots) { roles.push_back(ConnectionListModel::OtherSlotsRole); }
    if (a.settledProtocol != b.settledProtocol) {
        roles.push_back(ConnectionListModel::SettledProtocolRole);
    }
    if (a.mouseControlStatus != b.mouseControlStatus) {
        roles.push_back(ConnectionListModel::MouseControlStatusRole);
    }
    if (a.pointerRefused != b.pointerRefused) {
        roles.push_back(ConnectionListModel::PointerRefusedRole);
    }
    if (a.serverBusy != b.serverBusy) { roles.push_back(ConnectionListModel::ServerBusyRole); }
    if (a.backendAvailable != b.backendAvailable) {
        roles.push_back(ConnectionListModel::BackendAvailableRole);
    }
    if (a.lastCloseReason != b.lastCloseReason) {
        roles.push_back(ConnectionListModel::LastCloseReasonRole);
    }
    if (a.serverVersion != b.serverVersion) {
        roles.push_back(ConnectionListModel::ServerVersionRole);
    }
    if (a.backendName != b.backendName) { roles.push_back(ConnectionListModel::BackendNameRole); }
    return roles;
}

} // namespace

ConnectionListModel::ConnectionListModel(QObject* parent) : QAbstractListModel(parent) {}

int ConnectionListModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) { return 0; }
    return static_cast<int>(rows_.size());
}

QVariant ConnectionListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }
    const auto& r = rows_.at(static_cast<std::size_t>(index.row()));

    switch (role) {
    case IdRole:
        return QString::fromStdString(r.id);
    case LabelRole:
        return QString::fromStdString(r.label);
    case IpRole:
        return QString::fromStdString(r.ip);
    case UdpPortRole:
        return r.udpPort;
    case LinkStateRole:
        return linkStateToken(r.live);
    case TrustRole:
        return satelliteTrustToken(r.trust);
    case ChipRole:
        return chipToken(r.chip);
    case DotColorRole:
        return dotToken(r.dotColor);
    case GlyphRole:
        return glyphToken(r.glyph);
    case BoundSlotIdRole:
        return QString::fromStdString(r.boundSlotId);
    case LiveLinkRole:
        return rd::isLiveLink(r.live);
    case LatencyTextRole:
        // Empty until the window has samples — never a fabricated "~0.0 ms".
        return r.latencySamples > 0 ? QString::fromStdString(rd::formatLatencyMs(r.latencyOneWayMs))
                                    : QString();
    case LatencySamplesRole:
        return r.latencySamples;
    case TierRole:
        return tierToken(r.tier);
    case CompatRole:
        return compatToken(r.compat);
    case MaxControllersRole:
        return r.maxControllers;
    case OwnSlotsRole:
        return r.ownSlots;
    case OtherSlotsRole:
        return r.otherSlots;
    case SettledProtocolRole:
        return r.settledProtocol;
    case MouseControlStatusRole: {
        const auto sv = rd::mouseControlStatusToken(r.mouseControlStatus);
        return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
    }
    case PointerRefusedRole:
        return r.pointerRefused;
    case ServerBusyRole:
        return r.serverBusy;
    case BackendAvailableRole:
        return r.backendAvailable;
    case LastCloseReasonRole:
        return r.lastCloseReason;
    case ServerVersionRole:
        return QString::fromStdString(r.serverVersion);
    case BackendNameRole:
        return QString::fromStdString(r.backendName);
    default:
        return {};
    }
}

QHash<int, QByteArray> ConnectionListModel::roleNames() const {
    return {
        {IdRole, "connectionId"},
        {LabelRole, "label"},
        {IpRole, "ip"},
        {UdpPortRole, "udpPort"},
        {LinkStateRole, "linkState"},
        {TrustRole, "trust"},
        {ChipRole, "chip"},
        {DotColorRole, "dotColor"},
        {GlyphRole, "glyph"},
        {BoundSlotIdRole, "boundSlotId"},
        {LiveLinkRole, "liveLink"},
        {LatencyTextRole, "latencyText"},
        {LatencySamplesRole, "latencySamples"},
        {TierRole, "tier"},
        {CompatRole, "compat"},
        {MaxControllersRole, "maxControllers"},
        {OwnSlotsRole, "ownSlots"},
        {OtherSlotsRole, "otherSlots"},
        {SettledProtocolRole, "settledProtocol"},
        {MouseControlStatusRole, "mouseControlStatus"},
        {PointerRefusedRole, "pointerRefused"},
        {ServerBusyRole, "serverBusy"},
        {BackendAvailableRole, "backendAvailable"},
        {LastCloseReasonRole, "lastCloseReason"},
        {ServerVersionRole, "serverVersion"},
        {BackendNameRole, "backendName"},
    };
}

QString ConnectionListModel::latencyTextFor(const QString& connectionId) const {
    const std::string target = connectionId.toStdString();
    for (const auto& r : rows_) {
        if (r.id == target) {
            return r.latencySamples > 0
                       ? QString::fromStdString(rd::formatLatencyMs(r.latencyOneWayMs))
                       : QString();
        }
    }
    return {};
}

void ConnectionListModel::setRows(const std::vector<composer::ConnectionRow>& rows) {
    bool sawLatencyChange = false;
    bool sawNonLatencyChange = false;
    const bool countMoved = detail::syncListById(
        rows_, rows, [](const composer::ConnectionRow& r) { return r.id; },
        [](const composer::ConnectionRow& a,
           const composer::ConnectionRow& b) -> std::optional<QList<int>> {
            if (a == b) { return std::nullopt; }
            QList<int> roles = changedConnectionRoles(a, b);
            if (roles.isEmpty()) { return std::nullopt; }
            return roles;
        },
        [this, &sawNonLatencyChange](int first, int last) {
            sawNonLatencyChange = true;
            beginRemoveRows({}, first, last);
            rows_.erase(rows_.begin() + first, rows_.begin() + last + 1);
            endRemoveRows();
        },
        [this, &sawNonLatencyChange](int from, int to) {
            sawNonLatencyChange = true;
            beginMoveRows({}, from, from, {}, to);
            std::rotate(rows_.begin() + to, rows_.begin() + from, rows_.begin() + from + 1);
            endMoveRows();
        },
        [this, &rows, &sawNonLatencyChange](int first, int last) {
            sawNonLatencyChange = true;
            beginInsertRows({}, first, last);
            rows_.insert(rows_.begin() + first, rows.begin() + first, rows.begin() + last + 1);
            endInsertRows();
        },
        [this, &sawLatencyChange, &sawNonLatencyChange](int first, int last,
                                                        const QList<int>& roles) {
            if (roles.isEmpty()) {
                sawLatencyChange = true;
                sawNonLatencyChange = true;
            }
            for (const int role : roles) {
                if (role == LatencyTextRole || role == LatencySamplesRole) {
                    sawLatencyChange = true;
                } else {
                    sawNonLatencyChange = true;
                }
            }
            emit dataChanged(index(first), index(last), roles);
        });

    if (countMoved) {
        sawNonLatencyChange = true;
        emit countChanged();
    }
    if (sawNonLatencyChange) { emit nonLatencyChanged(); }
    if (sawLatencyChange) { emit latencyChanged(); }
}

} // namespace dish::qml
