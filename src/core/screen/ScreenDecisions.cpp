// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/ScreenDecisions.h"

#include "core/model/Protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dish::screen {

namespace {

void applyEndingStatus(EndReason reason, PlayCardDecision& out) {
    switch (reason) {
    case EndReason::LaunchFailed:
        out.status = CardStatus::CouldNotStart;
        out.mark = CardMark::Cross;
        out.tone = CardTone::Error;
        return;
    case EndReason::CaptureFailed:
    case EndReason::EncoderFailed:
    case EndReason::ViewerFailed:
        out.status = CardStatus::CouldNotShowScreen;
        out.mark = CardMark::Cross;
        out.tone = CardTone::Error;
        return;
    case EndReason::CastTargetGone:
        out.status = CardStatus::CastTargetGone;
        out.mark = CardMark::Triangle;
        out.tone = CardTone::Warning;
        return;
    case EndReason::ViewerLost:
    case EndReason::SessionClosed:
        out.status = CardStatus::StreamConnectionLost;
        out.mark = CardMark::Cross;
        out.tone = CardTone::Error;
        return;
    case EndReason::AppExited:
    case EndReason::Closed:
        out.status = CardStatus::AppClosed;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Muted;
        return;
    case EndReason::AdminStopped:
        out.status = CardStatus::AdminStopped;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Warning;
        return;
    case EndReason::Stopped:
    case EndReason::DisabledByHost:
        out.status = CardStatus::Stopped;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Muted;
        return;
    case EndReason::TakenOver:
    case EndReason::Shutdown:
    case EndReason::Restarted:
    case EndReason::None:
        out.status = CardStatus::Ready;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Primary;
        return;
    }
}

void applyActions(const ScreenGrantInput& grant, PlaceKind effectiveVideo, PlaceKind effectiveAudio,
                  AudioRoute route, bool faltering, bool isTv, PlayCardDecision& out) {
    const bool pictureElsewhere =
        effectiveVideo == PlaceKind::Other || effectiveVideo == PlaceKind::Cast;
    const bool pictureHereDesktop = effectiveVideo == PlaceKind::Self && !isTv;
    const bool soundHeldHere = effectiveAudio == PlaceKind::Self && route == AudioRoute::Device;

    if (pictureHereDesktop) {
        out.showStop = true;
        out.stopEnabled = !faltering;
        const bool soundOffEverywhere = route == AudioRoute::None;
        const bool soundOnOtherDevice =
            route == AudioRoute::Device && effectiveAudio == PlaceKind::Other;
        if (soundOffEverywhere || soundOnOtherDevice) {
            out.showSoundHere = true;
            out.soundHereOn = false;
            out.soundNotSupported = !grant.hostSoundSupported;
            out.soundHereEnabled = !faltering && grant.hostSoundSupported;
            out.soundOff = soundOffEverywhere && grant.hostSoundSupported;
        }
        return;
    }

    if (pictureElsewhere) {
        out.showStop = true;
        out.stopEnabled = !faltering;
        out.soundOff = (route == AudioRoute::None) && grant.hostSoundSupported;
        if (!isTv) {
            out.showSoundHere = true;
            out.soundHereOn = soundHeldHere;
            out.soundNotSupported = !grant.hostSoundSupported;
            out.soundHereEnabled = !faltering && grant.hostSoundSupported;
        }
        return;
    }

    if (effectiveVideo == PlaceKind::None && soundHeldHere && !isTv) {
        out.showSoundHere = true;
        out.soundHereOn = true;
        out.soundNotSupported = !grant.hostSoundSupported;
        out.soundHereEnabled = !faltering && grant.hostSoundSupported;
    }
}

} // namespace

PlaceKind parsePlaceKind(std::string_view wire) noexcept {
    if (wire == "self") { return PlaceKind::Self; }
    if (wire == "other") { return PlaceKind::Other; }
    if (wire == "cast") { return PlaceKind::Cast; }
    return PlaceKind::None;
}

AudioRoute parseAudioRoute(std::string_view wire) noexcept {
    if (wire == "picture") { return AudioRoute::Picture; }
    if (wire == "device") { return AudioRoute::Device; }
    if (wire == "none") { return AudioRoute::None; }
    return AudioRoute::Unknown;
}

