// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/MultiStreamSessionReducer.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("MultiStreamSessionReducer Law MS-1: HTTP 201 viewer survives stale legacy GET",
          "[reducer][multistream][v8]") {
    MultiStreamPcState st{};
    st.speaksV8 = true;
    st.screenGranted = true;

    ActiveV8Stream created{};
    created.streamId = "s-42";
    created.mediaStreamId = 42U;
    created.displayId = "virtual:disp-1";
    created.hasVideo = true;
    created.hasAudio = true;
    created.createdAtMs = 10'000;
    st = applyHttp201StreamCreated(st, created);
    CHECK(st.phase == MultiStreamPhase::LiveHere);

    // Follow-up legacy GET returns video.on="none", hasStream=false within grace window -> KEEP!
    CHECK(reconcileViewerOnLegacyState(st, LegacyVideoOn::None, false, false, 11'500) ==
          ViewerReconcileAction::Keep);
    // Still listed in multiStream after grace window -> KEEP!
    CHECK(reconcileViewerOnLegacyState(st, LegacyVideoOn::None, false, true, 30'000) ==
          ViewerReconcileAction::Keep);
    // Removed from multiStream after grace window -> STOP!
    CHECK(reconcileViewerOnLegacyState(st, LegacyVideoOn::None, false, false, 30'000) ==
          ViewerReconcileAction::Stop);
}

TEST_CASE("MultiStreamSessionReducer Laws MS-2..5: Sound-Alone integrity, privacy-safe discovery, "
          "least-privilege Guest, SCREEN_NOT_GRANTED-only revoke, and D-112 CTAs",
          "[reducer][multistream][v8]") {
    // Least-privilege Guest default (ERR-WIRE-07).
    CHECK(parseCallerRole("") == CallerRole::Guest);
    CHECK(parseCallerRole("viewer") == CallerRole::Guest);
    CHECK(parseCallerRole("admin") == CallerRole::Admin);

    // Exact 403 revocation semantics (ERR-WIRE-08).
    CHECK(shouldRevokeScreenGrantForRestError(403, "SCREEN_NOT_GRANTED"));
    CHECK_FALSE(shouldRevokeScreenGrantForRestError(403, "TAKEOVER_REQUIRES_ADMIN"));
    CHECK_FALSE(shouldRevokeScreenGrantForRestError(403, "FORBIDDEN"));
    CHECK_FALSE(shouldRevokeScreenGrantForRestError(403, ""));
    CHECK_FALSE(shouldRevokeScreenGrantForRestError(503, "SCREEN_NOT_GRANTED"));

    // Virtual display driver readiness: both "current" and "newer" are ready (ERR-WIRE-10).
    VirtualDisplayDriverState vdd{};
    vdd.installed = true;
    vdd.versionState = "current";
    CHECK(isVirtualDisplayDriverReady(vdd));
    vdd.versionState = "newer";
    CHECK(isVirtualDisplayDriverReady(vdd));
    vdd.versionState = "outdated";
    CHECK_FALSE(isVirtualDisplayDriverReady(vdd));

    // Law MS-2: Sound-Alone never emits video on live PATCH.
    MultiStreamPcState soundOnly{};
    soundOnly.speaksV8 = true;
    soundOnly.phase = MultiStreamPhase::SoundAlone;
    soundOnly.ownStream = ActiveV8Stream{"s-sound", 99U, "", false, true, "device_only", "", 100};
    CHECK_FALSE(shouldIncludeVideoOnLivePatch(soundOnly));

    // Law MS-3: Privacy-safe other-viewer detection works with empty streams[].
    MultiStreamPcState other{};
    other.speaksV8 = true;
    other.otherActiveVideoStreams = 1U;
    other.activeViewerCount = 2U;
    other.canStartSeparateScreen = true;
    CHECK(hasOtherActiveViewer(other));
    const auto cta = derivePlayCta(other);
    CHECK(cta.primary == StreamCtaKind::JoinStream);
    CHECK(cta.secondary == StreamCtaKind::StartNewScreen);
    CHECK_FALSE(cta.showBareStopButton);
    CHECK(cta.closeAppConfirmsViewerCount);
    CHECK(cta.confirmViewerCount == 2U);

    // Law MS-5: Non-destructive Leave preserves app and supports Sound-Alone PATCH.
    MultiStreamPcState self{};
    self.speaksV8 = true;
    self.phase = MultiStreamPhase::LiveHere;
    self.ownStream = ActiveV8Stream{"s-7", 7U, "display-0", true, true, "with_stream", "", 100};
    CHECK(leaveStreamAction(self, /*keepSoundAlone=*/false) == LeaveStreamKind::DeleteV8KeepApp);
    CHECK(leaveStreamAction(self, /*keepSoundAlone=*/true) == LeaveStreamKind::PatchV8SoundAlone);
    const auto selfCta = derivePlayCta(self);
    CHECK(selfCta.primary == StreamCtaKind::ReturnToStream);
    CHECK(selfCta.secondary == StreamCtaKind::LeaveStream);
}
