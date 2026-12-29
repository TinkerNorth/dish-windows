// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure stateless projections from PcScreenView to MultiStreamReducer state,
// MultiStreamInfoView, and deduplicated CastTargetView rows (zero QVariant*,
// zero tr()).

#pragma once

#include "composer/MultiStreamTypes.h"
#include "core/reducer/MultiStreamSessionReducer.h"

#include <QString>

#include <vector>

namespace dish::composer::multistream_proj {

dish::reducer::MultiStreamPcState buildReducerState(const PcScreenView& snap, bool speaksV8,
                                                    bool isMoonlightHost, bool localPlayOpen);

MultiStreamInfoView buildMultiStreamInfo(const PcScreenView& snap, bool speaksV8,
                                         bool isMoonlightHost);

std::vector<CastTargetView> dedupeCastTargets(const PcScreenView& snap, bool isMoonlightHost);

models::ScreenQuickSettingsPostDto
buildQuickSettingsPostDto(const dish::screen::ResolvedStreamSettings& r, bool includeAllExplicit,
                          bool audioOnly = false);

} // namespace dish::composer::multistream_proj
