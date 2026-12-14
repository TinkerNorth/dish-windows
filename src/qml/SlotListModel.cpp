// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/SlotListModel.h"

#include "UI/SlotLiveStats.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/SlotPathFields.h"
#include "qml/ModelListDiff.h"
#include "qml/RenderTokens.h"

namespace dish::qml {

namespace {

constexpr std::uint8_t kBatteryLevelUnknown = 0xFF;

const composer::ConnectionRow* findConnectionRow(const std::vector<composer::ConnectionRow>& rows,
                                                 const models::ControllerSlot& slot) {
    if (!slot.boundConnectionId.has_value()) { return nullptr; }
    const std::string id = slot.boundConnectionId->toStdString();
    for (const auto& row : rows) {
        if (row.id == id) { return &row; }
    }
    return nullptr;
}

QList<int> changedJoinRoles(const composer::ConnectionRow* a, const composer::ConnectionRow* b) {
    if (a == nullptr && b == nullptr) { return {}; }
    if (a == nullptr || b == nullptr) {
        return {SlotListModel::SatIpRole,       SlotListModel::SatLinkStateRole,
                SlotListModel::SatChipRole,     SlotListModel::SatDotColorRole,
                SlotListModel::SatGlyphRole,    SlotListModel::SatLatencyTextRole,
                SlotListModel::SatLatencySamplesRole};
    }
    if (*a == *b) { return {}; }
    QList<int> roles;
    if (a->ip != b->ip) { roles.push_back(SlotListModel::SatIpRole); }
    if (a->live != b->live) { roles.push_back(SlotListModel::SatLinkStateRole); }
    if (a->chip != b->chip) { roles.push_back(SlotListModel::SatChipRole); }
    if (a->dotColor != b->dotColor) { roles.push_back(SlotListModel::SatDotColorRole); }
    if (a->glyph != b->glyph) { roles.push_back(SlotListModel::SatGlyphRole); }
    if (a->latencySamples != b->latencySamples ||
        (b->latencySamples > 0 && a->latencyOneWayMs != b->latencyOneWayMs)) {
        roles.push_back(SlotListModel::SatLatencyTextRole);
        roles.push_back(SlotListModel::SatLatencySamplesRole);
    }
    return roles;
}

// Empty QList<int> means structural roles changed (refresh all roles for this row).
// Returns std::nullopt when the two slots are identical.
std::optional<QList<int>> changedSlotRoles(const models::ControllerSlot& a,
                                           const models::ControllerSlot& b) {
    if (a == b) { return std::nullopt; }
    QList<int> roles;
    models::ControllerSlot probe = a;
    if (a.liveRates != b.liveRates) {
        probe.liveRates = b.liveRates;
        roles.append({SlotListModel::GamepadHzRole, SlotListModel::GamepadHzLiveRole,
                      SlotListModel::GamepadHzShownRole, SlotListModel::MotionHzRole,
                      SlotListModel::MotionHzShownRole, SlotListModel::PollHzRole,
                      SlotListModel::PollHzShownRole, SlotListModel::ClaimInProgressRole});
    }
    if (a.capabilities.batteryLevel != b.capabilities.batteryLevel ||
        a.capabilities.batteryStatus != b.capabilities.batteryStatus) {
        probe.capabilities.batteryLevel = b.capabilities.batteryLevel;
        probe.capabilities.batteryStatus = b.capabilities.batteryStatus;
        roles.append({SlotListModel::BatteryLevelRole, SlotListModel::BatteryStatusRole,
                      SlotListModel::BatteryKnownRole});
    }
    if (a.micArmed != b.micArmed || a.micMuted != b.micMuted) {
        probe.micArmed = b.micArmed;
        probe.micMuted = b.micMuted;
        roles.append({SlotListModel::MicArmedRole, SlotListModel::MicMutedRole});
    }
    if (probe == b) { return roles; }
    return QList<int>{};
}

// Mirrors dish-android's phase strings, which are the shared vocabulary. Kept
// here rather than on the Qt-free FSM enum, which must not carry UI strings.
QString pathPhaseToken(reducer::UsbPhase phase) {
    switch (phase) {
    case reducer::UsbPhase::Routed:
        return QStringLiteral("routed");
    case reducer::UsbPhase::Claiming:
        return QStringLiteral("claiming");
    case reducer::UsbPhase::Direct:
        return QStringLiteral("direct");
    case reducer::UsbPhase::AwaitingFramework:
        return QStringLiteral("awaitingFramework");
    case reducer::UsbPhase::RestoreStuck:
        return QStringLiteral("restoreStuck");
    case reducer::UsbPhase::NeedsReplug:
        return QStringLiteral("needsReplug");
    }
    return QStringLiteral("routed"); // unreachable; total switch
}

QString directFailureToken(const std::optional<reducer::DirectClaimFailure>& failure) {
    return failure.has_value() ? tokens::directFailureToken(*failure) : QString();
}

QString dotColorToken(const models::ControllerSlot& s) {
    if (!s.boundStatus.has_value()) { return QStringLiteral("muted"); }
    return s.boundStatus->live == models::LinkState::Connected ? QStringLiteral("success")
                                                               : QStringLiteral("warning");
}

} // namespace

SlotListModel::SlotListModel(QObject* parent) : QAbstractListModel(parent) {}

int SlotListModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) { return 0; }
    return static_cast<int>(slots_.size());
}

