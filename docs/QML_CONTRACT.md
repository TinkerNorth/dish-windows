# QML contract

The exposure surface between the C++ core and the Qt Quick UI. Everything the
QML tree may read or call is listed here; anything not listed is private to
C++ and the UI must not reach for it.

The companion documents are [`QML_UI_KIT.md`](QML_UI_KIT.md) for the component
kit and the design tokens, and [`ARCHITECTURE.md`](ARCHITECTURE.md) for the
layering the surface sits on top of.

## How the surface is reached

Three names are in scope for QML:

| Name | What it is | Import |
|---|---|---|
| `App` | [`AppViewModel`](../src/qml/AppViewModel.h), the one model surface | `import Dish.Chrome` |
| `Theme` | the colour palette | `import Dish.Chrome` |
| `Tokens` | the non-colour design tokens | `import Dish.Chrome` |

All three are singletons of the `Dish.Chrome` module, alongside `ChromeBridge`
(the frameless-window and Play-window bridge, used by `Main.qml`,
`WindowTitleBar.qml`, `ScreenPlayWindow.qml`, `ScreenPlaySurface.qml`, and
`PlayCommandOverlay.qml`).
[`QmlEntryPoint::runQmlApp`](../src/qml/QmlEntryPoint.cpp) registers each one by
instance, because this target's LTCG strips the generated
`QQmlModuleRegistration` initializer and a declarative-only name would never
reach the engine.

`SlotListModel` and `ConnectionListModel` are also registered uncreatable under
`Dish.Chrome`, so a delegate can name the type. You rarely need to: bind
`App.slotModel` or `App.connectionModel` straight into a `ListView.model`.

### How the names reach the tooling

Registering by instance is a runtime act, so on its own it tells `qmllint`
nothing. Every name is therefore also declared declaratively, which is what puts
it in the module's generated `qmltypes`. `Theme`, `Tokens` and `ChromeBridge`
carry `QML_NAMED_ELEMENT` on the bridge classes themselves. `App`,
`SlotListModel` and `ConnectionListModel` are declared from
[`ForeignTypes.h`](../src/qml/chrome/ForeignTypes.h) with `QML_FOREIGN` instead,
because those three live in `dish_core`, which links no Qml;
`qt_extract_metatypes(dish_core)` is what lets `qmltyperegistrar` read their
meta-objects. The result is that `App.statusText` is a statically resolved
property read rather than an unqualified lookup. `App`'s `create()` hands back
the instance `runQmlApp` registered, so the two registrations vend one object
however the engine resolves the name.

Nothing is downgraded: CI runs `qmllint` with every category at its default
level, `unqualified` included. Any name a page reads has to exist in the
`qmltypes`, and a page that reads `App` has to `import Dish.Chrome` for it.
Do not add a context property; anything new goes on `App`.

## `App` properties

`AppViewModel` is a thin adapter. Every property is a re-projection of state
already derived in a C++ store or composer, and every method forwards verbatim.
It adds no behaviour of its own.

### Header and counts

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `statusText` | `string` | `stateChanged` | Dashboard headline: "No connections yet", "\<n\> remembered", the single live server label, or "\<n\> online". |
| `summaryText` | `string` | `stateChanged` | Header sub-line: "Tap Manage to add one", "\<n\> remembered", "\<n\> of \<m\> online". |
| `onlineCount` | `int` | `stateChanged` | Connections whose link is `Connected`. |
| `connectionCount` | `int` | `stateChanged` | Total remembered plus live connections. |
| `slotCount` | `int` | `stateChanged` | Rows in `slotModel`, mirrored so a binding never pokes the model for a count. |
| `unboundControllerCount` | `int` | `stateChanged` | Connected, bindable, unbound physical controllers. Home hides Available controllers at zero. |
| `boundSlotCount` | `int` | `stateChanged` | Slots currently bound to a connection. |
| `streamingSlotCount` | `int` | `stateChanged` | Slots bound **and** whose link is `Connected`. The same pure `composer::streamingSlotCount` rule the wake controller keys its hold on, so the header, the streaming pill and the quit confirm cannot disagree. |
| `firstOnlineName` | `string` | `stateChanged` | Label of the first `Connected` connection; empty when none. |
| `foundCount` | `int` | `discoveredChanged` | Size of the FOUND list, after the one-spot exclusion below. |
| `keepAwakeReach` | `string` | `stateChanged` | How far the hold currently reaches: `off`, `system` (the machine only), `display` (machine and screen). Derived by `composer::WakeStateComposer` from the preferences, the streaming count and controller activity, so it reports what is actually being asked for. Drives the streaming pill's suffix and the quit confirm's body. |
| `micIndicator` | `string` | `stateChanged` | The app-wide microphone chip: `hidden` (no bound pad has an armed mic), `live` (at least one armed mic is delivering), `muted` (armed, and every armed mic is muted). Folded by `core/reducer/MicIndicatorState.h` from the same `AudioSlotFacts` the capture engine reads, so it cannot disagree with the engine. The shell renders it beside the streaming pill on every page. |
| `busy` | `bool` | `stateChanged` | A controller is registering. |
| `defaultPadSlotId` | `string` | `stateChanged` | The pad the setup wizard adopts when nothing seeded it; `""` with no pads. |

Header sub-lines are assembled in QML from these primitives, so the wording
stays in the `qsTr` catalogues. Pages own their own copy; see the per-page
`headerSub` bindings.

### Telemetry

Sampled about once a second off the input processor.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `eventsPerSec` | `int` | `telemetryChanged` | Input events per second. |
| `sendsPerSec` | `int` | `telemetryChanged` | Wire sends per second. |
| `totalSent` | `qulonglong` | `telemetryChanged` | Cumulative reports sent since launch. |

### Collections

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `slotModel` | `SlotListModel*` | CONSTANT | One row per controller slot. See below. |
| `connectionModel` | `ConnectionListModel*` | CONSTANT | One row per derived connection. See below. |

The property is `slotModel`, not `slots`: `slots` is the `Q_SLOTS` keyword and
moc strips it.

### Discovery and pairing

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `discoveredServers` | `list` | `discoveredChanged` | The FOUND list, as JS objects `{ name, ip, udpPort, pairPort, httpPort, machineId, source, id, tier, discovered, remembered, pairing }`. `source` is the discovery-source label ("UDP broadcast", "mDNS", "mDNS + broadcast"), empty for a remembered PC without a key that is offline (`discovered: false`). |
| `scanning` | `bool` | `scanningChanged` | A discovery scan is in flight. Gate the Scan button on it. |
| `pairingActive` | `bool` | `stateChanged` | The model parked a pairing target. Open the pairing sheet on the rising edge, and call `clearPairingTarget()` before showing it. |
| `pairingServerName` | `string` | `stateChanged` | Display name of the parked target; empty when `!pairingActive`. |
| `pairingServerId` | `string` | `stateChanged` | Stable id of the parked target. Capture it, with the name, **before** `clearPairingTarget()`; the sheet needs it for both pairing paths. |
| `satellitePinDigits` | `int` | CONSTANT | How many digits the satellite's own PIN has (4, `reducer::kSatellitePinDigits`). The sheet's cells, its paste filter and its submit gate read it. |
| `reversePairingPhase` | `string` | `reversePairingChanged` | `"idle"` / `"awaiting"` / `"approved"` / `"declined"` / `"timedout"`. |
| `reversePairingPin` | `string` | `reversePairingChanged` | The 4-digit PIN to show while `awaiting`. Stays set on the terminal phases so the sheet can keep showing it; cleared on the next `requestReversePairing` or `cancelReversePairing`. |
| `reversePairingServerName` | `string` | `reversePairingChanged` | Name, or ip when unnamed, of the server being reverse-paired. Empty when `idle`. |

**The one-spot rule.** A box gets exactly one row in the UI, and its section
follows its pairing record (`trust`), never its live link state. A server this
device holds no key for (`trust == notPaired`) — whether seen by a scan or
remembered offline, and while pairing is in flight — stands in
`discoveredServers` and has no `connectionModel` row. Once it is paired (and
even if it later refuses this device, `trust == refused`) it has a
`connectionModel` row, and its reachability shows as that row's chip, not as a
duplicate FOUND entry.

### Emulate catalog lifecycle

The catalog fetch is an `AsyncState<CatalogDto, CatalogError>`. These three
project it so the type picker can tell loading from empty from failed.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `emulateLoading` | `bool` | `emulateStateChanged` | A catalog GET is in flight with nothing cached. |
| `emulateError` | `string` | `emulateStateChanged` | Localizable failure text; empty when there is no error. |
| `emulateStale` | `bool` | `emulateStateChanged` | The types on screen come from a prior success. |