EndedWhat parseEndedWhat(std::string_view wire) noexcept {
    if (wire == "picture") { return EndedWhat::Picture; }
    if (wire == "sound") { return EndedWhat::Sound; }
    return EndedWhat::Unknown;
}

SentBy parseSentBy(std::string_view wire) noexcept {
    return wire == "self" ? SentBy::Self : SentBy::Other;
}

AppRunState parseAppRunState(std::string_view wire) noexcept {
    if (wire == "starting") { return AppRunState::Starting; }
    if (wire == "running") { return AppRunState::Running; }
    return AppRunState::None;
}

PlayCardDecision derivePlayCard(PcLinkStatus link, const ScreenGrantInput& grant,
                                const ScreenStateInput& state, bool pendingTilePress, bool isTv) {
    PlayCardDecision out{};

    // Orphaned "self" from a prior process reads as nowhere until cleaned up.
    const bool orphanedVideo = state.videoOn == PlaceKind::Self && !state.holdsViewer;
    const bool orphanedAudio = state.audioOn == PlaceKind::Self && !state.holdsViewer;
    out.orphanSelfNeedsCleanup = orphanedVideo || orphanedAudio;
    const PlaceKind effectiveVideo = orphanedVideo ? PlaceKind::None : state.videoOn;
    const PlaceKind effectiveAudio = orphanedAudio ? PlaceKind::None : state.audioOn;
    out.pictureSelectedApp = effectiveVideo != PlaceKind::None && !state.currentAppId.empty();

    // 1. Session faltering: tiles disabled, actions remain visible but disabled.
    if (link == PcLinkStatus::Faltering) {
        out.status = CardStatus::StoppedResponding;
        out.mark = CardMark::Triangle;
        out.tone = CardTone::Warning;
        out.tilesEnabled = false;
        applyActions(grant, effectiveVideo, effectiveAudio, state.audioRoute, /*faltering=*/true,
                     isTv, out);
        return out;
    }

    // 2. Paired but not connected / connecting: tiles live; a tile press shows Starting…
    if (link == PcLinkStatus::NotConnected || link == PcLinkStatus::Connecting) {
        out.tilesEnabled = true;
        if (pendingTilePress) {
            out.status = CardStatus::Starting;
            out.mark = CardMark::Spinner;
            out.tone = CardTone::Primary;
        } else if (link == PcLinkStatus::NotConnected) {
            out.status = CardStatus::NotConnected;
            out.mark = CardMark::Ring;
            out.tone = CardTone::Muted;
        } else {
            out.status = CardStatus::Connecting;
            out.mark = CardMark::Spinner;
            out.tone = CardTone::Primary;
        }
        return out;
    }

    // 3. Unreachable PC states: copy PC card status & fix, disable tiles, hide actions.
    if (link != PcLinkStatus::Connected) {
        out.tilesEnabled = false;
        switch (link) {
        case PcLinkStatus::PcBusy:
            out.status = CardStatus::PcBusy;
            out.mark = CardMark::Triangle;
            out.tone = CardTone::Warning;
            out.fix = CardFix::TryAgain;
            return out;
        case PcLinkStatus::ConnectionLost:
            out.status = CardStatus::PcConnectionLost;
            out.mark = CardMark::Cross;
            out.tone = CardTone::Error;
            out.fix = CardFix::ReconnectNow;
            return out;
        case PcLinkStatus::Offline:
            out.status = CardStatus::Offline;
            out.mark = CardMark::Ring;
            out.tone = CardTone::Muted;
            out.fix = CardFix::None;
            return out;
        case PcLinkStatus::NotPaired:
            out.status = CardStatus::NotPaired;
            out.mark = CardMark::Ring;
            out.tone = CardTone::Warning;
            out.fix = CardFix::Pair;
            return out;
        case PcLinkStatus::NeedsPairing:
            out.status = CardStatus::NeedsPairing;
            out.mark = CardMark::Triangle;
            out.tone = CardTone::Warning;
            out.fix = CardFix::PairAgain;
            return out;
        case PcLinkStatus::IdentityChanged:
            out.status = CardStatus::IdentityChanged;
            out.mark = CardMark::Cross;
            out.tone = CardTone::Error;
            out.fix = CardFix::PairAgainTonal;
            return out;
        case PcLinkStatus::UpdateSatellite:
            out.status = CardStatus::UpdateSatellite;
            out.mark = CardMark::Cross;
            out.tone = CardTone::Error;
            out.fix = CardFix::HowToUpdate;
            return out;
        case PcLinkStatus::UpdateDish:
            out.status = CardStatus::UpdateDish;
            out.mark = CardMark::Cross;
            out.tone = CardTone::Error;
            out.fix = CardFix::UpdateDish;
            return out;
        case PcLinkStatus::Connected:
        case PcLinkStatus::Faltering:
        case PcLinkStatus::NotConnected:
        case PcLinkStatus::Connecting:
            break;
        }
    }

    // 4. Connected, but screen protocol/capability/grant unavailable.
    if (!grant.protocolSpeaksScreen) {
        out.status = CardStatus::NeedsSatelliteForScreen;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Muted;
        out.fix = isTv ? CardFix::HowToUpdate : CardFix::None;
        out.tilesEnabled = false;
        return out;
    }
    if (!grant.hostScreenSupported || grant.denyReason == proto::kHostDenyNotSupported) {
        out.status = CardStatus::ScreenNotSupported;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Muted;
        out.tilesEnabled = false;
        return out;
    }
    if (!grant.granted && grant.grantAsked) {
        out.tilesEnabled = false;
        if (grant.denyReason == proto::kHostDenyDisabledByHost) {
            out.status = CardStatus::ScreenOffOnPc;
            out.mark = CardMark::Triangle;
            out.tone = CardTone::Warning;
        } else {
            out.status = CardStatus::ScreenNotAvailable;
            out.mark = CardMark::Triangle;
            out.tone = CardTone::Warning;
        }
        return out;
    }

    // Actions follow picture/sound place independently of status.
    applyActions(grant, effectiveVideo, effectiveAudio, state.audioRoute, /*faltering=*/false, isTv,
                 out);
    out.tilesEnabled = true;

    // 5. Starting (an app is starting, or a tile press is awaiting convergence).
    if (state.currentAppState == AppRunState::Starting || pendingTilePress) {
        out.status = CardStatus::Starting;
        out.mark = CardMark::Spinner;
        out.tone = CardTone::Primary;
        return out;
    }

    // 6. Live picture place beats any prior ending.
    if (effectiveVideo == PlaceKind::Self && !isTv) {
        out.status = CardStatus::ShowingHere;
        out.mark = CardMark::Dot;
        out.tone = CardTone::Success;
        return out;
    }
    if (effectiveVideo == PlaceKind::Cast) {
        out.status = CardStatus::OnCastTarget;
        out.mark = CardMark::Dot;
        out.tone = CardTone::Success;
        out.castTargetName = state.castTargetName;
        return out;
    }
    if (effectiveVideo == PlaceKind::Other) {
        out.status = CardStatus::OnAnotherDevice;
        out.mark = CardMark::Dot;
        out.tone = CardTone::Success;
        return out;
    }

    // 7. Picture ending (server `ended` with what==picture, or client-local ending).
    if (effectiveVideo == PlaceKind::None) {
        if (state.localPictureEnding.has_value()) {
            applyEndingStatus(*state.localPictureEnding, out);
            return out;
        }
        if (state.hasEnded && state.endedWhat == EndedWhat::Picture) {
            applyEndingStatus(state.endedReason, out);
            return out;
        }
    }

    // 8. Default: Ready.
    out.status = CardStatus::Ready;
    out.mark = CardMark::Ring;
    out.tone = CardTone::Primary;
    return out;
}

