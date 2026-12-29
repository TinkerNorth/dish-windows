// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Qt6 QJsonDocument serializer for the `dish-diagnostics.v1` support bundle,
// USB descriptor interfaces, and `usb-descriptors-v1` pad captures. Header
// stays Qt-free so dish_composer may include it directly.

#pragma once

#include "core/diagnostics/DiagnosticsBundle.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"

#include <string>
#include <vector>

namespace dish::source {

// Serializes the complete `dish-diagnostics.v1` bundle with host aliasing and
// recursive snapshot scrubbing.
std::string buildDiagnosticsBundle(const composer::BundleFacts& facts);

// Serializes a `usb-descriptors-v1` controller capture as compact JSON object text.
std::string captureJsonString(const diagnostics::UsbHardwareFacts& hardware,
                              const std::vector<diagnostics::RestReport>& reports);

// Serializes USB interface/endpoint descriptors as compact JSON array text.
std::string interfacesJsonString(const std::vector<diagnostics::UsbInterface>& interfaces);

} // namespace dish::source
