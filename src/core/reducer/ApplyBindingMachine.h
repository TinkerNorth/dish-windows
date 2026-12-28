// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The apply sequencer behind the wizard's Review page and Configure binding's
// Apply. One step per real async action, because the Connection step alone can
// sit for 20s while Windows hands the device over and a bare spinner cannot say
// that. Connection is the USB path switch, skipped when the draft's path already
// matches; Destination is the REST round-trip that writes the binding.
//
// A Direct claim that times out is a fallback, not a failure: the pad still
// streams over Standard, so the run continues and the caller warns rather than
// erroring. Cancel is accepted throughout every in-flight phase (both
// Connection and Destination), reverting a started Direct switch and rolling back
// any half-applied binding cleanly.
//
// The wall clock lives in AppViewModel and arrives as Tick / *TimedOut events.

#pragma once

#include "core/model/Protocol.h"

#include <cstdint>
#include <optional>
#include <type_traits>
#include <variant>

namespace dish::reducer {

// The PC can be connected before it has tried the controller. A failed
// replug leaves the old pad running, but refuses the requested change.
enum class BindingStatus : std::uint8_t {
    Offline,
    Pending,
    Confirmed,
    Full,
    BackendUnavailable,
    ReplugFailed,
    Refused
};

inline BindingStatus bindingStatus(const bool connected, const std::optional<std::uint8_t> result) {
    if (!connected) { return BindingStatus::Offline; }
    if (!result.has_value()) { return BindingStatus::Pending; }
    if (*result == proto::kApplyOk) { return BindingStatus::Confirmed; }
    if (*result == proto::kApplyNoSlots) { return BindingStatus::Full; }
    if (*result == proto::kApplyBackendUnavailable) { return BindingStatus::BackendUnavailable; }
    if (*result == proto::kApplyReplugFailed) { return BindingStatus::ReplugFailed; }
    return BindingStatus::Refused;
}

enum class ApplyStep : std::uint8_t { Connection, Destination };
enum class ApplyStepState : std::uint8_t { Pending, Active, Done, Failed, Skipped };
enum class ApplyPhase : std::uint8_t { Idle, SwitchingPath, Binding, Succeeded, Failed, Cancelled };
enum class ApplyFailure : std::uint8_t {
    SlotGone,
    PathClaimTimeout,
    HostUnreachable,
    HostFull,
    BackendUnavailable,
    ReplugFailed,
    BindRejected,
    Cancelled
};

struct ApplyState {
    ApplyPhase phase = ApplyPhase::Idle;
    ApplyStepState connection = ApplyStepState::Pending;
    ApplyStepState destination = ApplyStepState::Pending;
    bool directFellBack = false; // a warning, not an error
    std::optional<ApplyFailure> failure;
    int elapsedMsOnStep = 0; // drives the 4s slow hint
    // Carried from Start so a settled path can tell a claim that did not land
    // from a deliberate return to Standard.
    bool wantsDirect = false;
};

namespace apply_event {
struct Start {
    bool needsPathSwitch = false;
    bool wantsDirect = false;
};
struct PathSettled {
    bool direct = false;
}; // pathPhase left `claiming`
struct PathTimedOut {}; // 20 s
struct BindAccepted {};
struct BindRejected {
    bool unreachable = false;
    bool hostFull = false;
    bool backendUnavailable = false;
    bool replugFailed = false;
};
struct BindTimedOut {}; // 8 s
struct SlotVanished {};
struct Cancel {};
struct Tick {
    int deltaMs = 0;
};
} // namespace apply_event

using ApplyEvent =
    std::variant<apply_event::Start, apply_event::PathSettled, apply_event::PathTimedOut,
                 apply_event::BindAccepted, apply_event::BindRejected, apply_event::BindTimedOut,
                 apply_event::SlotVanished, apply_event::Cancel, apply_event::Tick>;

inline std::optional<ApplyEvent> controllerReply(const BindingStatus status) {
    switch (status) {
    case BindingStatus::Offline:
    case BindingStatus::Pending:
        return std::nullopt;
    case BindingStatus::Confirmed:
        return apply_event::BindAccepted{};
    case BindingStatus::Full:
        return apply_event::BindRejected{.hostFull = true};
    case BindingStatus::BackendUnavailable:
        return apply_event::BindRejected{.backendUnavailable = true};
    case BindingStatus::ReplugFailed:
        return apply_event::BindRejected{.replugFailed = true};
    case BindingStatus::Refused:
        return apply_event::BindRejected{};
    }
    return std::nullopt;
}

// True while the run is still moving (and therefore still cancel-/tick-able).
inline bool applyInFlight(const ApplyState& s) {
    return s.phase == ApplyPhase::SwitchingPath || s.phase == ApplyPhase::Binding;
}

// True while the escape hatch is offered: every in-flight phase (Connection and Destination).
inline bool applyCancellable(const ApplyState& s) { return applyInFlight(s); }

// True iff cancelling the active run must revert a Direct switch started by this apply.
inline bool shouldRevertDirectOnCancel(const ApplyState& s) {
    return applyInFlight(s) && s.wantsDirect && s.connection != ApplyStepState::Skipped &&
           !s.directFellBack;
}

// Shared by the three ways Connection can end: settled, timed out, skipped.
inline void enterBinding(ApplyState& st) {
    st.phase = ApplyPhase::Binding;
    st.destination = ApplyStepState::Active;
    st.elapsedMsOnStep = 0;
}

// True once the run has reached a result, whichever one. Those states absorb every later event.
inline bool applySettled(const ApplyState& s) {
    return s.phase == ApplyPhase::Succeeded || s.phase == ApplyPhase::Failed ||
           s.phase == ApplyPhase::Cancelled;
}

// Start always restarts: a retry after a failure is the same call, and the draft is still intact.
inline ApplyState onApplyStart(const apply_event::Start& ev) {
    ApplyState next{};
    next.wantsDirect = ev.wantsDirect;
    if (!ev.needsPathSwitch) {
        next.connection = ApplyStepState::Skipped;
        enterBinding(next);
        return next;
    }
    next.phase = ApplyPhase::SwitchingPath;
    next.connection = ApplyStepState::Active;
    return next;
}

// Asked for Direct and got Standard: the claim lost. Warned rather than failed, since the pad
// streams either way.
inline ApplyState onPathSettled(const ApplyState& s, const apply_event::PathSettled& ev) {
    if (s.phase != ApplyPhase::SwitchingPath) { return s; }
    ApplyState next = s;
    next.connection = ApplyStepState::Done;
    next.directFellBack = next.wantsDirect && !ev.direct;
    enterBinding(next);
    return next;
}

// A path switch that never settles is the same warning: the pad is on whichever path it kept.
inline ApplyState onPathTimedOut(const ApplyState& s) {
    if (s.phase != ApplyPhase::SwitchingPath) { return s; }
    ApplyState next = s;
    next.connection = ApplyStepState::Done;
    next.directFellBack = true;
    enterBinding(next);
    return next;
}

inline ApplyState onBindAccepted(const ApplyState& s) {
    if (s.phase != ApplyPhase::Binding) { return s; }
    ApplyState next = s;
    next.destination = ApplyStepState::Done;
    next.phase = ApplyPhase::Succeeded;
    return next;
}

inline ApplyState onBindFailed(const ApplyState& s, const ApplyFailure failure) {
    if (s.phase != ApplyPhase::Binding) { return s; }
    ApplyState next = s;
    next.destination = ApplyStepState::Failed;
    next.phase = ApplyPhase::Failed;
    next.failure = failure;
    return next;
}

// The pad went away mid-apply, as a Direct claim retiring the framework slot id does. Terminal
// from any live phase; a run that already finished keeps its result.
inline ApplyState onSlotVanished(const ApplyState& s) {
    if (applySettled(s)) { return s; }
    ApplyState next = s;
    if (next.connection == ApplyStepState::Active) { next.connection = ApplyStepState::Failed; }
    if (next.destination == ApplyStepState::Active) { next.destination = ApplyStepState::Failed; }
    next.phase = ApplyPhase::Failed;
    next.failure = ApplyFailure::SlotGone;
    return next;
}

inline ApplyState onApplyCancel(const ApplyState& s) {
    if (!applyInFlight(s)) { return s; }
    ApplyState next = s;
    if (next.connection == ApplyStepState::Active) { next.connection = ApplyStepState::Failed; }
    if (next.destination == ApplyStepState::Active) { next.destination = ApplyStepState::Failed; }
    next.phase = ApplyPhase::Cancelled;
    next.failure = ApplyFailure::Cancelled;
    return next;
}

inline ApplyState onApplyTick(const ApplyState& s, const apply_event::Tick& ev) {
    if (!applyInFlight(s)) { return s; }
    ApplyState next = s;
    next.elapsedMsOnStep += ev.deltaMs;
    return next;
}

inline ApplyState reduceApply(const ApplyState& s, const ApplyEvent& e) {
    return std::visit(
        [&](auto&& ev) -> ApplyState {
            using E = std::decay_t<decltype(ev)>;
            if constexpr (std::is_same_v<E, apply_event::Start>) {
                return onApplyStart(ev);
            } else if constexpr (std::is_same_v<E, apply_event::PathSettled>) {
                return onPathSettled(s, ev);
            } else if constexpr (std::is_same_v<E, apply_event::PathTimedOut>) {
                return onPathTimedOut(s);
            } else if constexpr (std::is_same_v<E, apply_event::BindAccepted>) {
                return onBindAccepted(s);
            } else if constexpr (std::is_same_v<E, apply_event::BindRejected>) {
                if (ev.hostFull) { return onBindFailed(s, ApplyFailure::HostFull); }
                if (ev.backendUnavailable) {
                    return onBindFailed(s, ApplyFailure::BackendUnavailable);
                }
                if (ev.replugFailed) { return onBindFailed(s, ApplyFailure::ReplugFailed); }
                return onBindFailed(s, ev.unreachable ? ApplyFailure::HostUnreachable
                                                      : ApplyFailure::BindRejected);
            } else if constexpr (std::is_same_v<E, apply_event::BindTimedOut>) {
                // A REST round-trip that never answers is an unreachable host.
                return onBindFailed(s, ApplyFailure::HostUnreachable);
            } else if constexpr (std::is_same_v<E, apply_event::SlotVanished>) {
                return onSlotVanished(s);
            } else if constexpr (std::is_same_v<E, apply_event::Cancel>) {
                return onApplyCancel(s);
            } else {
                static_assert(std::is_same_v<E, apply_event::Tick>);
                return onApplyTick(s, ev);
            }
        },
        e);
}

} // namespace dish::reducer