// Null for a role this group does not answer, which is how data() walks its groups in turn.
std::optional<QVariant> SlotListModel::rateChipFor(const models::ControllerSlot& s, int role) {
    switch (role) {
    // Which rate chips render is the pure SlotLiveStats mapper's decision, not
    // the delegate's.
    case GamepadHzRole: {
        const auto chip = ui::gamepadRateChip(s.liveRates, s.usbDirect);
        return chip.hz;
    }
    case GamepadHzLiveRole: {
        const auto chip = ui::gamepadRateChip(s.liveRates, s.usbDirect);
        return chip.kind == ui::RateChipKind::Live;
    }
    case GamepadHzShownRole: {
        const auto chip = ui::gamepadRateChip(s.liveRates, s.usbDirect);
        return chip.kind != ui::RateChipKind::Hidden;
    }
    case MotionHzRole: {
        const auto chip =
            s.capabilities.hasMotion ? ui::motionRateChip(s.liveRates) : ui::RateChip{};
        return chip.hz;
    }
    case MotionHzShownRole: {
        const auto chip =
            s.capabilities.hasMotion ? ui::motionRateChip(s.liveRates) : ui::RateChip{};
        return chip.kind != ui::RateChipKind::Hidden;
    }
    case PollHzRole: {
        const auto chip = ui::pollRateChip(s.liveRates, s.usbDirect);
        return chip.hz;
    }
    case PollHzShownRole: {
        const auto chip = ui::pollRateChip(s.liveRates, s.usbDirect);
        return chip.kind != ui::RateChipKind::Hidden;
    }
    default:
        return std::nullopt;
    }
}

// The bound satellite's own row, or an empty answer when this slot has none.
std::optional<QVariant> SlotListModel::satelliteFieldFor(const models::ControllerSlot& s,
                                                         int role) const {
    const composer::ConnectionRow* row = rowForSlot(s);
    switch (role) {
    case SatIpRole:
        return row != nullptr ? QString::fromStdString(row->ip) : QString();
    case SatLinkStateRole:
        return row != nullptr ? tokens::linkStateToken(row->live) : QString();
    case SatChipRole:
        return row != nullptr ? tokens::chipToken(row->chip) : QString();
    case SatDotColorRole:
        return row != nullptr ? tokens::dotToken(row->dotColor) : QString();
    case SatGlyphRole:
        return row != nullptr ? tokens::glyphToken(row->glyph) : QString();
    case SatLatencyTextRole:
        // Same formatter and samples gate as ConnectionListModel, so the Home wire label and the
        // Connections row can never disagree.
        return row != nullptr && row->latencySamples > 0
                   ? QString::fromStdString(reducer::formatLatencyMs(row->latencyOneWayMs))
                   : QString();
    case SatLatencySamplesRole:
        return row != nullptr ? row->latencySamples : 0;
    default:
        return std::nullopt;
    }
}