SoundEndingNotice soundEndingNoticeFor(EndedWhat what, EndReason reason, bool isTv) noexcept {
    if (isTv || what != EndedWhat::Sound || reason == EndReason::None) {
        return SoundEndingNotice::None;
    }
    switch (reason) {
    case EndReason::TakenOver:
        return SoundEndingNotice::AnotherDeviceTookSound;
    case EndReason::CaptureFailed:
    case EndReason::EncoderFailed:
    case EndReason::ViewerFailed:
    case EndReason::CastTargetGone:
        return SoundEndingNotice::CouldNotPlaySound;
    case EndReason::ViewerLost:
    case EndReason::SessionClosed:
        return SoundEndingNotice::SoundConnectionLost;
    case EndReason::AppExited:
    case EndReason::LaunchFailed:
    case EndReason::Closed:
    case EndReason::AdminStopped:
    case EndReason::Stopped:
    case EndReason::DisabledByHost:
    case EndReason::Shutdown:
    case EndReason::Restarted:
    case EndReason::None:
        return SoundEndingNotice::SoundStopped;
    }
    return SoundEndingNotice::SoundStopped;
}

ScreenDeltaWrite writeForUserAct(UserAct act, const ScreenWriteContext& ctx,
                                 std::string_view targetId) {
    ScreenDeltaWrite out{};
    const auto attachViewer = [&]() {
        out.needsViewer = true;
        if (ctx.activeStreamId.has_value()) { out.keep = ctx.activeStreamId; }
    };

    switch (act) {
    case UserAct::PlayAppTile:
        out.app = std::string(targetId);
        if (ctx.isTv || ctx.videoOn == PlaceKind::None) {
            out.video = "self";
            attachViewer();
            if (ctx.audioRoute == AudioRoute::None) { out.audio = "picture"; }
        }
        return out;

    case UserAct::ShowHere:
        if (!ctx.hasCurrentApp) { out.app = "desktop"; }
        out.video = "self";
        attachViewer();
        if (ctx.audioRoute == AudioRoute::None) { out.audio = "picture"; }
        return out;

    case UserAct::ShowOnCast:
        if (!ctx.hasCurrentApp) { out.app = "desktop"; }
        out.video = std::string(targetId);
        return out;

    case UserAct::StopPicture:
    case UserAct::LeavePlaySurface:
        out.video = "none";
        return out;

    case UserAct::SoundHereOn:
        if (!ctx.hasCurrentApp) { out.app = "desktop"; }
        out.audio = "self";
        attachViewer();
        return out;

    case UserAct::SoundHereOff:
    case UserAct::SoundWithScreen:
        out.audio = "picture";
        return out;

    case UserAct::SoundOff:
    case UserAct::SystemStoppedSound:
        out.audio = "none";
        return out;

    case UserAct::AnotherPcTookMedia:
        if (ctx.videoOn == PlaceKind::Self) { out.video = "none"; }
        if (ctx.audioOn == PlaceKind::Self && ctx.audioRoute == AudioRoute::Device) {
            out.audio = "none";
        }
        return out;

    case UserAct::ReconcileOrphanedSelf:
        if (!ctx.holdsViewer) {
            if (ctx.videoOn == PlaceKind::Self) { out.video = "none"; }
            if (ctx.audioOn == PlaceKind::Self && ctx.audioRoute == AudioRoute::Device) {
                out.audio = "none";
            }
        }
        return out;
    }
    return out;
}