### Settings

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `themeMode` | `int` (RW) | `themeModeChanged` | `0` Light, `1` Dark, `2` System. |
| `crashReportingEnabled` | `bool` (RW) | `crashReportingChanged` | Crash-reporting opt-out. Default on. |
| `runInBackground` | `bool` (RW) | `runInBackgroundChanged` | Whether closing the window hides it behind the tray icon instead of quitting. Default on; only takes effect while `trayAvailable`. |
| `trayAvailable` | `bool` | `trayAvailableChanged` | The shell accepted the notification-area icon. False means a close has to quit, and the Settings row says so. |
| `railCollapsed` | `bool` (RW) | `railCollapsedChanged` | The nav rail's persisted collapse state. The title-bar hamburger writes it. |
| `lightbarFollowGame` | `bool` (RW) | `lightbarChanged` | Light-bar forwarding: true is "Follow game", false is "Off". |
| `keepAwakeMode` | `int` (RW) | `keepAwakePrefsChanged` | `0` Never, `1` While playing (streaming **and** a controller actuated inside the idle window), `2` While connected (streaming, however long the pad sits still). Out-of-range reads back as `1`: a bad value must never pin the machine awake. |
| `keepAwakeTimeoutMinutes` | `int` (RW) | `keepAwakePrefsChanged` | Minutes of stillness before mode `1` lets go. Clamped to 1..180 on both read and write, so a hand-edited config cannot produce a zero-minute or unbounded window. Inert in modes `0` and `2`. |
| `keepDisplayAwake` | `bool` (RW) | `keepAwakePrefsChanged` | Whether the hold covers the screen as well as the machine. Default off: forwarding a pad needs the machine, not the panel. Widens a hold; never creates one. |
| `onboardingNeeded` | `bool` | `onboardingNeededChanged` | The first-run welcome has not completed. Flips false after `markOnboardingComplete()`. |
| `appVersion` | `string` | CONSTANT | The CMake project version. |
| `controllerDbChecksEnabled` | `bool` (RW) | `controllerDbChanged` | "Check for controller updates automatically". Default on. Off means no request for the controller list leaves the PC, `checkControllerDbNow()` included. |
| `controllerDb` | `map` | `controllerDbChanged` | `{ bundledVersion, activeVersion, source, lastCheckAtMs, lastCheckResult, checking }`. `source` is `bundled` / `cache`; `lastCheckAtMs` is `0` and `lastCheckResult` `""` before any check, else `upToDate` / `updated` / `offline` / `invalid` / `off`: `offline` when no reply came or its status was not 200 or 304 (a 404, a 429, a server error), `invalid` only for bytes that arrived and did not verify. Settings and Diagnostics both word it through `shared/ControllerDbVocabulary.qml`. |
| `machineModel` | `string` | CONSTANT | This PC's model as the diagnostics file names it (firmware manufacturer and product), `Unknown PC` when the firmware names none. |
| `osVersion` | `string` | CONSTANT | The Windows release and kernel version, `Windows 11 Version 24H2 (10.0.26100)`. |
| `reportReady` | `bool` | `reportReadyChanged` | Every live Satellite has answered the snapshot request `prepareReport()` sent, or let it time out; until then "Preview file" and "Continue in your mail app" wait. |
| `controllerCapture` | `QVariantMap` | `controllerCaptureChanged` | "Capture this controller" for the pad last asked for: `{ slotId, state }`, `state` one of `idle`, `capturing`, `captured`, `failed`. |
| `donateSponsorsUrl` | `string` | CONSTANT | GitHub Sponsors URL. |
| `donateKofiUrl` | `string` | CONSTANT | Ko-fi URL. |
| `donateBmacUrl` | `string` | CONSTANT | Buy Me a Coffee URL. |

### Auto-updater

Tokens and numbers only; every word is composed in QML so it stays in the
`qsTr` catalogues. `docs/PACKAGING.md` section 5 has the behaviour.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `updatePhase` | `string` | `updateChanged` | `disabled` / `idle` / `checking` / `upToDate` / `available` / `downloading` / `verifying` / `ready` / `failed`. |
| `updateVersion` | `string` | `updateChanged` | The target version, `""` when there is nothing to offer. |
| `updateProgress` | `double` | `updateChanged` | `0..1`, or `-1` for indeterminate (verifying, or a download with no length). |
| `updateReceivedText` | `string` | `updateChanged` | Bytes received so far, formatted. |
| `updateTotalText` | `string` | `updateChanged` | The download's size, formatted. |
| `updateErrorToken` | `string` | `updateChanged` | `""` / `offline` / `http` / `manifestInvalid` / `corrupt` / `diskFull` / `io` / `stalled` / `applyFailed`; empty in every phase but `failed`. |
| `updateNotesUrl` | `string` | `updateChanged` | The manifest's release-notes URL. |
| `updateRequired` | `bool` | `updateChanged` | The running build is below the manifest's `minimumSupportedVersion`. |
| `updatePortable` | `bool` | `updateChanged` | No uninstaller beside the exe: check and notify only, never download or apply. |
| `updateMeteredDeferred` | `bool` | `updateChanged` | A download is waiting for an unmetered connection. |
| `updateLastCheck` | `QDateTime` | `updateChanged` | Invalid means never checked. |
| `updatedFromVersion` | `string` | `updateChanged` | The one-shot "updated to" moment: the version this run upgraded from, `""` once acknowledged. |
| `updateChecksEnabled` | `bool` (RW) | `updatePrefsChanged` | "Check for updates automatically". |
| `updateAutoDownload` | `bool` (RW) | `updatePrefsChanged` | Download an offered update without asking. |

### Bluetooth radio

Two facts, not one, because an absent adapter and a switched-off radio need
different copy and only the second has an action.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `bluetoothPresent` | `bool` | `bluetoothChanged` | A Bluetooth-class device exists. True even when the radio is switched off. |
| `bluetoothEnabled` | `bool` | `bluetoothChanged` | A radio handle opened. |

`bluetoothPresent && !bluetoothEnabled` reads "Bluetooth is off" and offers
`openBluetoothSettings()`. `!bluetoothPresent` reads "no adapter" and offers no
button. Neither ever blocks the setup wizard, because USB still works.

### Apply sequencer

One step per real asynchronous action, so the UI can show which one is running
and how long it has been running.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `applyInFlight` | `bool` | `applyChanged` | A binding apply is running. |
| `applyConnectionState` | `string` | `applyChanged` | `"pending"` / `"active"` / `"done"` / `"failed"` / `"skipped"`, for the USB-path step. |
| `applyDestinationState` | `string` | `applyChanged` | Same vocabulary, for the REST round trip. |
| `applyElapsedMs` | `int` | `applyChanged` | Milliseconds on the **current** step. Show the slow hint past 4000. |
| `applyCancellable` | `bool` | `applyChanged` | True only while the Connection step is active. |

### Diagnostics: the input inspector

Republished at the inspector's 33 ms poll while an inspection is armed (see
`startInputInspection` below), and only when a value moved.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `inputSnapshot` | `map` | `inputSnapshotChanged` | The armed slot's last input: `{ hasReport, buttons, extButtons, lx, ly, rx, ry, lt, rt, hasMotion, gyroX, gyroY, gyroZ, accelX, accelY, accelZ, hasTouch, finger0, finger0X, finger0Y, finger1, finger1X, finger1Y, touchClick, rightClick, wheel }`. The report is the one that went on the wire, after the dead zones. `buttons` are wire-button tokens (`dpadUp`, `a`, `leftShoulder`, `micMute` and so on) and `extButtons` the protocol 4 extended-button tokens (`rightPaddle1`, `misc1`, `leftPadClick`, `rightGripTouch` and so on), each in wire-bit order; `rightClick` and `wheel` are the pointer frame's right button and wheel step (120 a notch); sticks read -1..1 with +y up, triggers and touch 0..1, the gyro in deg/s and the accelerometer in g. A `has*` flag is false until the pad has produced that input, and the fields behind it are then absent. `{}` while nothing is armed. |
| `stickTest` | `map` | `stickTestChanged` | `{ phase, kind, secondsLeft }` plus, once a test has finished, `{ samples, driftLeft, driftRight, suggestedDeadzone, reachLeft, reachRight, circularityLeftKnown, circularityLeft, circularityRightKnown, circularityRight }`. `phase` is `idle` / `running` / `done`, `kind` is `drift` / `range`, and every figure is a fraction (0.12 is 12%). The tests measure the sticks as the pad sent them, before the dead zones. `samples == 0` means the pad sent nothing during the test. |

### Screen, sound and apps (D-91 / D-94 / D-96)

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `playWindowOpen` | `bool` | `screenStateChanged` | True while picture is directed to this PC (`video == "self"` or starting/closing on this PC), driving `Main.qml`'s lazy `ScreenPlayWindow` loader. |
| `playWindowState` | `map` | `screenStateChanged` | Snapshot for `ScreenPlayWindow`, `PlayCommandOverlay`, `PlayStatusBanner`, and `PlayTelemetryHud`: `{ open, pcId, pcLabel, appId, appKind, appName, appStarting, hasFirstFrame, viewerStalled, cannotCapture, closingApp, stillRunningTransient, appStillRunning, stillRunningAppId, stillRunningAppName, soundFailedTransient, soundOffTransient, mutedLocally, hostSoundSupported, pillSoundAction, soundAction, pictureFigures, showCloseApp, hdrActive, videoWidth, videoHeight, videoFps, codec, captureStrategy, latencyUs, roundTripUs, decodeUs, bitsPerSecond, hasLossSample, lossPercent, audioTelemetryState, telemetryLine1, telemetryLine2, telemetryLine3, telemetryLine4 }`. |
| `hasActiveScreenOrSound` | `bool` | `screenStateChanged` | True while this PC holds a live picture window or standalone PC sound, so K-7's quit guard and tray presentation know that quitting stops active screen or sound. |
| `playTelemetryHudEnabled` | `bool` | `playTelemetryHudEnabledChanged` | Opt-in live 2 Hz telemetry HUD toggle (`play_telemetry_hud_enabled`, Off by default). |
| `reversePairingServerId` | `string` | `reversePairingChanged` | Stable id of the Satellite currently in reverse pairing; empty when idle. |
| `reversePairingRemainingSec` | `int` | `reversePairingChanged` | Whole seconds left in the Path B approval window, updated at 1 Hz for `PairingDialog` and `PcDetailPage`. |

## `App` signals