// Who the slot is and what it is bound to.
std::optional<QVariant> SlotListModel::identityFieldFor(const models::ControllerSlot& s, int role) {
    switch (role) {
    case IdRole:
        return s.id;
    case NameRole:
        return s.name;
    case BoundRole:
        return s.boundConnectionId.has_value();
    case BoundConnectionIdRole:
        return s.boundConnectionId.value_or(QString());
    case BoundLabelRole:
        return s.boundStatus.has_value() ? s.boundStatus->label : QString();
    case LiveRole:
        return s.boundStatus.has_value() && s.boundStatus->live == models::LinkState::Connected;
    case DotColorRole:
        return dotColorToken(s);
    case UsbDirectRole:
        return s.usbDirect;
    case BluetoothRole:
        return s.bluetooth;
    case RemappableRole:
        return s.remappable;
    case EmulateNameRole:
        return s.emulateName;
    case RegisteringRole:
        return s.registering;
    case BindableRole:
        return s.bindable;
    default:
        return std::nullopt;
    }
}

// What the pad can do, as its descriptor and its last battery report say.
std::optional<QVariant> SlotListModel::capabilityFieldFor(const models::ControllerSlot& s,
                                                          int role) {
    switch (role) {
    case HasMotionRole:
        return s.capabilities.hasMotion;
    case HasLightbarRole:
        return s.capabilities.hasLightbar;
    case HasTouchpadRole:
        return s.capabilities.hasTouchpad;
    case HasRumbleRole:
        return s.capabilities.hasRumble;
    case UsbIdRole:
        return tokens::usbIdToken(s.vendorId, s.productId);
    case VerifiedModelRole:
        return s.verifiedModel;
    case MicArmedRole:
        return s.micArmed;
    case MicMutedRole:
        return s.micMuted;
    case BatteryLevelRole:
        return static_cast<int>(s.capabilities.batteryLevel);
    case BatteryStatusRole:
        return static_cast<int>(s.capabilities.batteryStatus);
    case BatteryKnownRole:
        return s.capabilities.batteryLevel != kBatteryLevelUnknown;
    default:
        return std::nullopt;
    }
}

// Which route the pad takes to the host, and how far along a switch is.
std::optional<QVariant> SlotListModel::pathFieldFor(const models::ControllerSlot& s, int role) {
    switch (role) {
    case PathPhaseRole:
        return pathPhaseToken(s.pathPhase);
    case DesiredPathRole:
        return tokens::desiredPathToken(s.desiredPath);
    case PathSupportedRole:
        return s.pathSupported;
    case ClaimInProgressRole:
        // Wider than the FSM phase: a switch is not done until the device form and its telemetry
        // settle too (Direct until the synthetic's poll rate is measured, Standard until the
        // synthetic is gone). That is what lets the spinner end on a real event rather than an
        // arbitrary timer.
        return reducer::slotPathSwitching(s.pathPhase, s.desiredPath, s.usbDirect,
                                          s.liveRates.directPollHz, s.directFailure.has_value(),
                                          s.waitingForController);
    case DirectFailureRole:
        return directFailureToken(s.directFailure);
    case WaitingForControllerRole:
        return s.waitingForController;
    default:
        return std::nullopt;
    }
}

// An INVALID QVariant means no group claimed the role, which is what
// test_slot_list_roles asserts can never happen for a role roleNames() vends.
QVariant SlotListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= slots_.size()) { return {}; }
    const auto& s = slots_.at(index.row());

    if (const auto v = identityFieldFor(s, role)) { return *v; }
    if (const auto v = capabilityFieldFor(s, role)) { return *v; }
    if (const auto v = rateChipFor(s, role)) { return *v; }
    if (const auto v = pathFieldFor(s, role)) { return *v; }
    if (const auto v = satelliteFieldFor(s, role)) { return *v; }
    return {};
}