PlayPillDecision derivePlayPill(const PlayPillInput& input) noexcept {
    PlayPillDecision out{};
    if (input.appStarting || !input.hasFirstFrame) {
        out.status = PlayPillStatus::Starting;
        out.mark = CardMark::Spinner;
        out.tone = CardTone::Primary;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }
    if (input.viewerStalled) {
        out.status = PlayPillStatus::StoppedResponding;
        out.mark = CardMark::Triangle;
        out.tone = CardTone::Warning;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }
    if (input.cannotCapture) {
        out.status = PlayPillStatus::ScreenNotAvailable;
        out.mark = CardMark::Triangle;
        out.tone = CardTone::Warning;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }
    if (input.closingApp) {
        out.status = PlayPillStatus::Closing;
        out.mark = CardMark::Spinner;
        out.tone = CardTone::Primary;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }
    if (input.stillRunningTransient) {
        out.status = PlayPillStatus::StillRunning;
        out.mark = CardMark::Triangle;
        out.tone = CardTone::Warning;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }
    if (input.soundFailedTransient) {
        out.status = PlayPillStatus::CouldNotPlaySound;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Muted;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }
    if (input.soundOffTransient) {
        out.status = PlayPillStatus::SoundOff;
        out.mark = CardMark::Ring;
        out.tone = CardTone::Muted;
        out.visible = true;
        out.hideCursorInFullscreen = false;
        return out;
    }

    out.status = PlayPillStatus::Idle;
    const bool overlayActive = input.overlayOpen || input.menuOpen;
    const bool withinIdleWindow = input.nowMs < input.lastActivityMs ||
                                  (input.nowMs - input.lastActivityMs) < input.autoHideMs;
    if (!overlayActive) {
        // D-96: zero persistent chrome at rest over live streaming video; mouse movement
        // only unhides the fullscreen cursor on the same 4 s timer.
        out.visible = false;
        out.hideCursorInFullscreen = !withinIdleWindow && !input.confirmOpen;
        return out;
    }
    const bool keepOpen =
        input.hovered || input.focused || input.confirmOpen || input.screenReaderActive;
    out.visible = keepOpen || withinIdleWindow;
    out.hideCursorInFullscreen = !out.visible;
    return out;
}

