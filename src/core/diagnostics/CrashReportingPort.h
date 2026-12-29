// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure abstract crash-reporting seam so dish_composer (CrashReportingController)
// depends only on dish_pure_core while the concrete SentryCrashReportingBackend
// lives in dish_io (src/source/system/CrashReportingBackend.{h,cpp}).

#pragma once

namespace dish::composer {

class CrashReportingBackend {
  public:
    virtual ~CrashReportingBackend() = default;
    virtual void setEnabled(bool enabled) = 0;
};

using ICrashReportingBackend = CrashReportingBackend;

} // namespace dish::composer