// One line per role, and long for exactly that reason: the table is the QML contract, read
// against the delegates that name these fields, and a split would hide half of it.
QHash<int, QByteArray> SlotListModel::roleNames() const {
    return {
        {IdRole, "slotId"},
        {NameRole, "name"},
        {BoundRole, "bound"},
        {BoundConnectionIdRole, "boundConnectionId"},
        {BoundLabelRole, "boundLabel"},
        {LiveRole, "live"},
        {DotColorRole, "dotColor"},
        {UsbDirectRole, "usbDirect"},
        {BluetoothRole, "bluetooth"},
        {RemappableRole, "remappable"},
        {EmulateNameRole, "emulateName"},
        {RegisteringRole, "registering"},
        {BindableRole, "bindable"},
        {HasMotionRole, "hasMotion"},
        {HasLightbarRole, "hasLightbar"},
        {BatteryLevelRole, "batteryLevel"},
        {BatteryStatusRole, "batteryStatus"},
        {BatteryKnownRole, "batteryKnown"},
        {GamepadHzRole, "gamepadHz"},
        {GamepadHzLiveRole, "gamepadHzLive"},
        {GamepadHzShownRole, "gamepadHzShown"},
        {MotionHzRole, "motionHz"},
        {MotionHzShownRole, "motionHzShown"},
        {PollHzRole, "pollHz"},
        {PollHzShownRole, "pollHzShown"},
        {PathPhaseRole, "pathPhase"},
        {DesiredPathRole, "desiredPath"},
        {PathSupportedRole, "pathSupported"},
        {ClaimInProgressRole, "claimInProgress"},
        {DirectFailureRole, "directFailure"},
        {WaitingForControllerRole, "waitingForController"},
        {SatIpRole, "satIp"},
        {SatLinkStateRole, "satLinkState"},
        {SatChipRole, "satChip"},
        {SatDotColorRole, "satDotColor"},
        {SatGlyphRole, "satGlyph"},
        {SatLatencyTextRole, "satLatencyText"},
        {SatLatencySamplesRole, "satLatencySamples"},
        {HasTouchpadRole, "hasTouchpad"},
        {HasRumbleRole, "hasRumble"},
        {VerifiedModelRole, "verifiedModel"},
        {UsbIdRole, "usbId"},
        {MicArmedRole, "micArmed"},
        {MicMutedRole, "micMuted"},
    };
}

void SlotListModel::setState(const QList<models::ControllerSlot>& slotList) {
    const bool countMoved = detail::syncListById(
        slots_, slotList, [](const models::ControllerSlot& s) { return s.id; },
        [](const models::ControllerSlot& a, const models::ControllerSlot& b) {
            return changedSlotRoles(a, b);
        },
        [this](int first, int last) {
            beginRemoveRows({}, first, last);
            slots_.remove(first, last - first + 1);
            endRemoveRows();
        },
        [this](int from, int to) {
            beginMoveRows({}, from, from, {}, to);
            slots_.move(from, to);
            endMoveRows();
        },
        [this, &slotList](int first, int last) {
            beginInsertRows({}, first, last);
            for (int k = first; k <= last; ++k) { slots_.insert(k, slotList.at(k)); }
            endInsertRows();
        },
        [this](int first, int last, const QList<int>& roles) {
            emit dataChanged(index(first), index(last), roles);
        });

    if (countMoved) { emit countChanged(); }
}

void SlotListModel::setConnectionRows(const std::vector<composer::ConnectionRow>& rows) {
    struct RowPatch {
        int row = 0;
        QList<int> roles;
    };
    std::vector<RowPatch> patches;
    const int slotCount = static_cast<int>(slots_.size());
    for (int i = 0; i < slotCount; ++i) {
        const auto& s = slots_.at(i);
        const composer::ConnectionRow* oldRow = findConnectionRow(connectionRows_, s);
        const composer::ConnectionRow* newRow = findConnectionRow(rows, s);
        QList<int> roles = changedJoinRoles(oldRow, newRow);
        if (!roles.isEmpty()) { patches.push_back({i, std::move(roles)}); }
    }

    connectionRows_ = rows;

    for (std::size_t p = 0; p < patches.size();) {
        const int start = patches[p].row;
        int end = start;
        QList<int> merged = patches[p].roles;
        ++p;
        while (p < patches.size() && patches[p].row == end + 1) {
            end = patches[p].row;
            detail::mergeDiffRoles(merged, patches[p].roles);
            ++p;
        }
        emit dataChanged(index(start), index(end), merged);
    }
}

const composer::ConnectionRow* SlotListModel::rowForSlot(const models::ControllerSlot& slot) const {
    if (!slot.boundConnectionId.has_value()) { return nullptr; }
    const std::string id = slot.boundConnectionId->toStdString();
    for (const auto& row : connectionRows_) {
        if (row.id == id) { return &row; }
    }
    return nullptr;
}

} // namespace dish::qml
