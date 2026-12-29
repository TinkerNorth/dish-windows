// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol v5 wire constants, dynamic 16-slot capacity, privacy-isolated
// "elsewhere" occupancy math, and mouse-control denial classification (D-66).

#include "core/diagnostics/WireCounters.h"
#include "core/model/Protocol.h"
#include "core/reducer/SlotOccupancy.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

namespace proto = dish::proto;
namespace reducer = dish::reducer;
namespace diag = dish::diagnostics;

TEST_CASE("Protocol v5, v6, v7, and v8 constants match Satellite byte-for-byte",
          "[protocol][v5][v6][v7][v8]") {
    CHECK(proto::kProtocolVersion == 8);
    CHECK(proto::kProtocolVersionMin == 1);
    CHECK(proto::kMsgPointer == 0x0016U);
    CHECK(proto::kMsgPointerRefused == 0x0017U);
    CHECK(proto::kMsgScreenState == 0x0018U);
    CHECK(proto::kMsgKeyboard == 0x0019U);
    CHECK(proto::kMsgText == 0x001AU);
    CHECK(proto::kMsgPointerAbs == 0x001BU);
    CHECK(proto::kMsgPointerRel == 0x001CU);
    CHECK(proto::kMsgTouch == 0x001DU);
    CHECK(proto::kMsgPen == 0x001EU);
    CHECK(proto::kMsgClipboard == 0x001FU);
    CHECK(proto::kMsgSessionMode == 0x0020U);
    CHECK(proto::kScreenEpochPayloadBytes == 4);
    CHECK(proto::kDefaultScreenUdpPort == 9880);
    CHECK(proto::kSessionPointerPayloadBytes == 18);
    CHECK(proto::kPointerRefusedPayloadBytes == 1);
    CHECK(proto::settledSpeaksSessionPointer(5));
    CHECK(proto::settledSpeaksSessionPointer(6));
    CHECK_FALSE(proto::settledSpeaksSessionPointer(4));
    CHECK_FALSE(proto::settledSpeaksSessionPointer(1));
    CHECK(proto::settledSpeaksScreen(6));
    CHECK_FALSE(proto::settledSpeaksScreen(5));
    CHECK(proto::kHostDenyDisabledByHost == "disabledByHost");
    CHECK(proto::kHostDenyNotSupported == "notSupported");
    CHECK(proto::kScreenCodeNotGranted == "SCREEN_NOT_GRANTED");
}

TEST_CASE("Dynamic slot capacity lifts the legacy 4-slot cap up to 16 on Satellite",
          "[protocol][v5][slots]") {
    CHECK(reducer::clampSatelliteSlotCapacity(0) == 16);
    CHECK(reducer::clampSatelliteSlotCapacity(-1) == 16);
    CHECK(reducer::clampSatelliteSlotCapacity(4) == 4);
    CHECK(reducer::clampSatelliteSlotCapacity(8) == 8);
    CHECK(reducer::clampSatelliteSlotCapacity(16) == 16);
    CHECK(reducer::clampSatelliteSlotCapacity(32) == 16);
    CHECK(reducer::kMoonlightMaxControllers == 4);
}

TEST_CASE("Satellite privacy isolation computes otherSlots strictly from total - popcount(bitmap)",
          "[protocol][v5][privacy]") {
    CHECK(reducer::ownSlotsCount(0x0000U) == 0);
    CHECK(reducer::ownSlotsCount(0x0005U) == 2);
    CHECK(reducer::ownSlotsCount(0xFFFFU) == 16);

    // 5 total active on PC, 2 belong to this client -> 3 elsewhere (never named).
    CHECK(reducer::otherSlotsCount(5, 0x0005U) == 3);
    // Clamped to 0 if stale bitmap transiently exceeds totalActive.
    CHECK(reducer::otherSlotsCount(1, 0x000FU) == 0);
    CHECK(reducer::otherSlotsCount(0, 0x0000U) == 0);
    CHECK(reducer::otherSlotsCount(-2, 0x0000U) == 0);
}

TEST_CASE("Mouse-control denial separates disabledByHost (P17) from notSupported (P25)",
          "[protocol][v5][mouse]") {
    using reducer::classifyMouseControlStatus;
    using reducer::MouseControlStatus;
    using reducer::mouseControlStatusToken;

    CHECK(classifyMouseControlStatus(true, "") == MouseControlStatus::Granted);
    CHECK(classifyMouseControlStatus(false, "disabledByHost") ==
          MouseControlStatus::DisabledByHost);
    CHECK(classifyMouseControlStatus(false, "notSupported") == MouseControlStatus::NotSupported);
    CHECK(classifyMouseControlStatus(false, "backendUnavailable") ==
          MouseControlStatus::BackendUnavailable);
    CHECK(classifyMouseControlStatus(false, "denied") == MouseControlStatus::Denied);
    CHECK(classifyMouseControlStatus(false, "somethingElse") == MouseControlStatus::Unknown);

    CHECK(mouseControlStatusToken(MouseControlStatus::DisabledByHost) == "disabledByHost");
    CHECK(mouseControlStatusToken(MouseControlStatus::NotSupported) == "notSupported");
}

TEST_CASE("WireCounters maps MSG_POINTER (0x0016) to SentKind::Pointer without altering schema",
          "[protocol][v5][diagnostics]") {
    diag::WireCounters counters;
    counters.countSent(proto::kMsgPointer);
    counters.countSent(proto::kMsgTouchpad);
    const auto snap = counters.counts();
    CHECK(snap.sent[static_cast<std::size_t>(diag::SentKind::Pointer)] == 2U);
}