| Signal | Args | Meaning |
|---|---|---|
| `stateChanged` | | Header, slot, connection or pairing state moved. |
| `slotRatesChanged` | | Only the measured rates changed. Update the retained binding rows. |
| `telemetryChanged` | | Telemetry numbers moved (about 1 Hz). |
| `errorMessage` | `string message` | Transient one-shot failure. The shell's toast host listens; pages do not need to. |
| `actionToast` | `string message, string severity, string actionLabel, string actionToken` | Transient toast carrying a single action button (such as Undo for D-91 bindings made by playing). The shell's toast host calls `App.invokeToastAction(actionToken)` on click and `App.dismissToastAction(actionToken)` when dismissed without invoking. |
| `discoveredChanged` | | The FOUND list moved: a scan landed, or the connection-row id set changed so the one-spot exclusion has to be re-read. |
| `scanningChanged` | | The `scanning` flag flipped. |
| `reversePairingChanged` | | A reverse-pairing transition. NOTIFY for all three `reversePairing*` properties. |
| `emulateStateChanged` | | The catalog fetch moved. |
| `themeModeChanged` | | `themeMode` moved. |
| `crashReportingChanged` | | `crashReportingEnabled` moved. |
| `runInBackgroundChanged` | | `runInBackground` moved. |
| `trayAvailableChanged` | | `trayAvailable` moved. |
| `showWindowRequested` | | The tray item asked for the window: `show()`, `raise()`, `requestActivate()`. |
| `quitRequested` | | The tray item's Quit: run `requestQuit()`, the one real quit path. |
| `quitScreenStopFinished` | | Fired after `prepareQuitStopScreen()` finishes sending its stop request or its bounded quit-flush timeout elapses, allowing `Main.qml` to call `Qt.quit()`. |
| `onboardingNeededChanged` | | `onboardingNeeded` flipped. |
| `railCollapsedChanged` | | `railCollapsed` flipped. |
| `lightbarChanged` | | `lightbarFollowGame` flipped. |
| `keepAwakePrefsChanged` | | Any of the three keep-awake preferences moved. One signal for the group, like the update pair. |
| `pausedWhileLidClosed` | | One-shot, after a resume: the sleep began (or went on) with the lid closed while a slot was streaming. The shell raises one **warning** toast. Windows clears the keep-awake hold when the lid starts sleep, so this is the truth, not a failure. |
| `deadzonesChanged` | | Deadzone device rows or their values moved. Re-pull `deadzoneDevices()`. |
| `bluetoothChanged` | | The radio presence/enabled pair moved. |
| `pairingSucceeded` | | One-shot: a connection reached `Connected` after a pair. The pairing sheet may close on it. Best effort. |
| `pairingFailed` | `string serverId, string reasonToken` | A forward PIN was rejected. `reasonToken` is `"wrongPin"` / `"versionMismatch"` / `"unreachable"` / `"pending"`. Match `serverId` against the sheet's own target before showing anything; the sheet stays open and marks the field inline. `errorMessage` also fires, and that duplication is intended. |
| `applyChanged` | | Any apply field moved. |
| `applyFinished` | `bool ok, string reasonToken, bool directFellBack` | Terminal, fired exactly once per run. `reasonToken` is `""` on success, else `"slotGone"` / `"hostUnreachable"` / `"bindRejected"` / `"cancelled"`. `directFellBack` means the Direct claim did not land and the pad streams over Standard: raise a **warning**, never an error. |
| `rawInputCaptured` | `string slotId, int kind, int index, int value` | A raw joystick input was observed for the slot currently capturing. `kind` is `0` axis, `1` button, `2` hat; `index` is the raw source index; `value` is the axis int16, `1` for a button, or the `SDL_HAT_*` bitmask for a hat. Fires only for the capturing slot. |
| `diagnosticsLogChanged` | | The flight recorder logged something. Re-pull `diagnosticsLog()`. |
| `controllerDbChanged` | | `controllerDb` or `controllerDbChecksEnabled` moved. |
| `testOutcomesChanged` | | An answer to "Did it work?" was recorded. Re-pull `lastTestOutcome()` and `controllerRecordFacts()`. |
| `reportReadyChanged` | | `reportReady` moved. |
| `controllerCaptureChanged` | | `controllerCapture` moved. |
| `diagnosticsMailHandedOff` | `bool viaMailClient`, `string fileName` | After `sendReport`: `true` when the mail client took the message, `false` when the `mailto:` fallback opened. Explorer shows the file either way, since a mail app may leave it out; `fileName` is the file, which the page names. |
| `inputSnapshotChanged` | | `inputSnapshot` moved. |
| `stickTestChanged` | | `stickTest` moved. |
| `benchChanged` | | A bench run started, stepped, ended or was answered, or the microphone test's level moved. Re-pull `benchState()`. |
| `moonlightHostsChanged` | | The Moonlight host list moved (discovery, pairing, or a phase transition). Re-pull `moonlightHosts()`. |
| `moonlightPairingFinished` | `string id, bool ok` | The terminal edge of a Moonlight pairing for host `id`. |
| `moonlightAppsChanged` | `string id` | A fresh app list landed for host `id`; `moonlightApps()` now answers for it. |
| `updateChanged` | | Any auto-updater property moved. |
| `updatePrefsChanged` | | `updateChecksEnabled` or `updateAutoDownload` moved. |
| `updateNotice` | `string token, string version` | A toast-worthy update moment: `ready` / `available` / `unsupported` / `updated`, once per version per session. A failed periodic check never fires it; it lives in Settings. |
| `screenStateChanged` | | Any PC's Protocol 6 screen/sound state, remembered grant list, Play card row, Cast target list, or Play window state moved. Re-pull `playCards()`, `pcScreenDetail(pcId)`, and `playWindowState`. Never emitted by the 1 Hz latency tick. |
| `raisePlayWindowRequested` | | A user action (`Show here` or launching an app while the Play window is already open) asked the existing `ScreenPlayWindow` to restore from minimized and come to the front. |

## `App` methods

### Home and session controls

`savedConnectionCards(availableOnly)` returns saved Satellite and paired
Moonlight rows keyed by `pcKey` (transport and connection ID). Pass false to
keep inventory order. Home passes true to omit full live PCs and order the
rest by confirmed local binding count, then ready and disconnected PCs.
Move retained rows in place. Populate both transports' fields in the first
list entry so a later PC can expose every role to the delegate.
`connectionModel.nonLatencyChanged` updates the
inventory. `connectionModel.latencyChanged` only patches a Satellite's
`latencyText` via `latencyTextFor(connectionId)`.

For a live binding, `bindingFeatures(slotId)` returns `toPc` and `fromPc`
feature keys using the current route and binding settings. The mic requires
an armed, unmuted input. A waiting card keeps the reason and hides live values.

`bindingRates(slotId)` returns `gamepadHz`, `gamepadHzLive` and `motionHz`
for the one-second rate patch. `sessionHeaderSummary()` supplies only live,
connecting or recovering destinations. The shell hides both modes when its
entries are empty.

### Cards and details

Home reads bindings, Controllers reads hardware, and Connections reads PCs.
Only the binding editor holds a draft. A controller preference applies on
change. A successful address edit returns the identity to use from then on.

| Method | Returns or effect |
|---|---|
| `bindingCards()` | One row per binding keyed by `slotId`. Includes the destination identity, label, controller name and battery, emulation, slot number and capacity, rates and latency, `statusKey`, `fixToken` and `primaryToken`. Refresh on structural changes and patch latency and rates separately. |
| `slotDetail(slotId)` | For a satellite, `boundLive` requires a connected PC and confirmation of the current controller. A refusal sets `canRetryBinding` so the editor can resubmit an unchanged draft. `savedForXboxController` is 1 to 4 for a Moonlight binding of a pad on XInput, whose saved binding belongs to that place and not to the pad; 0 for every other. |
| `controllerCards()` | Hardware rows keyed by `slotId`, with connection path, battery, hardware status, supported features and a binding summary. The summary links to the editor. |
| `bindingContextMenuItems(fixToken)` | Ordered `{ id, group, destructive }` entries for the binding and its recovery action. |
| `controllerContextMenuItems(connected, bound, bindable, registering, pathSupported, directDesired, claimInProgress)` | The same entry shape for hardware actions and navigation. |
| `lightbarEnabledFor(slotId)`, `setLightbarEnabled(slotId, on)` | Read or immediately change the per-controller light bar preference, resolving the current slot after a path change. |
| `pcTelemetry(pcId)` | Satellite diagnostics plus `kind`, `backendName`, `serverVersion`, `wireSent` and `wireRecv`. Moonlight returns `id`, `kind`, `live`, `phase`, `boundSlots`, `maxControllers` and `appVersion`. Unknown IDs return an empty map. |
| `editConnectionAddress(pcId, address, udpPort = 0)` | Returns `{ ok, newId, errorToken }`. A successful move carries the bindings to the new address. |

### Slots and bindings

| Method | Args | Effect |
|---|---|---|
| `bindSlot(slotId, connectionId)` | `string, string` | Bind a slot to a connection. |
| `unbindSlot(slotId)` | `string` | Unbind the slot. |
| `setSlotPath(slotId, choice)` | `string, string` | Force the slot's USB input path: `"standard"` (SDL or XInput owns the pad), `"direct"` (raw-HID claim), `"auto"` (clear the override and let the resolution policy decide). No-op when the slot has no resolvable `(vid, pid)`. The slot roles refresh on the next `stateChanged`. Gate the control on the `pathSupported` role. |
| `availableConnectionsForSlot(slotId)` | `string` → `list` | Connections this slot may bind to, as `{ connectionId, label, dotColor, glyph }`. Computed by the pure `reducer::connectionsVisibleInPicker`: connections bound to another slot are excluded, live unbound ones are offered, and the slot's own current binding is held over even when offline. Read it once when a chooser opens; there is no NOTIFY. Gate a Bind button on this list being non-empty, not on `connectionModel.count`. |

### Emulation types

Two families: keyed on an existing binding, and keyed on a destination for a pad
that is not bound yet. The setup wizard and the binding editor need the second,
because the slot-keyed reads vend nothing before a binding exists.

| Method | Args | Effect |
|---|---|---|
| `refreshEmulate(slotId)` | `string` | Kick a best-effort catalog refresh for the slot's bound satellite. |
| `emulateTypes(slotId)` | `string` → `list` | Offerable types as `{ type:int, slug, name, shortName, description, known:bool }`. Empty when the slot is unbound or no catalog is cached. |
| `emulateCurrentType(slotId)` | `string` → `int` | The wire type id to pre-select: user override, else hardware class, else Xbox. |
| `refreshEmulateForHost(connectionId)` | `string` | The destination-keyed refresh. |
| `emulateTypesForHost(connectionId)` | `string` → `list` | The destination-keyed type list, same shape. |
| `emulateCurrentTypeForHost(connectionId, slotId)` | `string, string` → `int` | The destination-keyed pre-selection. |
| `setControllerType(slotId, type)` | `string, int` | Apply the choice and re-attach the slot so the new descriptor is sent. |

