// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless projection helpers assembling core/diagnostics::BundleFacts from
// narrow live subsystem snapshots (Layer-L7).

#pragma once

#include "Models/Models.h"
#include "Network/MoonlightManager.h"
#include "composer/ConnectionsComposer.h"
#include "composer/DiagnosticsSessionCoordinator.h"
#include "core/controllerdb/AttachedRecords.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "core/diagnostics/WriteVerdict.h"
#include "core/input/HidTransport.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/usb/UsbDeviceGateway.h"

#include <QString>

#include <functional>
#include <optional>

namespace dish {
class SlotRouter;
} // namespace dish

namespace dish::input {
class GamepadInputProcessor;
class SDLGamepadBridge;
} // namespace dish::input

namespace dish::net {
class WifiConnection;
} // namespace dish::net

namespace dish::source {
class PadTestOutcomeStore;
} // namespace dish::source

namespace dish::source::audio {
class SpeakerPlayoutEngine;
} // namespace dish::source::audio

namespace dish::qml {

using AttachedIdentityLookup =
    std::function<std::optional<controllerdb::AttachedIdentity>(const QString& slotId)>;
using CachedCatalogLookup =
    std::function<std::optional<models::CatalogDto>(const QString& connectionId)>;
using DirectDeviceLookup =
    std::function<std::optional<source::usb::UsbDeviceInfo>(const QString& slotId)>;
using DirectWriteLookup =
    std::function<std::optional<diagnostics::WriteVerdict>(const QString& slotId)>;

bool satelliteIsOlder(const net::WifiConnection& conn);

std::optional<composer::BundleOutput>
buildBundleOutput(const models::ControllerSlot& slot, const SlotRouter* router,
                  const source::audio::SpeakerPlayoutEngine& speakerEngine);

composer::BundleController buildBundleController(
    const models::ControllerSlot& slot, const AttachedIdentityLookup& attachedIdentity,
    const DirectDeviceLookup& directDeviceFor, const DirectWriteLookup& lastDirectWrite,
    const source::PadTestOutcomeStore& padOutcomes, const input::GamepadInputProcessor& processor,
    const SlotRouter* router, const source::audio::SpeakerPlayoutEngine& speakerEngine,
    const input::SDLGamepadBridge* bridge);

composer::BundleSession buildBundleSession(const net::WifiConnection& conn,
                                           const CachedCatalogLookup& cachedCatalog,
                                           const AttachedIdentityLookup& attachedIdentity);

composer::BundleHost
buildBundleSatellite(const composer::ConnectionRow& link, const net::WifiConnection* conn,
                     const CachedCatalogLookup& cachedCatalog,
                     const AttachedIdentityLookup& attachedIdentity,
                     const composer::DiagnosticsSessionCoordinator* diagnosticsSession);

composer::BundleHost buildBundleMoonlight(const net::MoonlightHostRow& row,
                                          const QString& serverAppVersion,
                                          const QList<models::MoonlightBinding>& bindings,
                                          const AttachedIdentityLookup& attachedIdentity);

std::string diagnosticsStringsLocale();
composer::BundleControllerDb
bundleControllerDbOf(const source::controllerdb::ControllerDbStatus& status);
std::string_view
diagnosticsCaptureStateToken(const std::optional<diagnostics::CaptureProgress>& progress);
QString writeDiagnosticsBundleFile(const composer::BundleFacts& facts);

} // namespace dish::qml
