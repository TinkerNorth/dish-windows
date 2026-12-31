// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SDL's drivers for real controllers. Every executable that links HermeticPads.cpp starts with them
// off.

#pragma once

namespace dish::test {

void leaveRealPadsAlone();

// For a measurement, which has to run as Dish does. Before SDL starts.
void letRealPadsIn();

} // namespace dish::test