### Discovery, connect, pair

| Method | Args | Effect |
|---|---|---|
| `startDiscovery()` | | Begin a satellite discovery scan. |
| `isScanning()` | → `bool` | Point-in-time scan flag. Prefer the reactive `scanning` property for bindings. |
| `discoveredServers()` | → `list` | The FOUND list as an explicit re-pull. Prefer the reactive property. |
| `requestWindowClose()` | → `bool` | The close policy. True means hide the window and return; false means run the leave guard and the keep-awake confirm as before. Not a query: a true answer spends the one-time "still running" balloon. |
| `setWindowVisible(visible)` | `bool` | Published from `onVisibleChanged`; the tray item's presentation is derived from it. |
| `toggleAllMics()` | | The mic chip's click: mutes every armed slot when `micIndicator` is `live`, unmutes every armed slot when it is `muted`, a no-op when `hidden`. All-or-nothing, like the chip's one state; each slot goes through the same door as `toggleSlotMicMute`. |
| `discoverySourceFor(serverId)` | `string` → `string` | The discovery-source label, addressable by id. |
| `connectByServerId(serverId)` | `string` | Connect to the discovered server with that stable id. Resolved out of the live list, so it cannot act on a stale index; a no-op when not found. |
| `reconnectConnection(connectionId)` | `string` | Reconnect a **remembered** satellite without a rescan and without re-pairing; the key persists. If the id is in the current scan it connects the fresh endpoint, otherwise it kicks a discovery relearn and tries the last-known endpoint now. Gate on the row **not** being `liveLink`. |
| `disconnectConnection(connectionId)` | `string` | Graceful disconnect of a live session **without** forgetting: the row and the pairing key survive. Gate on the row's `liveLink`. |
| `forgetConnection(connectionId)` | `string` | Forget a remembered connection: unbinds its slots and drops the key, the PIN and the row. |
| `pairByServerId(serverId, pin)` | `string, string` | Submit the satellite's 4-digit PIN for the discovered server with that stable id. Watch `pairingFailed` and `errorMessage` for failure, `isPairingInFlight` for the spinner. |
| `isPairingInFlight(serverId)` | `string` → `bool` | A pair request is in flight for that server id. |
| `clearPairingTarget()` | | Drop the one-shot pairing trigger. Call before opening the pairing sheet to avoid re-entry. |
| `requestReversePairing(serverId)` | `string` | Start host-initiated pairing: the dish shows a 4-digit PIN and the operator approves on the satellite. A second call cancels the first. |
| `cancelReversePairing()` | | Abort an in-flight reverse pair. Safe when idle. |

**Both pairing paths run at once.** Forward pairing is the operator reading a
PIN off the dish and typing it here. Reverse pairing is the inverse: the dish
shows a PIN and the operator approves on the satellite. The sheet runs both
simultaneously, and no tap gates either one.

On open it calls `cancelReversePairing()` (a stale phase from an earlier sheet
must not leak in) and then `requestReversePairing(server.id)` immediately, so
the operator is notified the moment the sheet opens. The 4-digit field stays
typeable throughout as the live fallback, submitting through `pairByServerId`.
Show the reverse block only while `reversePairingPhase !== "idle"`: an
unresolvable id leaves the phase idle and the sheet degrades to forward-only,
which is what a parked target whose satellite has left the scan looks like. On
`"approved"`, close. On `"declined"` or `"timedout"`, show the reason and offer
a new code. The poll budget is about two minutes, and a momentary network blip
during the wait does not abort it.

### Input tuning

| Method | Args | Effect |
|---|---|---|
| `deadzoneDevices()` | → `list` | Per-device rows `{ id, name, hasGyro, stickFlat, triggerFlat, forwardMotion }`. Re-pull on `deadzonesChanged`. |
| `setDeadzones(deviceId, stickFlat, triggerFlat)` | `string, int, int` | Persist the per-device override and push it into the live processor. |
| `setMotionEnabled(deviceId, on)` | `string, bool` | Persist motion forwarding, keyed by device id. |
| `motionEnabledFor(slotId)` | `string` → `bool` | The read seam for the same flag. A binding draft seeds from this rather than from the default, so applying cannot silently re-enable gyro the user turned off. |
| `slotRemap(slotId)` | `string` → `map` | The slot's effective raw-joystick remap: the stored override, else the default layout. Returns `{}` for a slot with no resolvable identity, which includes SDL-recognised game controllers and USB-direct synthetics. See the shape below. |
| `assignSlotInput(slotId, target, kind, index)` | `string, string, int, int` | Apply a capture result through the pure `withAssignment` helper and persist it. The store pushes into the live bridge, so it takes effect on the next report with no re-attach. |
| `setSlotInvert(slotId, which, on)` | `string, string, bool` | Flip a stick Y-invert flag. `which` is `"leftY"` or `"rightY"`. |
| `resetSlotRemap(slotId)` | `string` | Drop the stored override and clear it in the live bridge. |
| `startInputCapture(slotId)` | `string` | Arm capture and point the filter at that slot. Calling it for another slot re-points the filter. An axis fires only on a deliberate move, buttons on press, hats on a non-centred direction, so a resting pad never self-assigns. |
| `stopInputCapture()` | | Disarm capture. Call it when the user leaves the page. Safe when idle. |

`slotRemap` returns, with every index a raw source index and `-1` meaning
unassigned:

```js
{
  a, b, x, y,
  dpadUp, dpadDown, dpadLeft, dpadRight,
  leftShoulder, rightShoulder, back, start, leftThumb, rightThumb,   // int
  leftStickX, leftStickY, rightStickX, rightStickY, hatIndex,        // int
  leftTrigger, rightTrigger,        // { kind: "axis"|"button", index: int }
  invertLeftY, invertRightY         // bool
}
```

`assignSlotInput`'s `target` is one of `a`, `b`, `x`, `y`, `dpadUp`,
`dpadDown`, `dpadLeft`, `dpadRight`, `leftShoulder`, `rightShoulder`, `back`,
`start`, `leftThumb`, `rightThumb`, `leftStickX`, `leftStickY`, `rightStickX`,
`rightStickY`, `leftTrigger`, `rightTrigger`. Pass `kind` and `index` through
from `rawInputCaptured` verbatim. A trigger target tags its source from `kind`:
an axis capture becomes an analogue axis, a button capture becomes digital
full-scale-on-press. A hat capture on a dpad target routes the dpad to that hat;
a button capture routes that direction to the button. An unknown `target` is a
no-op, for forward compatibility.

The Configure-controls page drives that set in one shape. On open, read
`slotRemap(slotId)` and render which raw source each output reads plus the
invert toggles; `{}` means this slot takes no raw-joystick remap, so show the
not-remappable note instead. To reassign an output, call
`startInputCapture(slotId)`, prompt for the input, and on
`rawInputCaptured(slotId, kind, index, value)` call
`assignSlotInput(slotId, target, kind, index)` for the output being edited, then
`stopInputCapture()` and re-pull `slotRemap`. Always call `stopInputCapture()`
when leaving the page, or capture keeps streaming.

### Capability

```qml
App.capabilityForCandidate(slotId, type, hostKind, hostId,
                           desiredPath, motionOn, rumbleOn, touchpadMode)
```

`hostKind` is `"satellite"` or `"bluetooth"`. `hostId` is the stable satellite
id, and `""` means no destination chosen. `desiredPath` is `"standard"` or
`"direct"`. `touchpadMode` is `0` off, `1` pad, `2` mouse.

It returns seven rows in the fixed render order
`gamepad · triggers · motion · touchpad · mouse · rumble · lightbar`, each:

```js
{ feature, inOk, linkOk, typeOk, hostOk, verdict, failingLayer, hasFailingLayer }
```

`feature`, `verdict` and `failingLayer` are lowercase tokens. The C++ never
vends a sentence; QML localizes.

| `verdict` | Meaning | Render |
|---|---|---|
| `available` | Every layer carries it and the user has it on. | check, `Theme.success` |
| `unavailable` | A layer refuses it. `failingLayer` names the **first**: `input`, `link`, `type` or `host`. | cross, plus the reason line for that layer |
| `off` | Every layer carries it and the **user** switched it off. | "Off", plus a pointer at the switch |
| `pending` | The host or its catalog is unresolved. | em dash. **Never a cross**: a guessed "unsupported" is worse than no table. |

| Method | Returns |
|---|---|
| `typeFeatureSummary(hostId, type)` | `[{ feature, supported }]` for the type-preview pills. Empty while the catalog is unresolved. |
| `catalogResolvedFor(hostId)` | `false` means every capability row reads `pending`. |

### Host accounting, and the stale-slot-id trap

| Method | Returns |
|---|---|
| `hostBoundSlotCount(connectionId)` | Registered local controllers on Satellite, or routed controllers on Moonlight. Satellite PC details, session entries and destination candidates use this value for `ownSlots`. Pending or refused bindings remain editable in `boundControllers`. If a failed type change leaves the original controller registered, it still occupies one slot. |
| `hostSlotCapacityFor(connectionId)` | Per-host dynamic capacity (up to `16` on Satellite from `maxControllers`, `4` on Moonlight). Compose "\<n\> slots free" in QML, and **never assert a slot number before `applyBinding` allocates one**. |
| `hostOtherSlotCount(connectionId)` | Slots held on that PC by other devices (`max(0, totalActive - popcount(activeBitmap))`), shown only as aggregate `"elsewhere"` counts. |
| `displacedSlotName(connectionId)` | The pad a bind would push off a full host; `""` when there is room. |
| `resolveSlotIdForBind(slotId)` | The slot id re-resolved by `(vid, pid)`; `""` when the pad is gone. A Direct claim **retires** the framework slot id and publishes a synthetic twin, so an id a page opened with can be stale by the time the user presses Bind. |
| `isVerifiedModel(slotId)` | The raw-HID report layout for this model is known rather than guessed. Drives the Direct card's "Layout guessed" chip. Always `false` over Bluetooth. |