PlayPillMenuDecision derivePlayPillMenu(AudioRoute audioRoute, PlaceKind audioOn,
                                        bool hostSoundSupported, bool isFullScreen,
                                        std::string_view currentAppId,
                                        std::string_view currentAppKind,
                                        bool mutedLocally) noexcept {
    PlayPillMenuDecision out{};
    out.showPictureFigures = true;
    out.isFullScreen = isFullScreen;
    out.showStop = true;

    const bool isDesktopApp =
        currentAppId.empty() || currentAppId == "desktop" || currentAppKind == "desktop";
    out.showCloseApp = !isDesktopApp;

    if (!hostSoundSupported) {
        out.soundAction = PillSoundAction::SoundNotSupported;
        return out;
    }
    const bool soundPlaysHere = audioOn == PlaceKind::Self && audioRoute != AudioRoute::None;
    if (soundPlaysHere) {
        out.soundAction = PillSoundAction::Mute;
    } else if (audioRoute == AudioRoute::None) {
        out.soundAction = mutedLocally ? PillSoundAction::Unmute : PillSoundAction::SoundWithScreen;
    } else {
        out.soundAction = PillSoundAction::SoundHere;
    }
    return out;
}

PlayEscapeAction resolvePlayEscape(bool confirmOpen, bool overlayOpen, bool isFullScreen) noexcept {
    if (confirmOpen) { return PlayEscapeAction::CloseDialog; }
    if (overlayOpen) { return PlayEscapeAction::DismissOverlay; }
    if (isFullScreen) { return PlayEscapeAction::ExitFullScreen; }
    return PlayEscapeAction::SummonOverlay;
}

namespace {

std::string formatCodecLabel(std::string_view codec) {
    if (codec == "hevc" || codec == "h265" || codec == "HEVC" || codec == "H265") { return "HEVC"; }
    if (codec == "h264" || codec == "avc" || codec == "H264" || codec == "H.264") {
        return "H.264";
    }
    if (codec == "av1" || codec == "AV1") { return "AV1"; }
    return std::string(codec);
}

std::string formatStrategyLabel(std::string_view strategy) {
    if (strategy == "virtual" || strategy == "Virtual" || strategy == "virtual_driver_encode" ||
        strategy == "virtual_capture") {
        return "Virtual";
    }
    if (strategy == "mirror" || strategy == "Mirror" || strategy == "physical_mirror") {
        return "Mirror";
    }
    return std::string(strategy);
}

std::string formatOneDecimal(double value) {
    char buf[32]{};
    const int n = std::snprintf(buf, sizeof(buf), "%.1f", value);
    return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string("0.0");
}

void appendDotPart(std::string& dst, std::string_view part) {
    if (part.empty()) { return; }
    if (!dst.empty()) { dst += " \xC2\xB7 "; }
    dst.append(part.data(), part.size());
}

} // namespace

