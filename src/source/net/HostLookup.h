// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The addresses behind a PC's name. With a silent DNS server Windows goes on asking for ten
// seconds, so here a lookup has the time a request to the PC has.

#pragma once

#include <QString>
#include <QStringList>

#include <functional>

class QObject;

namespace dish::net {

// Gets a name's addresses as text, none when it has none.
using LookupDone = std::function<void(const QStringList& addresses)>;
// Looks `host` up off the calling thread and calls `done` on `context`'s, never once `context` is
// destroyed.
using HostLookup = std::function<void(const QString& host, QObject* context, LookupDone done)>;
// Calls `fn` once after `delayMs`, unless `context` is destroyed first.
using After = std::function<void(int delayMs, QObject* context, std::function<void()> fn)>;

inline constexpr int kLookupMs = 5000;

// `ask`, but a name still being looked for after kLookupMs has no address. `done` is called once.
HostLookup withinBudget(HostLookup ask, After after);

// The running app's lookup: Windows, within that time.
void lookUpHost(const QString& host, QObject* context, LookupDone done);

} // namespace dish::net