### Draft settings

| Method | State |
|---|---|
| `touchpadModeFor(connectionId)` → `"off"` / `"pad"` / `"mouse"` | Real. Per-satellite store; `"pad"` when never picked, the routing the runtime forwards then. A stored mouse pick reads `"off"` while mouse mode is unavailable, which it is on this client. |
| `setTouchpadMode(connectionId, mode)` | Real. |
| `steamTrackpadsFor(slotId)` → `"none"` / `"2015"` / `"2026"` | Real. Which Steam Controller's trackpads the slot's pad has (the Direct model table); `"none"` for every other pad. A slot with trackpads shows the Trackpads row instead of the host's Touchpad routing, and its Apply leaves the host's touchpad pick alone. |
| `trackpadPickFor(slotId)` → `"stick"` / `"pad"` / `"mouse"` / `"off"` | Real. The pick in force: the per-slot store where the model offers it, else the model's default (2015 `stick`, 2026 `pad` when the bound type has a touch surface, else `off`), held to what the bound type and host carry. |
| `trackpadPickChoicesFor(slotId)` → list of pick tokens | Real. What the picker lists: the 2015 pad's four, the 2026 pad's three (no `stick`: it has a real right stick), without `mouse` while mouse mode is unavailable on this client. Empty for a pad with no trackpads. |
| `trackpadPickDraftModeFor(slotId)` → `0` / `1` / `2` | Real. The draft `touchpadMode` the pick in force stands for, so the capability matrix shows a Steam slot's surface as its pick says. |
| `setTrackpadPick(slotId, pick)` | Real. Persists the pick, hands it to the pad's decoder and re-declares the slot. A token outside the four is ignored. |
| `touchpadRoutingFor(slotId)` → `"off"` / `"pad"` / `"mouse"` | Real. What the slot's binding declares, from the runtime's own answer: a satellite descriptor's touchpad mode, or for a Moonlight binding whether its arrival carries the touchpad (`"pad"`). The binding strip reads this, never the pick. |
| `rumbleEnabledFor(slotId)` | Real. Per-slot store; `true` when never switched. A draft seeds from it, so applying cannot silently turn rumble back on. |
| `setRumbleEnabled(slotId, on)` | Real. Off stops the slot's motors at once and turns every rumble a host sends it into a stop; the descriptor still offers rumble, as on Android. |

### Apply

```qml
App.applyBinding(slotId, connectionId, type, desiredPath,
                 motionOn, rumbleOn, touchpadMode)
App.cancelApply()
```

`applyBinding` is the only write either binding surface makes. The setup
wizard's first four pages call no setter at all; every answer lands in the
draft and travels with this one call. It:

1. re-resolves the slot id, and fails immediately with `"slotGone"` if the pad
   went away;
2. switches the USB path only if it actually differs, budgeting **20 s**. A
   claim that times out is a fallback to Standard, not a failure: the run
   continues and `directFellBack` comes back true;
3. writes the type, motion and touchpad mode, then binds, budgeting **8 s**.
   The touchpad mode is the host's, shared by every pad bound there: `-1`
   (`BindingDraft.touchpadKeep`) leaves it alone, for a binding that carries
   neither the touchpad nor the mouse;
4. emits `applyChanged()` on every move and `applyFinished(...)` exactly once.

For Satellite, the Destination step waits for the controller reply for the
current descriptor. An accepted controller must match the requested type,
including Xbox (`0`). No free slots yields `hostFull`. Other refusals yield
`bindRejected`, even if the PC kept the old controller running.

`cancelApply()` is accepted only while `applyCancellable`. Aborting a claim
drops back to Standard, which is safe. The REST round trip cannot be
half-applied and offers no escape.

On success, pop to Home and toast. On failure, **stay**: the draft is intact,
the reason goes in a toast, and the primary action is live again. The wire
renders as `transmitting`, never `live`, until success, because showing a
connection that never existed is worse than showing none.

### Moonlight hosts

The sibling of the satellite surface, for Sunshine, Apollo and Wolf hosts. Every
state is a token QML localizes and colours; nothing here is a sentence.

| Method | Returns / effect |
|---|---|
| `moonlightHosts()` | Rows `{ id, name, ip, paired, discovered, phase }`; `phase` is `idle` / `pairing` / `paired` / `connecting` / `streaming` / `faltering` / `failed`. Re-pull on `moonlightHostsChanged`. |
| `moonlightScanning()` | Whether a Moonlight discovery is running. |
| `startMoonlightDiscovery()` | Browse for hosts. |
| `addMoonlightHost(ip, name)` | Add a host by address. |
| `pairMoonlightHost(id, pin)` | Start pairing with the PIN the person types on the host; `moonlightPairingFinished` reports the end. |
| `cancelMoonlightPairing(id)` | Back out of a pairing, which otherwise parks on the host until someone types the PIN. |
| `moonlightPairingPin()` | A fresh four-digit code, generated in C++ because a PIN is security-relevant. |
| `connectMoonlightHost(id, appId)`, `disconnectMoonlightHost(id)`, `forgetMoonlightHost(id)` | Start a session running `appId`, end it, or forget the host. |
| `refreshMoonlightApps(id)`, `moonlightApps()`, `setMoonlightApp(id, appId, appName)` | Ask the host for its apps (rows `{ id, title }` arrive on `moonlightAppsChanged`), read them, and remember the pick for the next launch. |
| `moonlightDeviceType(id)`, `setMoonlightDeviceType(id, type)` | The per-host default emulated device a fresh binding starts from: `0xFF` Auto, `1` Xbox, `2` PlayStation, `3` Nintendo. |
| `moonlightTypeOptions()` | The four type cards in order, `{ type, token }` with `token` `auto` / `xbox` / `playstation` / `nintendo`. |
| `moonlightResolvedAutoType(slotId)` | What Auto resolves to for this pad: PlayStation when it reports motion, Xbox otherwise. |
| `moonlightBindingType(slotId)` | The type the binding carries, Auto when none is stored. |
| `bindMoonlightSlot(slotId, hostId, type)` | Route the pad to the host. `""` when it was routed, else `hostGone` / `identityFailed` / `hostFull`. |
| `unbindMoonlightSlot(slotId)`, `moonlightBoundHostFor(slotId)` | Undo the route, or name the host the pad is routed to. |
| `isMoonlightHost(connectionId)` | Whether a destination id names a Moonlight host; the one place the two host kinds are told apart. |
| `probeMoonlightHost(id)` | Re-verify remembered trust (pair status and identity). Never polled: called on entering a screen and before a session starts. |
| `moonlightSessionState(id, slotId)` | The session section's one state: `checking` / `notPaired` / `pairingPin` / `pairingRefused` / `unreachable` / `remembered` / `trustLost` / `hostReplaced` / `appsLoading` / `newSession` / `noApps` / `appsFailed` / `joining` / `hostFull` / `busyOther` / `resumeFailed` / `refused` / `setupFailed` / `live` / `dropped` / `endedByHost`. |
| `moonlightSessionBlocksApply(id, slotId)`, `moonlightSessionIsProblem(id, slotId)` | Whether that state stops an apply, and whether it is drawn as a problem. |
| `moonlightTrust(id)` | The host row's trust word: `paired` / `remembered` / `notPaired`. |
| `moonlightBoundSlotCount(id)`, `moonlightMaxControllers()` | How many controllers the host carries, and the protocol's ceiling. |
| `moonlightRunningAppName(id)` | The app the host is running for us. |
| `moonlightRefusalMessage(id)` | The host's own words for its last refusal. |
| `quitMoonlightApp(id)` | Close what the host is running, then re-probe. |

### Controller audio

| Method | Returns / effect |
|---|---|
| `micEnabledFor(slotId)`, `setMicEnabled(slotId, on)` | The per-slot microphone switch. Off by default: capture is opt-in per binding. |
| `speakerEnabledFor(slotId)`, `setSpeakerEnabled(slotId, on)` | The per-slot speaker switch. On by default. |

### Updates and settings setters