TelemetryHudLines formatTelemetryHud(const TelemetryHudInput& input) {
    TelemetryHudLines lines{};

    if (input.width > 0 && input.height > 0) {
        lines.resolutionFps = std::to_string(input.width) + "x" + std::to_string(input.height);
        if (input.fps > 0) {
            appendDotPart(lines.resolutionFps, std::to_string(input.fps) + " fps");
        }
    } else if (input.fps > 0) {
        lines.resolutionFps = std::to_string(input.fps) + " fps";
    }

    const std::string codecLabel = formatCodecLabel(input.codec);
    const std::string strategyLabel = formatStrategyLabel(input.captureStrategy);
    appendDotPart(lines.codecStrategy, codecLabel);
    appendDotPart(lines.codecStrategy, strategyLabel);

    if (input.latencyUs != kUnknownUs) {
        const auto ms =
            static_cast<std::uint64_t>(std::llround(static_cast<double>(input.latencyUs) / 1000.0));
        appendDotPart(lines.latency, std::to_string(ms) + " ms");
    }
    if (input.roundTripUs != kUnknownUs) {
        const auto ms = static_cast<std::uint64_t>(
            std::llround(static_cast<double>(input.roundTripUs) / 1000.0));
        appendDotPart(lines.latency, "RTT " + std::to_string(ms) + " ms");
    }
    if (input.decodeUs != kUnknownUs) {
        const auto ms =
            static_cast<std::uint64_t>(std::llround(static_cast<double>(input.decodeUs) / 1000.0));
        appendDotPart(lines.latency, "dec " + std::to_string(ms) + " ms");
    }

    if (input.bitsPerSecond > 0U) {
        const double mbps = static_cast<double>(input.bitsPerSecond) / 1'000'000.0;
        appendDotPart(lines.bitrateLossAudio, formatOneDecimal(mbps) + " Mbps");
    }
    if (input.hasLossSample) {
        const double clamped = std::clamp(input.lossPercent, 0.0, 100.0);
        appendDotPart(lines.bitrateLossAudio, formatOneDecimal(clamped) + "% loss");
    }
    switch (input.audio) {
    case TelemetryAudioState::On:
        appendDotPart(lines.bitrateLossAudio, "Sound on");
        break;
    case TelemetryAudioState::Off:
        appendDotPart(lines.bitrateLossAudio, "Sound off");
        break;
    case TelemetryAudioState::Elsewhere:
        appendDotPart(lines.bitrateLossAudio, "Sound elsewhere");
        break;
    case TelemetryAudioState::NoSound:
        appendDotPart(lines.bitrateLossAudio, "No sound");
        break;
    }

    return lines;
}

ScreenSectionDecision deriveScreenSection(PcLinkStatus link, const ScreenGrantInput& grant,
                                          bool hasRememberedApps, bool pendingTilePress,
                                          CardStatus cardStatus) noexcept {
    ScreenSectionDecision out{};
    if (link != PcLinkStatus::Connected && link != PcLinkStatus::Faltering) {
        out.state = ScreenSectionState::NotAvailable;
        const bool liveRememberedLink =
            link == PcLinkStatus::NotConnected || link == PcLinkStatus::Connecting;
        out.showRememberedApps = liveRememberedLink && hasRememberedApps;
        out.showPendingStart = out.showRememberedApps && pendingTilePress;
        return out;
    }

    if (!grant.protocolSpeaksScreen) {
        out.state = ScreenSectionState::NeedsSatelliteForScreen;
        return out;
    }
    if (!grant.hostScreenSupported || grant.denyReason == proto::kHostDenyNotSupported) {
        out.state = ScreenSectionState::ScreenNotSupported;
        return out;
    }
    if (!grant.granted) {
        if (grant.denyReason == proto::kHostDenyDisabledByHost) {
            out.state = ScreenSectionState::ScreenOffOnPc;
        } else if (grant.grantAsked) {
            out.state = ScreenSectionState::ScreenNotAvailable;
        } else {
            out.state = ScreenSectionState::NotAvailable;
        }
        return out;
    }

    out.state = ScreenSectionState::Allowed;
    out.showFullControls = true;
    out.showStatusUnderAllowed = cardStatus != CardStatus::Ready;
    return out;
}

std::vector<std::string> selectAutoBindSlots(const std::vector<AutoBindCandidate>& candidates) {
    std::vector<std::string> picked;
    for (const auto& c : candidates) {
        const bool eligible =
            c.connected && c.bindable && !c.bound && !c.waitingForController && !c.slotId.empty();
        if (eligible) { picked.push_back(c.slotId); }
    }
    return picked;
}

std::string formatPictureFigures(int width, int height, int fps, std::uint64_t latencyUs) {
    if (width <= 0 || height <= 0) { return {}; }
    std::string out = std::to_string(width) + " \xC3\x97 " + std::to_string(height);
    if (fps > 0) { out += " \xC2\xB7 " + std::to_string(fps) + " fps"; }
    if (latencyUs != kUnknownUs) {
        const auto ms =
            static_cast<std::uint64_t>(std::llround(static_cast<double>(latencyUs) / 1000.0));
        out += " \xC2\xB7 " + std::to_string(ms) + " ms";
    }
    return out;
}

