// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The auto-updater's lifecycle FSM. Pure C++20 (zero Qt): every (phase x event)
// pair is total, `reduceUpdate` does no IO and reads no clock, and effects come
// back as data for src/update/UpdateCoordinator to execute.

#pragma once

#include "core/update/UpdateManifest.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dish::reducer {

enum class UpdatePhase : std::uint8_t {
    Disabled,    // checks turned off: no timers, no QNAM, no network IO at all
    Idle,        // enabled, nothing known yet
    Checking,    // a manifest fetch is in flight
    UpToDate,    // the newest published release is this one (or a skipped one)
    Available,   // newer exists, not being downloaded (notify-only / metered / portable)
    Downloading, // the setup asset is streaming to the .part file
    Verifying,   // downloaded; re-hashing from disk before the promote
    Ready,       // verified bytes are staged and will apply at the next start
    Failed,      // the last attempt failed; `error` says how
};

enum class UpdateError : std::uint8_t {
    None,
    Offline,         // reachability gate; no request was made
    Http,            // transport, TLS, status code, 404 in a publish window
    ManifestInvalid, // any manifest validation rejection, incl. portal HTML
    Corrupt,         // the on-disk re-hash disagreed with the manifest
    DiskFull,        // preflight or a mid-write ENOSPC
    Io,              // staging read/write/rename failed
    Stalled,         // no bytes for 60 s, or an overrun past the declared size
    ApplyFailed,     // the staged installer was spawned twice and never landed
};

enum class UpdateNotice : std::uint8_t { Ready, Available, Unsupported, Updated };

enum class UpdateTrigger : std::uint8_t { Startup, Periodic, Manual, Retry };

struct UpdateStatus {
    UpdatePhase phase = UpdatePhase::Idle;
    std::string currentVersion; // DISH_VERSION, seeded once by the coordinator
    std::string availableVersion;
    std::string notesUrl;
    std::string minimumSupportedVersion;
    std::string stagedVersion; // the ready\<v> on disk, "" when none

    std::uint64_t receivedBytes = 0;
    std::uint64_t totalBytes = 0;
    int consecutiveFailures = 0;
    UpdateError error = UpdateError::None;

    bool checksEnabled = true;
    bool autoDownload = true;
    bool required = false;        // currentVersion < minimumSupportedVersion
    bool meteredDeferred = false; // an auto-download is waiting for an unmetered link
    bool portable = false;        // no uninstall.exe sibling: notify only, never apply

    dish::update::UpdateAsset availableAsset;
    std::string skippedVersion;
    bool metered = false;
    bool online = true;

    bool operator==(const UpdateStatus& o) const {
        return phase == o.phase && currentVersion == o.currentVersion &&
               availableVersion == o.availableVersion && notesUrl == o.notesUrl &&
               minimumSupportedVersion == o.minimumSupportedVersion &&
               stagedVersion == o.stagedVersion && receivedBytes == o.receivedBytes &&
               totalBytes == o.totalBytes && consecutiveFailures == o.consecutiveFailures &&
               error == o.error && checksEnabled == o.checksEnabled &&
               autoDownload == o.autoDownload && required == o.required &&
               meteredDeferred == o.meteredDeferred && portable == o.portable &&
               availableAsset == o.availableAsset && skippedVersion == o.skippedVersion &&
               metered == o.metered && online == o.online;
    }
    bool operator!=(const UpdateStatus& o) const { return !(*this == o); }
};

namespace update_schedule {

inline constexpr int kStartupDelayMs = 15'000;
inline constexpr std::int64_t kMinCheckGapMs = 60LL * 60 * 1000;           // 1 h
inline constexpr std::int64_t kFutureSkewEscapeMs = 24LL * 60 * 60 * 1000; // 24 h
inline constexpr int kPeriodicIntervalMs = 4 * 60 * 60 * 1000;             // 4 h
inline constexpr int kBackoffBaseMs = 10 * 60 * 1000;                      // 10 min
inline constexpr int kBackoffCapMs = 6 * 60 * 60 * 1000;                   // 6 h
inline constexpr double kBackoffJitter = 0.2;                              // +-20 percent
inline constexpr int kManualMinGapMs = 10'000;                             // manual rate limit
inline constexpr int kReconnectCheckDelayMs = 30'000;                      // after Online returns

constexpr int backoffDelayMs(int failures) {
    if (failures <= 1) { return kBackoffBaseMs; }
    long long delay = kBackoffBaseMs;
    for (int i = 1; i < failures; ++i) {
        delay *= 2;
        if (delay >= kBackoffCapMs) { return kBackoffCapMs; }
    }
    return static_cast<int>(delay);
}

constexpr int jitteredDelayMs(int baseMs, double unit) {
    const double clamped = unit < 0.0 ? 0.0 : (unit > 1.0 ? 1.0 : unit);
    const double factor = 1.0 - kBackoffJitter + (2.0 * kBackoffJitter * clamped);
    const double scaled = static_cast<double>(baseMs) * factor;
    return scaled < 0.0 ? 0 : static_cast<int>(scaled);
}

} // namespace update_schedule

