// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Probes whether the route to a target IPv4 address traverses Ethernet or Wi-Fi
// via Win32 iphlpapi.dll (GetBestInterfaceEx + GetIfEntry2), behind an
// injectable callback seam so tests never invoke Win32 networking APIs.

#pragma once

#include <QString>

#include <functional>

namespace dish::source::net {

using LinkKindProbeFn = std::function<QString(const QString& targetIp)>;

// Returns "ethernet" or "wifi" for the best OS route to `targetIp`.
QString probeLinkKindForTargetIp(const QString& targetIp);

} // namespace dish::source::net