| Method | Effect |
|---|---|
| `checkForUpdatesNow()` | One update check now. |
| `downloadUpdateNow()` | Download the offered update. |
| `restartToApplyUpdate()` | Arms the restart and asks the window to close normally, so every close guard runs first; the staged installer is spawned from the quit hook. |
| `skipUpdate()` | Skip the offered version. |
| `openReleaseNotes()` | Open `updateNotesUrl`, or the releases page when the manifest carried none (the portable copy's "Open download page"). |
| `acknowledgeUpdated()` | Clear `updatedFromVersion`. |
| `setUpdateChecksEnabled(on)`, `setUpdateAutoDownload(on)` | Also available as the property writes. |
| `setRunInBackground(on)`, `setKeepAwakeMode(mode)`, `setKeepAwakeTimeoutMinutes(minutes)`, `setKeepDisplayAwake(on)`, `setControllerDbChecksEnabled(on)` | Also available as the property writes. |

### Bluetooth, licenses, onboarding, links

| Method | Effect |
|---|---|
| `refreshBluetoothState()` | Re-probe the radio. Cheap, and emits only on a real change. |
| `openBluetoothSettings()` | Deep-link the Windows Bluetooth settings page. |
| `licenses()` | The bundled third-party manifest as `{ name, version, license, url }`. Unnamed entries are dropped. |
| `markOnboardingComplete()` | Persist the welcome-completed flag. `onboardingNeeded` then flips false. |
| `openExternalUrl(url)` | Open a URL through the shared `ExternalLink` path; a failure raises `errorMessage`. Not a raw `Qt.openUrlExternally`. |
| `setThemeMode(mode)` | Apply an appearance mode. Also available as the `themeMode` property write. |
| `setCrashReportingEnabled(on)` | Also available as the property write. |
| `setRailCollapsed(collapsed)` | Also available as the property write. |
| `setLightbarFollowGame(on)` | Also available as the property write. |

The setter invokables exist alongside the property writes because QML can only
assign a `WRITE` accessor, and the pages call these as functions.

### Diagnostics

Read by the Diagnostics page (Settings, then Diagnostics) and its input
inspector. Every row is tokens and numbers, shaped in
[`DiagnosticsMaps.h`](../src/qml/DiagnosticsMaps.h); the page localizes. The
ack-fed numbers read `-1` until a session's first enriched heartbeat ack, and
the backend can already report a failure from a driver probe or slot apply.

| Method | Returns / effect |
|---|---|
| `diagnosticsHosts()` | One card per remembered or live satellite, in Connections order: `{ id, label, ip, udpPort, chip, dotColor, live, offeredProtocol, settledProtocol, compat, appliedEpoch, hostEpoch, epoch, confirmedControllers, hostControllers, controllers, backend, activeControllers, missedAcks, rttSamples, rttCapacity, rttP50Ms, rttP99Ms, oneWayMs, mouseControl, hostMic, hostSpeaker, hostHaptics }`. `chip`, `dotColor` and `compat` are the Connections row's tokens. `epoch` compares the host's epoch with the one this client applied and `controllers` the host's active controller indices with the ones it confirmed, each `unknown` / `inStep` / `diverged`. `backend` is `unknown` / `available` / `idle` / `unavailable`. A closed bus with zero active controllers is idle unless a driver probe or slot apply reports a failure. The round trips are the session's 64-ping window; `oneWayMs` is half the median. Re-pull on `telemetryChanged`. |
| `bindingDiagnostics(slotId)` | `{ bound: false }` for an unbound slot, `{}` for an unknown one, else `{ bound, hostKind, hostId, hostLabel, declared, controllerIndex, type, advertised, touchpadMode, confirmed, streaming, touchpadPick, capabilities, solvedType, typeName }`. `hostKind` is `satellite` or `moonlight`. The wire side (`declared` and the fields after it) is a satellite descriptor's: `advertised` is its caps as `capabilityForCandidate` feature tokens plus `hapticAudio` and `extendedButtons`, `touchpadMode` the declared mode (`off` / `ds4` / `mouse`), `confirmed` whether the host applied it, `streaming` `unknown` / `yes` / `no` off the host's bitmap; a Moonlight binding reports nothing back, so it reads undeclared. `capabilities` is `capabilityForCandidate` solved for the binding's own stored type (`solvedType`), path, toggles and touchpad pick (`touchpadPick`, `0` off / `1` pad / `2` mouse). `typeName` is a satellite type's catalog short name, which a type-layer reason names; a Moonlight type is named from `solvedType` by the Moonlight type table. |
| `diagnosticsLog()` | The flight recorder, oldest first, at most 200 events for this run: `{ atMs, kind, subject, from, to, path, failure, host }`. `kind` is `linkAppeared` / `linkChanged` / `linkRemoved` / `padAttached` / `padDetached` / `padNeedsReplug` / `padRestoreStuck` / `padDirectFailed` / `padBound` / `padUnbound`; `subject` is the host's label or the pad's name. `from` and `to` are chip tokens (a link that appeared has only `to`), `path` is `usbStandard` / `usbDirect` / `bluetooth`, `failure` a `directFailure` token, `host` the label a pad was bound to or left. `atMs` is wall-clock milliseconds. |
| `copyToClipboard(text)` | Put the text on the clipboard. |
| `checkControllerDbNow()` | One controller database check now. Refused while `controllerDbChecksEnabled` is off. |
| `controllerRecordFacts(slotId)` | The record the slot's pad was matched to at its attach: `{ matched }` and, when matched, `{ recordId, name, hint, family, chip, inert, mismatches, issues }`, plus `{ lastWrite, lastTest }` for every slot. `chip` is `verified` / `guessed` / `flagged`; `inert` means only the name and the notes apply on this PC; `mismatches` are the expect check's lines in the contract's form; `issues` are `{ id, title, body }` for this transport on this PC model. `lastWrite` is `{}` or `{ route, reportId, ok, err, atMs }` (`interruptOut` / `setReport`, two hex digits, a winerror.h name or `""`), `lastTest` `{}` or `{ test, result, atMs }`. Words come from the database's strings in the UI language, English where it has none. Re-pull on `stateChanged`, `telemetryChanged` and `testOutcomesChanged`. |
| `lastTestOutcome(slotId)` | `{}` before any answer, else `{ test, result, atMs }`. |
| `diagnosticsControllers()` | One row per controller for the mail's summary and the report's controller picker: `{ slotId, name, recordId, chip, usbDirect, bluetooth }`, `recordId` and `chip` `""` for a pad no record lists. |
| `saveDiagnostics()` | Writes `dish-diagnostics-dish-windows-<yyyyMMdd-HHmmss>.json` under `%LOCALAPPDATA%\Dish\diagnostics` and shows it in Explorer. Returns the path, `""` when it could not be written. |
| `prepareReport()` | "Report a problem" / "Ask a question" opened: asks every live Satellite for its own snapshot of the session (`GET /api/connections/{id}/diagnostics`, two seconds at most) and reads the PC's power facts. `reportReady` turns `true` when every answer is in. |
| `captureController(slotId)` | "Capture this controller" for a Direct pad: arms its claim's read loop to keep its next twenty input reports, then polls ten times a second for two seconds at most; the pad's USB descriptors as its hub returned them, its maker and product strings, its report descriptor where the pad gave it and the reports it sent are kept for the run and written, as `capture` in format `usb-descriptors-v1`, only into a report whose `slotId` is this pad. `false` for a pad with no live Direct claim, or while a capture runs. |
| `reportPreview(category, text, slotId)` | The file as `sendReport` would write it, as text. `category` is `notRecognised` / `noFeedback` / `connection` / `audio` / `other` / `question`, `text` the person's words, `slotId` the controller it concerns or `""`. |
| `sendReport(category, categoryWords, text, slotId, summary)` | Writes the file with the report in it, then opens the person's mail app addressed to `support@tinkernorth.com`: subject `Dish support: <categoryWords> · Dish for Windows <version> on <model>`, body `text`, a blank line, then `summary` (the Diagnostics page's summary in the person's language). `false` when the file could not be written or a compose window from the last mail is still open; `diagnosticsMailHandedOff` follows. |
| `startInputInspection(slotId)` | Arm the inspector on one slot: `inputSnapshot` and `stickTest` republish until `stopInputInspection()`. Arming another slot re-points it and drops the last slot's stick test. |
| `stopInputInspection()` | Disarm. Call it when the page goes away. Safe when idle. |
| `startStickTest(kind)` | `"drift"` (hands off the sticks for three seconds) or `"range"` (full circles for eight). Replaces the last result; ignored while nothing is armed. Each is a bench run of its own, `stick.drift` or `stick.range`, asked about once its capture ends; leaving the inspector mid-test drops the run unasked. |
| `benchItems(slotId)` | The items the slot's pad is offered on the path it is on now, by token, in this order: `rumble`, `triggerRumble`, `lightbar`, `playerLeds`, `adaptiveTriggers`, `micLamp`, `speaker`, `haptics`, `microphone`, `sticks`. An item the path cannot carry is absent (`tests/PARITY.md` §5b says why). Re-pull on `stateChanged`. |
| `startBenchTest(slotId, test)` | Starts a test by its outcome name: `rumble.weak` / `rumble.strong` / `rumble.both`, `triggerRumble.left` / `.right` / `.both` (48000 for 400 ms), `lightbar.cycle` (red, green, blue, 400 ms each), `playerLeds.cycle` (masks `01` to `10`, 400 ms each), `trigger.pulse` (full rigid resistance, 2 s), `lamp.on` / `lamp.pulse` (2 s), `tone.play` / `haptics.play` (the 800 ms test tone on the pad's speaker pair or its actuator pair) or `mic.level` (the pad's microphone level, up to 8 s). Straight to the pad, ungated by the binding's switches. A test started while another runs ends that one first, unasked; a state surface goes back to the game's last value, or dark and off where the game never set one. A name the contract does not list, or an item the pad is not offered, starts nothing. |
| `stopBenchTest(slotId)` | Ends the running test now, as if it had run its course: the microphone's level before its 8 s are up. |
| `answerBenchTest(slotId, worked)` | The answer to "Did it work?" for the slot's ended test: kept as `{ test, worked / didNotWork, the time the test ended }`, the last twenty per slot, for this run. One answer per run; ignored while none is awaited. |
| `benchState(slotId)` | `{ running, asking, unavailable, micMeter, micPeak }`: the running test, the ended one awaiting its answer and the last one whose audio endpoint would not open, each an outcome name or `""`; the microphone test's meter and peak as whole percents. Re-pull on `benchChanged`. |

### Screen, sound and Play window

| Method | Args | Effect |
|---|---|---|
| `playCards()` | `→ list` | Ordered Home `Play` cards (in Connections order) for every PC that currently grants screen or has ever granted screen (`A1–A34`, including desktop `A34` `showingHere`). Each entry holds `id`, `label`, `ip`, `udpPort`, `status`, `tone`, `mark`, `castTargetName`, `fix`, `tilesEnabled`, `videoOn`, `currentAppId`, `pictureSelectedApp`, `showSoundHere`, `soundHereOn`, `soundHereEnabled`, `soundNotSupported`, `soundOff`, `showStop`, `stopEnabled`, `apps` (`{ id, name, kind, running, selected, starting, closing, enabled }`), and `contextMenuItems`. Re-pull on `screenStateChanged`. |
| `pcScreenDetail(pcId)` | `string → map` | PC Detail's `Screen and sound` section model (`visible`, `sectionState`, `cardStatus`, `cardTone`, `cardMark`, `showStatusUnderAllowed`, `showFullControls`, `showRememberedApps`, `showPendingStart`, `apps`, `picture`, `videoOn`, `showingHere`, `castTargetId`, `castTargetName`, `castSentBy`, `castTargets`, `castSearching`, `audioRoute`, `audioOn`, `hostSoundSupported`, `pictureFigures`, `hostPipelineVisible`, `hostPipelineDisplay`, `hostPipelineHdr`, `hostPipelineSound`, `hostPipelineSoftwareEncoder`). Re-pull on `screenStateChanged` and `stateChanged`. |
| `playScreenApp(pcId, appId)` | `string, string` | Launches or switches to `appId` on `pcId`. Buffers while `Not connected` or `Connecting…`; auto-binds connected unbound physical controllers and posts the one-shot `Undo` toast only when the Play card stays in view (picture is not opening on this PC). |
| `showScreenHere(pcId)` | `string` | Directs `pcId`'s screen to this PC (`video: "self"`), opening or raising `ScreenPlayWindow`. |
| `showScreenOnCast(pcId, targetId)` | `string, string` | Directs `pcId`'s screen to discovered Cast target `targetId`. |
| `stopScreenPicture(pcId)` | `string` | Sends `video: "none"` for `pcId` (leaving standalone sound unaffected unless sound was with the screen). |
| `closePlayWindow()` | | Called when the user closes `ScreenPlayWindow` (`Alt+F4` or title-bar close); sends `video: "none"` for the active Play PC. |
| `setScreenSoundHere(pcId, on)` | `string, bool` | Toggles PC sound on this PC (`audio: "self"` / `"none"`), switching sound off on any other PC first. |
| `setScreenSoundWithScreen(pcId)` | `string` | Routes sound back to follow the picture: sends `audio: "self"` when the picture is showing on this PC, or `audio: "picture"` when the picture is elsewhere. |
| `setScreenSoundOff(pcId)` | `string` | Silences PC sound (`audio: "none"`). |
| `closeScreenApp(pcId, appId, force)` | `string, string, bool = false` | Sends `DELETE /api/screen/apps/{id}` (or `?force=true` when `force` is true) and tracks the 8 s `Closing…` / `{App} is still running.` grace window. |
| `forceCloseScreenApp(pcId, appId)` | `string, string` | Sends `DELETE /api/screen/apps/{id}?force=true` after the second confirmation dialog. |
| `dismissStillRunningBanner(pcId)` | `string` | Dismisses the persistent `{App} is still running.` banner for `pcId`. |
| `setPlayTelemetryHudEnabled(enabled)` | `bool` | Persists and toggles `playTelemetryHudEnabled` (`play_telemetry_hud_enabled`). |
| `resolvePlayEscapeAction(confirmOpen, overlayOpen, isFullScreen)` | `bool×3 → string` | Resolves the D-96 Escape precedence (`"closeDialog"`, `"dismissOverlay"`, `"exitFullScreen"`, `"summonOverlay"`). |
| `cancelPendingScreenPlay(pcId)` | `string = ""` | Drops any buffered tile press (all PCs when `pcId` is empty), called when leaving Home. |
| `setScreenTargetPickerOpen(pcId, open)` | `string, bool` | Starts/stops 2 s Cast target polling (`GET /api/screen/targets`) exclusively while the PC Detail `Show on` picker is open. |
| `setPlayWindowState(visible, minimized)` | `bool, bool` | Reports `ScreenPlayWindow`'s visibility and minimized state so the 10-minute still-picture display-wake hold stays active only while the Play window is visible and not minimized. |
| `restoredPlayWindowGeometry(hostX, hostY, hostW, hostH)` | `int×4 → map` | Returns clamped `{ x, y, width, height }` for `ScreenPlayWindow` (always windowed, defaulting to `1280 × 720`, minimum `480 × 270`, centered over the main window on first launch). |
| `savePlayWindowGeometry(x, y, width, height)` | `int×4` | Persists `ScreenPlayWindow`'s normal (non-fullscreen) frame across sessions. |
| `prepareQuitStopScreen()` | | Closes the local media viewer, sends the stop write (`video: "none"` for an active picture, `audio: "none"` for standalone sound), and emits `quitScreenStopFinished` once the request completes or a bounded 400 ms flush timeout elapses before `Qt.quit()`. |
| `invokeToastAction(actionToken)` / `dismissToastAction(actionToken)` | `string` | Invokes or cleans up the C++ callback attached to an `actionToast` (such as D-91's auto-bind `Undo`). |

### `ChromeBridge` screen helpers

`ChromeBridge` exposes one additional property and four methods for the D-94/D-95
Play window:

| Member | Kind | Meaning |
|---|---|---|
| `screenReaderActive` | `bool` (`NOTIFY screenReaderActiveChanged`) | Mirrors Windows `SPI_GETSCREENREADER`; pauses `PlayCommandOverlay` auto-hide while a screen reader is active. |
| `refreshScreenReaderState()` | `Q_INVOKABLE` | Re-queries `SPI_GETSCREENREADER` when the Play window opens or regains focus. |
| `preparePlayWindowFormat(window, hdr10)` | `Q_INVOKABLE` | Requests a 10-bit `QColorSpace::Bt2100Pq` surface format before `ScreenPlayWindow` creates its native handle when HDR10 is active and the Windows display reports HDR enabled. |
| `applyPlayWindowChrome(window)` | `Q_INVOKABLE` | Applies dark DWM title-bar chrome (`DWMWA_USE_IMMERSIVE_DARK_MODE`) and rounded corners to `ScreenPlayWindow`. |
| `attachScreenVideoItem(item)` | `Q_INVOKABLE` | Binds the `ScreenVideoItem` inside `ScreenPlaySurface.qml` to `ScreenSessionCoordinator`'s active `ScreenViewer` frame sink. |

## `SlotListModel`, bound as `App.slotModel`

A `QAbstractListModel`, one row per controller slot. It emits minimal
`rowsInserted` and `rowsRemoved` on a count change, and `dataChanged` scoped to
the moved roles on an in-place update, so a `ListView` never resets on a quiet
telemetry tick.

### Identity and binding

| Role | Type | Meaning |
|---|---|---|
| `slotId` | `string` | Stable slot id. |
| `name` | `string` | Display name, for example "DualSense". |
| `bound` | `bool` | The slot is bound to a connection. |
| `boundConnectionId` | `string` | The bound connection id; `""` when unbound. |
| `boundLabel` | `string` | Bound server label; `""` when unbound. |
| `emulateName` | `string` | Resolved emulation-type short name for the "as DualShock 4" suffix. Empty means omit the suffix. |
| `live` | `bool` | The bound session is `Connected`. |
| `dotColor` | `string` | `"success"` / `"warning"` / `"muted"`. |
| `registering` | `bool` | An attach is in flight. Render the busy card instead of chips and actions. |
| `bindable` | `bool` | The slot can carry a binding. `false` for the card of a Steam Controller receiver, which stands for the receiver and not for a pad: it carries the path control only, and each connected controller has a card of its own for its binding and type pick. Offer no bind entry, no wizard pick and no "not bound" state on it. |

### Hardware

| Role | Type | Meaning |
|---|---|---|
| `usbDirect` | `bool` | The slot is a USB-direct raw-HID synthetic. |
| `bluetooth` | `bool` | The pad is connected over Bluetooth, classic or BLE, classified at attach from the device path. Swap the card's glyph family to the `bluetooth*` set and show the Bluetooth transport chip. Always `false` for a USB-direct synthetic, and a Bluetooth slot is never `pathSupported`. |
| `remappable` | `bool` | A raw-joystick SDL pad whose DirectInput routing may be remapped. `false` for synthetics, the virtual slot, and SDL-recognised game controllers, which use SDL's own mapping. Gate the Configure-controls entry on this. |
| `hasMotion` | `bool` | The hardware has a gyro or accelerometer. |
| `hasLightbar` | `bool` | The hardware has an RGB LED. Show the Lightbar chip only when true. |
| `hasTouchpad` | `bool` | The pad reports a touch surface. Gates **both** the touchpad and the mouse capability rows, because mouse is a routing of the touchpad. |
| `verifiedModel` | `bool` | The raw-HID fast lane knows this model's report layout. Always `false` over Bluetooth. |
| `batteryLevel` | `int` | 0 to 100 percent, or `255` for unknown. |
| `batteryStatus` | `int` | Wire status: `2` charging, `3` full, `4` wired; anything else is discharging or unknown. |
| `batteryKnown` | `bool` | `batteryLevel != 255`. Show the battery chip only when true. |

### Rates

| Role | Type | Meaning |
|---|---|---|
| `gamepadHz` | `int` | Report-rate value. |
| `gamepadHzLive` | `bool` | The rate is a live measurement (USB-direct) rather than a peak estimate. |
| `gamepadHzShown` | `bool` | Whether to show the gamepad-rate chip. |
| `motionHz` | `int` | IMU sample rate. |
| `motionHzShown` | `bool` | Whether to show the motion-rate chip. |
| `pollHz` | `int` | Measured USB-direct poll rate (URB completion rate). |
| `pollHzShown` | `bool` | Whether to show the poll-rate chip. |

The `*Shown` and `*Live` booleans come from the pure `SlotLiveStats` mapper.
Do not format the numbers yourself; `Kit.LiveStat` owns rate and latency
formatting for the whole app.

### USB path

| Role | Type | Meaning |
|---|---|---|
| `pathPhase` | `string` | FSM phase token: `"routed"` / `"claiming"` / `"direct"` / `"awaitingFramework"` / `"restoreStuck"` / `"needsReplug"`. |
| `desiredPath` | `string` | The path the toggle reads as selected: `"standard"` or `"direct"`. `"auto"` is a `setSlotPath` input only; it resolves to one of these and never appears here. |
| `pathSupported` | `bool` | The device is raw-HID claimable. Show the path control only when true. An XInput pad has no such path, and a Bluetooth-connected pad never does, because the claim is USB-only. |
| `claimInProgress` | `bool` | `pathPhase === "claiming"`. Disable the toggle and show a spinner. |
| `directFailure` | `string` | Last Direct-claim failure token: `"permissionDenied"` / `"busy"` / `"initFailed"` / `"dropped"`, or `""`. Drives the inline note together with the `needsReplug` and `restoreStuck` phases. |
| `waitingForController` | `bool` | A Steam Controller receiver read directly while none of its controllers is connected. Show the waiting note; `claimInProgress` is `false` meanwhile. Each connected controller has a card of its own, and this one leaves while any is. |

### The bound-satellite join

The Home signal-path row's right cell and its wire latency, joined per slot by
`boundConnectionId` against the derived connection rows. Same token vocabulary
as `ConnectionListModel`, so the satellite cell renders identically to a
Connections row by construction. All empty or zero for an unbound slot, or for
a binding whose row has vanished; render the ghost Bind action card then.

| Role | Type | Meaning |
|---|---|---|
| `satIp` | `string` | Bound satellite ip. |
| `satLinkState` | `string` | Link-state token. |
| `satChip` | `string` | Status-chip key. |
| `satDotColor` | `string` | `"success"` / `"primary"` / `"warning"` / `"muted"`. |
| `satGlyph` | `string` | `"satelliteBase"` / `"satelliteConnected"` / `"satelliteOff"`. |
| `satLatencyText` | `string` | Pre-formatted latency. |
| `satLatencySamples` | `int` | RTT samples in the window. Gate the wire's latency half on `satLatencySamples > 0 && (satLinkState === "connected" \|\| satChip === "unstable")`. |

The satellite cell's display name is the existing `boundLabel` role.

## `ConnectionListModel`, bound as `App.connectionModel`

One row per derived connection: the remembered set joined with live link state,
without the satellites that are only found (`discoveredServers`). Of the
`linkState` values below, `"stale"` is a satellite that refused this device's key
and nothing else; one that is merely away is `"saved"`.
Same minimal-signal behaviour as the slot model.

| Role | Type | Meaning |
|---|---|---|
| `connectionId` | `string` | Stable connection id. |
| `label` | `string` | Server name, or the ip when the name is empty. |
| `ip` | `string` | IPv4 address. |
| `udpPort` | `int` | UDP stream port. |
| `linkState` | `string` | `"found"` / `"stale"` / `"saved"` / `"ready"` / `"connecting"` / `"connected"` / `"unstable"`. |
| `chip` | `string` | Status-chip key: `"found"` / `"needsPairing"` / `"offline"` / `"ready"` / `"connecting"` / `"online"` / `"unstable"`. Localize the chip text yourself. |
| `dotColor` | `string` | `"success"` / `"primary"` / `"warning"` / `"muted"`. |
| `glyph` | `string` | `"satelliteBase"` / `"satelliteConnected"` / `"satelliteOff"`. |
| `boundSlotId` | `string` | Slot bound to this connection; `""` when unbound. |
| `liveLink` | `bool` | The link is actively streaming (`Connected` or `Unstable`). **Gates the per-row buttons**: enable `disconnectConnection` only when `liveLink`, and `reconnectConnection` only when not. |
| `latencyText` | `string` | Pre-formatted one-way latency, for example `"~3.4 ms"`. Median heartbeat RTT halved, over a sliding 64-ping window, refreshed about 1 Hz. `""` until a live session has samples, and `"<1 ms"` below the millisecond, never `"~0.0 ms"`. |
| `latencySamples` | `int` | RTT samples in the window, 0 to 64. Gate the latency caption on `linkState === "connected" && latencySamples > 0`. |
| `tier` | `string` | The link-tier token, `fastest` for every satellite row (`core/reducer/LinkTier.h`). Resolve the word and tone through `LinkVocabulary.tierText/tierTone`. |
| `compat` | `string` | The protocol chip token from the last session negotiation: `unknown` (never negotiated), `current` (settled at this build's version), `satelliteUpdateAvailable` (works at an older protocol, amber), `satelliteUpdateRequired` / `dishUpdateRequired` (the ranges do not overlap, red). `unknown` and `current` render no chip; resolve the rest through `LinkVocabulary.compatText/compatTone`. |

The token vocabularies above are produced by
[`RenderTokens.h`](../src/qml/RenderTokens.h), one switch per enum, shared by
every surface that vends them. QML colours and localizes **from** the tokens and
never re-derives them.

## The shell

[`AppShell.qml`](../src/qml/AppShell.qml) owns navigation. Pages reach it
through `StackView.view.shellApi`, which is the shell itself:

```qml
readonly property var shellApi: StackView.view ? StackView.view.shellApi : null
```

Declare it `var`, not a typed item: `shellApi` is a dynamic property and a typed
read makes `qmllint`'s `missing-property` gate fire.

| Call | Effect |
|---|---|
| `selectDestination(index)` | Switch the rail destination. This **replaces** the content stack, clearing any pushed detail pages. |
| `pushDetail(url, title, props)` | Push a detail page with an explicit breadcrumb title. `props` is optional and is the initial-property map, for a page that needs its id before the component loads. |
| `openPcDetail(pcId, title, scrollToScreen)` | Open `PcDetailPage.qml` for `pcId` (pass `scrollToScreen: true` from a Play card to scroll straight to the `Screen and sound` section). |
| `openSetupWizard(slotId)` | Open the setup wizard. `slotId` is optional; `""` starts at the beginning. |
| `requestNavigation(action)` | Run `action` through the leave guard. |
| `toast(message, severity)` | Raise a transient notice on the shell's one toast host. `severity` is `"error"`, `"warning"` or `"success"`. |
| `currentTitle` | The breadcrumb title, read-mostly. |

`openSetupWizard` always selects Home first and then pushes, so popping on
success or cancel always lands on Home. The wizard's result is a Home row, so it
must never strand the user in Settings.

The four destinations, in rail order (D-63), are Home (`0`), Controllers (`1`),
and Connections (`2`) at the top, then Settings (`3`) pinned to the footer.
Between the two groups sits the Set up action (`Ctrl+N`), which is an action
and not a destination. Support Dish lives last inside Settings › About and Support Dish.
`selectDestination(2)` is Connections; `Ctrl+1`..`Ctrl+4` and `Ctrl+,` navigate directly.

### Per-page header

The shell draws the header. A page, including a pushed detail, may declare any
of:

```qml
readonly property string headerTitle   // falls back to the rail label
readonly property string headerSub     // falls back to empty
readonly property string headerDot     // a StatusDot token; empty draws no dot
```

The streaming pill is the shell's own and is present on every page whenever
`App.streamingSlotCount > 0`, with a suffix taken from `App.keepAwakeReach`. Do
not add a second one. The **Configure** button beside it is the shell's too; it
routes through `requestNavigation` to the Settings destination.

### Leave guard

A pushed page may declare:

```qml
readonly property bool suppressBack           // hide the header back chevron
readonly property bool blocksLeave            // ask before the stack is replaced
function requestLeave(proceed) { ... }        // call proceed() to allow it
```

Anything that would replace or unwind the content stack from outside the current
page runs through `requestNavigation()`, so the page gets first refusal. The
window's close handler goes through the same guard before the keep-awake quit
confirm.

`Alt+Left` is bound to the same action as the header chevron and is enabled
exactly when the chevron is visible, because two enabled `Shortcut`s on one
sequence is an ambiguous activation. `F6` cycles the rail and the content pane;
`Ctrl+,` opens Settings.

## Onboarding

`Main.qml` hosts a top-level `StackView` (`appRoot`) below the title bar whose
`initialItem` is the `AppShell`. A first-run flow is shown full-screen **over**
the shell rather than inside it:

```qml
if (App.onboardingNeeded) {
    const flow = appRoot.push(Qt.resolvedUrl("onboarding/OnboardingFlow.qml"));
    flow.completed.connect(function (runSetup) {
        appRoot.pop();
        App.markOnboardingComplete();
        if (runSetup)
            shell.openSetupWizard("");
    });
}
```

`completed(bool runSetup)` fires once. Skip is a completion too, or the welcome
loops forever.

## Appearance

`setThemeMode` forwards to `ThemePreferenceStore`. `ThemeController` resolves
the mode to a concrete appearance, System included, and swaps the active
`dish::ui::Theme` palette off its Observable. The entry point then refreshes the
QML `Theme` singleton, whose tokens are `NOTIFY paletteChanged` so every binding
re-reads, and flips the native chrome's `DWMWA_USE_IMMERSIVE_DARK_MODE` to match,
so the frame never drifts light while the body re-darks.

System mode reads the OS preference at startup and follows it live: the view
model connects `QStyleHints::colorSchemeChanged` and re-resolves the appearance
whenever the OS flips, but only while the stored mode is `System`. An explicit
Light or Dark pick ignores the OS.

The window body is always the themed solid `Theme.background`. The Mica backdrop
is not composited through the body; the chrome filter still extends the frame for
the native shadow and snap behaviour.

## Examples

Stream a telemetry value:

```qml
Label {
    text: qsTr("events/s %1   sends/s %2").arg(App.eventsPerSec).arg(App.sendsPerSec)
    color: Theme.muted
}
```

Iterate the slot model:

```qml
ListView {
    anchors.fill: parent
    model: App.slotModel
    spacing: Tokens.s4
    delegate: ItemDelegate {
        required property string slotId
        required property string name
        required property bool bound
        required property string boundLabel
        required property string dotColor
        width: ListView.view.width
        contentItem: RowLayout {
            Kit.StatusDot { token: dotColor }
            ColumnLayout {
                Label { text: name; color: Theme.onSurface }
                Label {
                    text: bound ? qsTr("Bound to %1").arg(boundLabel) : qsTr("Unbound")
                    color: Theme.muted
                }
            }
        }
    }
}
```

Submit a pairing PIN:

```qml
Kit.KitTextField { id: pinField; maximumLength: 6 }
Kit.KitButton {
    text: qsTr("Pair")
    enabled: pinField.text.length === 6 && !App.isPairingInFlight(server.id)
    onClicked: App.pairByServerId(server.id, pinField.text)
}
Connections {
    target: App
    function onPairingFailed(serverId, reasonToken) {
        if (serverId === server.id)
            pinField.hasError = true;   // the sheet stays open
    }
}
```