inline constexpr std::int64_t kDownloadHeadroomBytes = 200LL * 1024 * 1024;
inline constexpr int kStallTimeoutMs = 60'000;
inline constexpr std::int64_t kOverrunAllowanceBytes = 1LL * 1024 * 1024;
inline constexpr std::int64_t kStagingPartMaxAgeMs = 24LL * 60 * 60 * 1000;
inline constexpr int kMaxApplyAttemptsPerVersion = 2;

namespace update_event {

struct PrefsChanged {
    bool checksEnabled = true;
    bool autoDownload = true;
    std::string skippedVersion;
    bool operator==(const PrefsChanged& o) const {
        return checksEnabled == o.checksEnabled && autoDownload == o.autoDownload &&
               skippedVersion == o.skippedVersion;
    }
};
struct CheckRequested {
    UpdateTrigger trigger = UpdateTrigger::Periodic;
    bool operator==(const CheckRequested& o) const { return trigger == o.trigger; }
};
struct ManifestArrived {
    dish::update::UpdateManifest manifest;
    bool operator==(const ManifestArrived& o) const { return manifest == o.manifest; }
};
struct CheckFailed {
    UpdateError error = UpdateError::Http;
    bool operator==(const CheckFailed& o) const { return error == o.error; }
};
struct DownloadRequested {
    bool operator==(const DownloadRequested&) const { return true; }
};
struct DownloadStarted {
    std::uint64_t total = 0;
    bool operator==(const DownloadStarted& o) const { return total == o.total; }
};
struct DownloadProgress {
    std::uint64_t received = 0;
    bool operator==(const DownloadProgress& o) const { return received == o.received; }
};
struct DownloadFinished {
    std::string partPath;
    bool operator==(const DownloadFinished& o) const { return partPath == o.partPath; }
};
struct DownloadFailed {
    UpdateError error = UpdateError::Http;
    bool operator==(const DownloadFailed& o) const { return error == o.error; }
};
struct VerifyOk {
    std::string readyDir;
    bool operator==(const VerifyOk& o) const { return readyDir == o.readyDir; }
};
struct VerifyFailed {
    bool operator==(const VerifyFailed&) const { return true; }
};
struct StagedFound {
    std::string version;
    std::string dir;
    bool operator==(const StagedFound& o) const { return version == o.version && dir == o.dir; }
};
struct StagedInvalidated {
    bool operator==(const StagedInvalidated&) const { return true; }
};
struct SkipRequested {
    std::string version;
    bool operator==(const SkipRequested& o) const { return version == o.version; }
};
struct MeteredChanged {
    bool metered = false;
    bool operator==(const MeteredChanged& o) const { return metered == o.metered; }
};
struct ReachabilityChanged {
    bool online = true;
    bool operator==(const ReachabilityChanged& o) const { return online == o.online; }
};

} // namespace update_event

using UpdateEvent = std::variant<
    update_event::PrefsChanged, update_event::CheckRequested, update_event::ManifestArrived,
    update_event::CheckFailed, update_event::DownloadRequested, update_event::DownloadStarted,
    update_event::DownloadProgress, update_event::DownloadFinished, update_event::DownloadFailed,
    update_event::VerifyOk, update_event::VerifyFailed, update_event::StagedFound,
    update_event::StagedInvalidated, update_event::SkipRequested, update_event::MeteredChanged,
    update_event::ReachabilityChanged>;

namespace update_effect {

struct FetchManifest {
    bool manual = false;
    bool operator==(const FetchManifest& o) const { return manual == o.manual; }
};
struct ScheduleNextCheck {
    int delayMs = 0;
    bool operator==(const ScheduleNextCheck& o) const { return delayMs == o.delayMs; }
};
struct StartDownload {
    std::string url;
    std::string sha256;
    std::uint64_t size = 0;
    std::string version;
    bool operator==(const StartDownload& o) const {
        return url == o.url && sha256 == o.sha256 && size == o.size && version == o.version;
    }
};
struct AbortDownload {
    bool operator==(const AbortDownload&) const { return true; }
};
struct VerifyAndPromote {
    std::string version;
    std::string sha256;
    bool operator==(const VerifyAndPromote& o) const {
        return version == o.version && sha256 == o.sha256;
    }
};
struct DiscardStaged {
    std::string version;
    bool operator==(const DiscardStaged& o) const { return version == o.version; }
};
struct SweepStaging {
    bool operator==(const SweepStaging&) const { return true; }
};
struct PersistLastCheck {
    bool operator==(const PersistLastCheck&) const { return true; }
};
struct Notify {
    UpdateNotice notice = UpdateNotice::Available;
    std::string version;
    bool operator==(const Notify& o) const { return notice == o.notice && version == o.version; }
};

} // namespace update_effect

using UpdateEffect = std::variant<
    update_effect::FetchManifest, update_effect::ScheduleNextCheck, update_effect::StartDownload,
    update_effect::AbortDownload, update_effect::VerifyAndPromote, update_effect::DiscardStaged,
    update_effect::SweepStaging, update_effect::PersistLastCheck, update_effect::Notify>;

struct UpdateReduction {
    UpdateStatus next;
    std::vector<UpdateEffect> effects;
};

UpdateReduction reduceUpdate(const UpdateStatus& state, const UpdateEvent& event);

UpdateStatus withQuarantinedHandoff(UpdateStatus status, std::string_view handoffVersion,
                                    int handoffAttempts);

} // namespace dish::reducer