namespace {

PipelineDisplayKind classifyDisplayStrategy(std::string_view wire) noexcept {
    if (wire == "virtual_driver_encode" || wire == "virtual_capture") {
        return PipelineDisplayKind::VirtualDisplay;
    }
    if (wire == "physical_mirror") { return PipelineDisplayKind::PhysicalMonitor; }
    return PipelineDisplayKind::Unknown;
}

PipelineDynamicRange classifyDynamicRange(std::string_view wire) noexcept {
    if (wire == "hdr10") { return PipelineDynamicRange::Hdr10; }
    if (wire == "sdr") { return PipelineDynamicRange::Sdr; }
    return PipelineDynamicRange::Unknown;
}

PipelineSoundKind classifySoundStrategy(std::string_view wire) noexcept {
    if (wire == "virtual_sink") { return PipelineSoundKind::VirtualSound; }
    if (wire == "loopback_shared") { return PipelineSoundKind::SharedSpeakers; }
    return PipelineSoundKind::Unknown;
}

} // namespace

HostPipelineDecision deriveHostPipeline(const HostPipelineInput& input) noexcept {
    HostPipelineDecision out{};

    out.displayKind = classifyDisplayStrategy(input.streamDisplayMode);
    if (out.displayKind == PipelineDisplayKind::Unknown) {
        out.displayKind = classifyDisplayStrategy(input.streamStrategyActive);
    }
    if (out.displayKind == PipelineDisplayKind::Unknown) {
        out.displayKind = classifyDisplayStrategy(input.capsDisplayStrategyActive);
    }
    if (out.displayKind == PipelineDisplayKind::Unknown) {
        out.displayKind = classifyDisplayStrategy(input.capsDisplayStrategyConfigured);
    }

    out.dynamicRange = classifyDynamicRange(input.streamHdr);
    if (out.dynamicRange == PipelineDynamicRange::Unknown) {
        if (input.capsHdrActive.has_value()) {
            out.dynamicRange =
                *input.capsHdrActive ? PipelineDynamicRange::Hdr10 : PipelineDynamicRange::Sdr;
        } else if (input.capsHdrMode == "sdr") {
            out.dynamicRange = PipelineDynamicRange::Sdr;
        } else if (input.capsHdrMode == "hdr10" || input.capsHdrMode == "auto") {
            out.dynamicRange =
                input.capsHdr10Supported ? PipelineDynamicRange::Hdr10 : PipelineDynamicRange::Sdr;
        }
    }

    if (input.capsHostSoundSupported) {
        out.soundKind = classifySoundStrategy(input.streamSoundStrategy);
        if (out.soundKind == PipelineSoundKind::Unknown) {
            out.soundKind = classifySoundStrategy(input.capsSoundStrategyActive);
        }
        if (out.soundKind == PipelineSoundKind::Unknown) {
            out.soundKind = classifySoundStrategy(input.capsSoundStrategyConfigured);
        }
    }

    out.softwareEncoder = input.streamSoftwareEncoder.value_or(input.capsSoftwareEncoder);
    const bool hasAnyPart = out.displayKind != PipelineDisplayKind::Unknown ||
                            out.dynamicRange != PipelineDynamicRange::Unknown ||
                            out.soundKind != PipelineSoundKind::Unknown;
    out.visible = hasAnyPart && (input.hasHostMetadata || !input.streamDisplayMode.empty() ||
                                 !input.streamStrategyActive.empty() || !input.streamHdr.empty() ||
                                 !input.streamSoundStrategy.empty());
    return out;
}

std::string formatHostPipelineSummary(const HostPipelineDecision& decision,
                                      const HostPipelineLabels& labels) {
    if (!decision.visible) { return {}; }
    std::string out;
    const auto appendPart = [&out](std::string_view part) {
        if (part.empty()) { return; }
        if (!out.empty()) { out += " \xC2\xB7 "; }
        out.append(part.data(), part.size());
    };

    if (decision.displayKind == PipelineDisplayKind::VirtualDisplay) {
        appendPart(labels.virtualDisplay);
    } else if (decision.displayKind == PipelineDisplayKind::PhysicalMonitor) {
        appendPart(labels.physicalMonitor);
    }

    if (decision.dynamicRange == PipelineDynamicRange::Hdr10) {
        appendPart(labels.hdr10);
    } else if (decision.dynamicRange == PipelineDynamicRange::Sdr) {
        appendPart(labels.sdr);
    }

    if (decision.soundKind == PipelineSoundKind::VirtualSound) {
        appendPart(labels.virtualSound);
    } else if (decision.soundKind == PipelineSoundKind::SharedSpeakers) {
        appendPart(labels.sharedSpeakers);
    }
    return out;
}

} // namespace dish::screen
