// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Where every Qt socket to a host in the house is made: a satellite, a Moonlight host, a PC to
// wake. None of them uses a proxy. Left alone, Qt asks Windows for one at a socket's first
// connection or datagram: with "Automatically detect settings" on, which is Windows' default, that
// searches the network for up to a second on the calling thread. A proxy that is found would be
// handed the traffic for a PC next door, and an HTTP proxy cannot carry a datagram at all.
//
// A request to the internet keeps the system's proxy and is not made here: the update check and
// download (update/HttpGateways.cpp) and the controller database (ControllerDbGateway.cpp). ARCH-10
// in scripts/check-architecture.py holds the rest of src/ to this.

#pragma once

#include <QNetworkProxy>
#include <QObject>

namespace dish::source::net {

template <typename Socket> Socket* lanSocket(QObject* parent = nullptr) {
    auto* const socket = new Socket(parent);
    socket->setProxy(QNetworkProxy::NoProxy);
    return socket;
}

} // namespace dish::source::net
