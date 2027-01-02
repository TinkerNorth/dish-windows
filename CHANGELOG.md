# Changelog

All notable changes to the Dish Windows client are documented in this file. The
format is loosely based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project follows
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

The version number has one source, `project(Dish VERSION ...)` in
[`CMakeLists.txt`](CMakeLists.txt), which becomes the `DISH_VERSION` compile
definition the in-app About surface reads. It is mirrored by hand in
`packaging/dish.rc` (the Windows version-info resource Explorer and Task
Manager show) and in [`vcpkg.json`](vcpkg.json). Keep all three in step when it
changes: `version-consistency.yml` fails a pull request that moves one without
the others, and `release.yml` fails the tag build when the tag, the CMake
version and `dish.exe`'s own `ProductVersion` disagree.

Cross-repo coordination: changes to the wire protocol or the pairing flow that
need matching updates in `satellite`, `dish-android`, `dish-linux` or `dish-mac`
are marked `[wire-coordinated]`. Releases tagged in lockstep across the repos
share a version number.

---

## [Unreleased]

### Added

- **[wire-coordinated] Protocol 6 screen & sound streaming (D-91 & D-94).**
  Negotiates `hostFeatures.screen` over protocol 6 (`screenEpoch` heartbeats,
  `0x0018 SCREEN_STATE`, `/api/screen*` REST routes, remembered grants),
  implements the pure C++20 encrypted media/FEC/rate-feedback core verified
  against `screen-v1.json`, adds a native Windows Media Foundation
  (`IMFTransform` + `IMFDXGIDeviceManager`) video decoder (D3D11 hardware decode
  with software fallback, zero third-party decoder libraries), zero-copy
  D3D11 Qt 6.12 QRhi NV12/P010 renderer (`ScreenVideoItem` / `ScreenPlaySurface`),
  Winsock2/qWave media UDP socket, native WASAPI `IAudioClient3` low-latency
  audio with unplug detection, and Windows SMTC (`PC sound` / `Dish`) for
  standalone PC sound. Adds the Home `Play` section with `PlayCard` and
  `AppTile` (`A1–A34`, including desktop `A34` `Showing here`, right-click
  context menus, buffered tile launches while reconnecting, and auto-binding
  unbound controllers with one-shot `Undo`), the PC Detail `Screen and sound`
  section (app list with Close confirmation, `Show on` picker with on-demand
  2 s Cast target polling, `Sound` routing, tabular `Picture` metrics, and
  Cast-aware Disconnect/Forget wording), the dedicated D-94 `ScreenPlayWindow`
  and auto-hiding `PlayPill` (borderless `F11` full screen, 10-minute
  still-picture display-wake hold while visible and not minimized), system tray
  standalone-sound controls (`Sound on <PC>` / `Stop playing the sound`) and
  quit cleanup, 10 brand icons, updated privacy disclosures, and 100%
  translations across all six locales (`en`, `bs`, `de`, `es`, `fr`, `pt_BR`).

### Fixed

- PC details, the session menu and binding screens now count a Satellite
  slot only when the PC has registered a controller. A refused binding
  remains available to edit.
- Home and Controllers wait for the PC to accept the requested controller
  before showing it as streaming. You can retry a refused binding without
  editing it. Switching destinations releases the previous virtual pad.
- A PC with a working driver no longer shows a missing-driver warning when the
  last controller disconnects. Diagnostics shows the idle bus separately.
- A game without cover art shows the right initials in every language: accented
  letters are upper-cased, a letter keeps its accent, and every kind of space
  separates two words.
- On a PC with Modern Standby, which most laptops and handhelds have, Dish now
  closes its sessions before the PC sleeps and reconnects when it wakes, as it
  already did with classic sleep. Dish waits up to one second on sleep so
  session goodbyes can leave before the PC goes down.
- Dish reaches the PCs on your network directly. It used to ask Windows for a
  proxy first, which could hold the window still for up to a second and sent
  the traffic to the proxy when there was one. Update checks still use it.
- Each step of the Moonlight handshake takes five seconds at most, also when
  the host stalls halfway through an answer. Finding a PC by its name when
  connecting to a Satellite or adding a PC by address takes five seconds at
  most, too, where it could take ten.
- "Needs pairing" is only for a PC that no longer accepts this device, and that
  PC's page leads with Pair again, as its card does. A paired PC that is
  switched off is offline now, a paired PC that is there but not connected is
  ready, and a PC this device holds no key for, after a restored backup for
  example, stays in Found on network (online or offline) and can be paired.
  Dish also stops asking such a PC for a pairing every 15 seconds.
- In French a PC is "Trouvé", "Connecté" or "Prêt" on every page. Some had the
  feminine form.
- A Moonlight binding kept for an external Xbox controller says what it is kept
  for. Windows does not let Dish tell two Xbox controllers of one model apart,
  so the binding belongs to a place, Xbox controller 1 to 4, and any controller
  of that model that takes the place gets it. The controller's page now says
  so, and a notice with Undo appears when Dish binds a controller this way.
  Built-in handheld controls are recognized by their model alone without that
  notice, and saved Moonlight bindings stay attached to each controller's own
  identity rather than connection order.
- Controller rumble motors and adaptive trigger resistance now stop reliably
  when Dish quits, a session ends, a controller is unbound, or rumble is turned
  off.

### Changed

- **Direct Satellite datagram sending via `TurnQueue` (`SatelliteSender`).**
  Controller input, motion, touchpad, and microphone datagrams now seal and send
  directly on the calling thread instead of handing every datagram to a
  dedicated sender thread, eliminating the per-report cross-thread wake-up
  (~24%–65% lower median publish-to-datagram latency on Windows), while keeping
  contended producers non-blocking and cold heartbeat pings deferred so
  low-priority callers never hold the turn ahead of input threads. Heartbeat
  timing is now stamped before the ping send so fast acks cannot outrace the
  stamp, and pull requests touching the hot path are gated by an interleaved
  merge-base latency comparison (`scripts/measurements-compare.py`).

- Add a binding stays beside the Home title while you scroll. Connections
  and Setup show the network search above the list, even with many saved PCs.
  Found on network appears with the first result.
- Home keeps paused bindings visible and shows unbound controllers and
  saved PCs with space for another binding. Each binding shows what travels
  in both directions, the slot, input and motion rates, and latency. Open
  a binding to edit it. Collapse session controls to save header space.
- Controller settings, including the light bar, take effect immediately.
  Connections shows each PC's active slots, live statistics and saved address.

- **The README's table of apps says where Dish for iOS is.** Its first
  release is an unsigned IPA on GitHub and is not on the App Store yet; the
  table said "Not yet released".

## [2.9.0] - 2026-12-01

### Added

- **A bill of materials of what the app ships.** The release carries
  `dish-windows-components.spdx.json`, written from the build and checked
  against the licenses manifest on every pull request.
- **One Sigstore bundle per release file.** cosign 3.1.4 signs each asset
  into `<file>.sigstore.json`, in place of a `.sig` and a `.crt`;
  `SECURITY.md` verifies both forms. The in-app updater checks no signature,
  so installed versions update as before.

### Changed

- **Qt 6.12.1, the LTS line, replaces Qt 6.7.3**, which left open-source
  support in 2024. The build, `windeployqt` and the translation gate's lupdate
  are one Qt again; CMake requires Qt 6.12. The minimum Windows stays Windows
  10 1809.
- **The vcpkg baseline moves to the vcpkg master of 2026-11-23**: OpenSSL
  3.6.5, Opus 1.6.1 and sentry-native 0.17.6.
- **Every bitwise operator takes unsigned operands** (clang-tidy 23's
  `bugprone-signed-bitwise`, 496 sites): the report decoders, the button map,
  the wire and Moonlight codecs, the discovery decoders and the id keys go
  through `src/core/Bits.h`. A differential run of the old and new decoders
  over 374,186 inputs gives byte-identical results, and no site was found
  computing a wrong value: every signed operand was a byte or half-word
  promoted to `int`, or a shift count written without `U`.
- **Every toolchain pin lives in `scripts/tools.ps1`**, read by the workflows,
  `scripts/install-deps.ps1`, `scripts/build.ps1` and `scripts/ci-local.ps1`
  alike. The MSVC environment comes from an in-repo script instead of an
  unmaintained third-party action, Inno Setup 6.7.4 is fetched from upstream
  and checked against its published SHA-256, sentry-cli is 3.8.2, and
  clang-format 23.1.5 checks the tree (it formats every file as 22.1.4 did).
  The format gate now refuses any other clang-format: Visual Studio's
  bundled 19.1.5 sat ahead of the pinned one on CI's PATH.
- clang-tidy 23.1.4 and Ninja 1.13.2 are pinned like the other tools, and the
  tidy gate runs the pinned clang-tidy rather than Visual Studio's. Catch2 is
  3.16.1.
- `scripts/ci-local.ps1` runs the version gate, passes the translation gate the
  build Qt's lupdate, and gains `-Quick`. `install-dependencies.bat` is gone;
  `scripts/install-deps.ps1` is the one installer and checks vcpkg out at the
  baseline CI uses.
- `version-consistency.yml` runs `scripts/check-versions.ps1`, which also fails
  a change whose `CHANGELOG.md` heading, `THIRD_PARTY.md`, licenses manifest,
  tool pins in `CONTRIBUTING.md`, protocol number or `README.md` stop matching
  their source: the README's links, the release and tool versions it names,
  and the blocks every Dish README shares (against
  `tests/fixtures/readme-family/`).
- The shared security and release-hardening workflows are the fleet's
  canonical copies: OSV-Scanner 2.7.1 scans every library `dish.exe` links by
  upstream commit, dependency review runs on pull requests, and every pull
  request dry-runs the hardening on its own installer and zip. The Sentry
  symbol upload and release association fail the release when they fail.
- The installer round trip starts the installed app and requires its
  controller database check to complete over HTTPS.

### Fixed

- **Every library the app ships now carries its licence notice.** Opus was
  linked and shipped without one: `THIRD_PARTY.md` and the in-app Licenses
  screen now list it, and its licence text travels in `licenses\` with every
  other shipped library's. They also name the sentry-native version the build
  really carries (they said 0.16.3; the old baseline built 0.16.0).
- `README.md` is rewritten in the shape every Dish README shares. It no
  longer calls 1.0.0 the first release, names protocol 1 or Qt 6.7.3, credits
  a code-signing service no workflow uses, or says Dish talks to no
  TinkerNorth server while describing the controller database check. It says
  what the installer puts on the PC, how to get past SmartScreen and check the
  download, what has not been confirmed on hardware, and that Dish can be the
  controller for a Moonlight host. Its section on sleep and the lid moves to
  `docs/ARCHITECTURE.md`.
- `PRIVACY.md` no longer says TinkerNorth runs no server for Dish: its short
  version and section 2.3 now name `dish.tinkernorth.com`, which serves the
  controller list section 2.5 describes. Nothing the app does changed.
- `SECURITY.md`, `CONTRIBUTING.md`, `docs/PACKAGING.md` (renamed from
  `docs/INSTALLER.md`, the fleet's name) and `installer.iss` no longer
  describe a release of five unsigned files: a release carries cosign
  signatures, SPDX and CycloneDX SBOMs and SLSA provenance, and the installer
  is signed whenever a certificate is configured. `SECURITY.md` has a
  verification recipe that was run against 2.8.0.
- `docs/contract.md` maps the Satellite contract (protocol 4) onto this
  client, as the other clients' copies do.

## [2.8.0] - 2026-11-23

### Added

- **The fleet's controller database, bundled and kept current.** Dish ships
  dbVersion 1 of the controller database the whole fleet now shares
  (`dish.tinkernorth.com/controllers/v1/`, 272 controllers), as Qt resources
  checked against their own manifest at every start. About ten seconds after
  launch and every six hours while it runs, Dish asks for the manifest with
  `If-None-Match`; only a newer version is downloaded, each file checked
  against its SHA-256 and size, parsed, checked for schema 1 and then swapped
  in atomically under `%LOCALAPPDATA%\Dish\controllers\v1\`. Any failure
  keeps the list in force. A newer list applies to a controller at its next
  attach. A later list is taken as this build can read it: a strings file for
  a language the build does not ship is left out rather than refusing the
  list, and a record that uses a word this build does not know stays in the
  list, inert, so the bundled record for that controller stays in force. The
  log says at start which list was bundled and which is in force, and CI
  starts both the portable bundle and the install image and refuses either
  when its bundled list did not load.
- **Settings: "Check for controller updates automatically"** (on by default)
  and **"Check now"**. With the switch off, no request for the list leaves the
  PC, "Check now" included. The request carries no identifier, no query,
  Qt's default `User-Agent` (`Mozilla/5.0`) and a fixed `Accept-Language: *`
  in place of the system's languages, which Qt would otherwise send. The
  update check sends the same fixed `Accept-Language` now. A check whose
  answer is not 200 or 304 (the list not published yet, a timeout, a busy
  server) is "could not reach dish.tinkernorth.com", never "the download did
  not verify", which is kept for bytes that arrived and failed their check.
  Settings shows the last check's result beside its time, as Diagnostics
  does.
- **Each controller's record on the Diagnostics card.** The record it matched,
  its name from the database's strings in your language (English where a
  language has none), a chip for its verification state (Verified, Layout
  guessed, Flagged), and any known issue for this transport on this PC model,
  with its title and text.
- **Hardware check at attach.** On the Direct path the record's `expect` is
  compared with the claimed interface's endpoints, as the configuration
  descriptor the pad's hub returns lists them (where the hub refuses, the HID
  report lengths stand for them), and each mismatch is a Diagnostics row and a
  line in the diagnostics file.
- **A served record drives how a Direct pad decodes.** A pad's model is
  resolved once when it attaches, from the compiled tables first, then its
  record in the controller list in force, then the vendor's guess, and pinned
  for as long as it stays: the capability solve, the claim, its read loop, its
  output worker and the health judgement all read that one model, and a list
  that lands while the pad is in use applies at its next attach. The record's
  init kind and output route are read but drive nothing: a pad's init and its
  write route follow its family, which is right for every family the desktops
  run. A served row whose family or operation this build lacks, or that uses a
  word this build does not read, shows its name and issues and leaves the
  bundled row in force; a flagged one gives way to a live bundled row.
- **The pad's own descriptors in the file.** For a Direct pad Dish reads, once
  per attach and through its USB hub, its device descriptor and every
  configuration, and the file's `hardware` gains `bcdDevice`, every interface
  with its endpoints, the claimed interface's endpoints and `descriptorSha256`,
  the SHA-256 of those descriptors, the same name dish-android and dish-linux
  give the same pad. The serial number is never read.
- **Capture this controller.** On Report a problem, for a controller Dish reads
  directly: its USB descriptors, its maker and product strings, its HID report
  descriptor where the pad gives it, and twenty input reports taken while it
  lies still, written as `capture` (`usb-descriptors-v1`) only into a report
  about that controller.
- **"Last write" on a Direct controller's card**: the route, the report id,
  whether the pad took it and the Windows error code when it did not, recorded
  by the claim's output worker without a lock or an allocation.
- **"Did it work?" after every test** in the controller inspector. The
  answer is kept per controller, the last twenty, for this run, and the last
  one shows on the inspector and the Diagnostics card.
- **A "Controller database" card on Diagnostics**: the bundled and active
  versions, where the active one came from, the last check's time and
  result, and "Check now".
- **Report a problem and Ask a question.** The Diagnostics page's way to
  support is now a report: pick what it is about (controller not recognised,
  no rumble or feedback, connection or latency, audio, something else, or a
  question), write what happened and what you expected, and name the
  controller it concerns (an attached one is picked for you). The page says
  in plain words what the file will hold and what it never holds, *Preview
  file* shows the file itself, and *Continue in your mail app* writes
  `dish-diagnostics-dish-windows-<yyyyMMdd-HHmmss>.json` (the fleet's
  `dish-diagnostics.v1` shape) under `%LOCALAPPDATA%\Dish\diagnostics\` and
  opens your own mail app through Simple MAPI, addressed to
  `support@tinkernorth.com`, subject `Dish support: <category> · Dish for
  Windows <version> on <PC model>` (the prefix stays English so the mailbox
  can sort on it; a firmware placeholder such as "To Be Filled By O.E.M." or
  "Not Specified" names no model), your words first and the Diagnostics
  summary after, the file attached; where no mail app answers MAPI (the new
  Outlook and the Mail app answer none), a `mailto:` link opens without the
  file. Explorer shows the file after either, and the page names it, since a
  mail app may still leave it out. *Save diagnostics* writes the same file
  without a report. Nothing is sent until you click Send.
- **Both ends of every host in the file.** While the report page is open,
  each live Satellite of 2.3.0 or later is asked for its own account of the
  session (`GET /api/connections/{id}/diagnostics`, over the session's pinned
  HTTPS and proof, two seconds at most) and the answer is embedded with the
  name and address of every host the file lists replaced by that host's
  alias wherever they appear, in every snapshot and every log line, keys
  included, never inside a longer word or number; a host's name and its
  address are one alias. An
  older Satellite, told by the version its capabilities reported, is not
  asked: the file carries what Dish already fetched from it and says
  `olderSatellite`; one that cannot answer says `offline`, `timeout`,
  `unauthorized`, `unknownConnection` or
  `badReply`. A paired Moonlight host is listed
  too, with the version its serverinfo gave. Every host also carries Dish's
  own view of the session: each controller slot (record, type asked for and
  applied, backend, apply result, touchpad mode), the last heartbeat ack, the
  round-trip percentiles and how many messages of each kind went each way.
- **Every controller path, input and output.** Each controller in the file
  carries its input frames, rate and last report, and per output lane
  (rumble, light bar, player lights, trigger effects, mute lamp) how many
  reached it, where they went (`directUsb`, `framework`, `none`) and the last
  value with its time; its speaker and haptics streams' state; and for a
  Bluetooth pad whether the link is classic or low energy, never its address.
- **The PC's battery and battery saver** in the file, from
  `GetSystemPowerStatus`. There is no thermal state on Windows, and Wi-Fi
  facts are not read (`tests/PARITY.md`).
- **Whether the PC has a USB host controller, measured.** The file's
  `device.usbHost` is what SetupAPI lists of the
  `GUID_DEVINTERFACE_USB_HOST_CONTROLLER` interface class: `true` for one or
  more, `false` for none (a virtual machine without one), `null` when Windows
  gives no answer. *Save diagnostics* reads it, and the battery, itself, as the
  report page does.
- **The installer's Privacy page asks about the controller list too.** A third
  checkbox, *Check for controller updates automatically (contacts
  dish.tinkernorth.com)*, on by default, is kept under `InstallDefaults` as
  `ControllerUpdates` beside the other two and applied once at the app's next
  start; a silent install answers it with `/CONTROLLERUPDATES=yes|no`. The page
  now names all three things that can leave the PC, says that a crash report
  carries a minidump, and that Report a problem sends nothing by itself; on an
  upgrade it names all three Settings switches.
- The file never holds pairing keys, certificate fingerprints, IP addresses,
  Bluetooth addresses, Wi-Fi names or the names of your PCs and devices: hosts
  appear as "Host 1", "Host 2".
- **The controller inspector tests every item a controller's path carries**
  (dish-website `docs/diagnostics-bundle.md`, "The bench"), from Dish alone
  with no host in the loop, at the strengths and times every client uses:
  rumble and trigger rumble (48000 for 400 ms), the light bar (red, green,
  blue, 400 ms each), the player LEDs (each in turn, 400 ms each), the
  adaptive triggers (full rigid resistance for 2 s), the mic lamp (on, or
  pulsing, for 2 s), the speaker's test tone and the same tone on the HD
  haptics (660 Hz then 880 Hz, 800 ms), the microphone's level (live, up to
  8 s) and the two stick tests. A row shows only where the path carries its
  item, and a test runs only there (the haptics tone only where the pad's
  haptics lane is), by the same answer the game's own writes pass;
  `tests/PARITY.md` §5b
  gives Windows's evidence for each one a path cannot carry. Trigger rumble
  rides SDL alone (`SDL_GameControllerRumbleTriggers`, where
  `SDL_GameControllerHasRumbleTriggers` says the driver drives the motors,
  which SDL's HIDAPI Xbox One driver does and its XInput backend, where every
  wired Xbox pad lands, does not). The player LEDs are the contract's five
  masks on both paths, which both write the mask byte. The tone and the
  microphone open the pad's own WASAPI endpoint through the SDL audio gateway
  for the test and close it after; nothing is sent.
- **A test gives back what it borrowed.** The light bar, player LEDs,
  adaptive triggers and mic lamp go back to what the game last sent when a
  test ends, or dark and off where the game never set them (Windows cannot
  read back what the pad showed), and a value the game sends during the test
  is held until the test ends instead of being written over it. The other
  surfaces keep following the game. A test's own writes are not counted in the
  file's output lanes, so a rumble test never reads as the host's rumble; a
  game's value held back during a test is counted when it arrives. A stick
  test's end never cuts short another test started meanwhile, and a test
  still holding a surface at quit gives it back before the pads close.
- After every test the inspector asks "Did it work?" once; the answer is kept
  under the test's contract name (`triggerRumble.left`, `lightbar.cycle`,
  `stick.drift`, ...) with the time the test ended, and rides in the file.

### Changed

- **The bundled controller list now drives Direct.** Thirteen third-party
  DualShock 4 pads the list marks verified and `auto` (Hori Real Arcade Pro 4,
  Real Arcade Pro 4 V and Fighting Commander, Hori Wired Mini, Nacon Revolution
  Pro, Pro v2, Infinite and Daija, Razer Panthera, Raiju, Raiju Tournament and
  Raiju Ultimate, Armor3 Titan) now go Direct by themselves and decode as a
  DualShock 4, where they waited for a pick and decoded as generic HID.
  `054c:05c5`, imported and `optIn`, now waits for a pick where Sony's fast
  lane claimed it. Thirty-four more imported `optIn` pads of the DualShock 4
  and DualSense families still wait for a pick, and once picked decode with
  their family instead of as generic HID. A record outranks the vendor's guess.
- **PRIVACY.md** gains "Controller database updates" (2.5) and "Report a
  problem" (2.6), which describes your own words in the report and the
  Satellite connection snapshot, what each holds and never holds; its
  effective date moves to 2026-11-22.
- **PRIVACY.md** now describes what the app does with a controller as the code
  does it: it writes the player lights, adaptive-trigger effects and the mute
  lamp as well as rumble and the light bar, in USB-direct mode too, which it
  called read-only; a DualSense's or DualShock 4's own speaker plays what a
  satellite sends for it, and its own microphone opens only with that
  controller's Microphone switch on, streaming to a satellite that carries it,
  and not muted; the gamepad stream's list names those frames; the
  capabilities table names the controller's own audio device, which the app
  opens through SDL2's audio over WASAPI; and the inspector's tests, the
  microphone test among them, are described, with their answers in the file.
  The sentence that the app does not access the microphone or the clipboard is
  replaced: the only microphone it ever opens is a controller's own, and it
  writes to the clipboard only for *Copy events* on the Diagnostics page.
- **PRIVACY.md** lists every header the update check and the controller
  database check send; says a mail app may leave the report's file out and
  that Explorer then shows it; and its capabilities table gains
  `dish.tinkernorth.com`, the registry values read under
  `HKEY_LOCAL_MACHINE`, the mail hand-off, the controller and diagnostics
  folders, the descriptors read through a controller's USB hub, the USB host
  and power reads, and the Bluetooth radio check.

### Fixed

- **A pad SDL has no mapping for now rumbles.** A controller SDL opens as a
  raw joystick reported rumble to the host and was offered the bench's rumble
  tests, but its output was never applied, so neither the game's rumble nor
  the bench's reached it. Its rumble now goes out through the joystick's own
  handle (`SDL_JoystickRumble`). Rumble is all such a pad claims, so nothing
  else is ever written to it.

### Notes

- The compiled Direct tables stay, and a test requires every row to match its
  database record. `kKnownModels` and Sony's five named pads answer first; for
  every other id, the Nintendo, Sony and other vendor guesses included, a
  record in force decides how the pad is read at its next attach
  (`tests/PARITY.md`). dbVersion 1 changes the 48 ids named
  under Changed.
- Hot path: the session counts each message kind it sends and receives with
  relaxed atomics. The router records each pad's output lane on every rumble,
  light-bar, player-LED, trigger-effect and mic-lamp message it routes
  (`SlotRouter::recordLane`): one `system_clock::now()` read and three relaxed
  atomics. A Direct pad's output worker records a verdict after every write
  (`OutputWorker::recordVerdict`): one clock read, one seqlock write of the
  verdict, and the report writer's store of the call's `GetLastError` (or of
  0). No thread on the input, USB, receive or mic path takes
  a new lock. The raw-HID
  read loop loads one relaxed word per report where it loaded its running flag,
  which also says whether a capture is armed, and while one is it copies at
  most 64 bytes into a slot fixed with the claim, for twenty reports. The SDL
  thread reads each pad's family pinned at attach instead of looking it up per
  output command.
- Hot path (the bench): each light-bar, player-LED, trigger-effect and
  mic-lamp message a session's receive thread routes now passes its slot's
  surface ledger first (`SurfaceLedger::rememberWith`): the senders' turn flag
  (a compare-and-swap that yields only when two senders of one pad meet), a
  generation bumped around about five sequentially consistent word stores,
  and one load of the test's hold bits. Moonlight's light bar and the mute
  lamp take the same ledger on the GUI thread. No `TrackedMutex`, no
  allocation, and the ledger's readers never hold a sender up; rumble
  messages pass no ledger, and input reports are untouched. The SDL output
  mailbox gains a trigger-rumble kind; its fields are reordered so its state
  still copies as five words. At quit the SDL thread drains its pads'
  mailboxes once more, after the loop and before the pads close.
- Hot path (the raw joystick's rumble): the SDL thread now drains a raw
  joystick's output mailbox each pump cycle, as it does a game controller's,
  and picks the pad's handle by a switch on the kind already in its record;
  no lock, no allocation and no extra lookup per command.
- No wire change. The snapshot route is a new REST call to Satellite 2.3.0.

## [2.7.1] - 2026-11-19

### Fixed

- **A controller's microphone, speaker and haptics are promised to the
  satellite only when this computer will carry them.** Dish told the satellite
  it would play a DualSense's haptics as audio whenever the controller's sound
  output had four channels and its speaker switch was on, and the same for the
  speaker and the microphone, but it opened the voice, or the microphone, only
  once the satellite had also said it carries that direction, and never for an
  endpoint the audio stack refused to open. The satellite trusts the promise:
  for the haptics lane it sends the game's haptics as audio instead of turning
  them into rumble, so in that gap a game's haptics went silent while every
  screen said all was well. The promise now follows the same rule as the
  voices: the controller's audio function, its switch, the satellite's own
  word on the direction as Dish last read it, and an endpoint this computer
  actually opened. An endpoint the audio stack refuses takes its lane off the
  promise, and Dish does not ask that endpoint again, until the controller is
  plugged in again or the endpoint changes; the satellite turns the haptics
  into rumble meanwhile. A session's opening request carries no audio promise
  until that session's probe has answered, so a direction the satellite
  switched off between sessions is never promised, and one it switched on
  reaches a connected Dish at its next session, as it did for the voices
  before.

## [2.7.0] - 2026-11-15

### Added

- **The controller inspector shows a controller's extra buttons.** Its live
  input now names a back paddle, the Misc 1 button (a Switch Pro Controller's
  Capture, the new Steam Controller's "..."), a trackpad or trigger click and a
  stick or grip touch as you press them, next to the usual buttons. A right
  click and a turn of the scroll wheel show under the touchpad, for the Mouse
  pick of a Steam Controller's trackpads once this client offers it. Before,
  the inspector showed only the buttons an Xbox controller has.
- **A Steam Controller picks what its trackpads are.** A Steam Controller's card
  gets a Trackpads pick: Right stick (the 2015 model's right trackpad stays the
  right stick, as before), Touchpad (both trackpads on the emulated
  controller's touch surface, the left on its left half and the right on its
  right half) or Off. The 2015 model starts on Right stick; the 2026 model,
  which has a real right stick, starts on Touchpad when the emulated
  controller has a touch surface and Off otherwise. A trackpad click goes where
  the pick puts the trackpad, and nowhere twice; a click nothing uses reaches
  the host as an extra button on protocol 4. A Mouse pick (right trackpad as
  the pointer and left button, left trackpad as the wheel and right button) is
  built and tested but offered only once this client routes a pad as the
  host's mouse, which it does not yet. Not tried on a real Steam Controller.
- **DualSense Edge as a controller type.** A Satellite that offers it can be
  asked to plug in a DualSense Edge: a DualSense whose two back buttons and two
  Fn buttons are the extra buttons a controller sends on protocol 4, so a Steam
  Controller's back buttons or a real Edge's reach the game. It sits last in the
  list and Dish never picks it on its own; a real DualSense Edge is the one
  controller it is suggested for.
- **A controller's extra buttons reach the host.** On a Satellite that speaks
  protocol 4, a Steam Controller on USB direct sends its back buttons: the 2015
  model's two grips, its trigger clicks and a click on its left trackpad while a
  finger rests on it; the 2026 model's four back paddles, its "..." button, its
  trackpad and trigger clicks and its stick and grip touches. A DualSense Edge on
  USB direct sends its two back buttons and two Fn buttons, a Switch Pro
  Controller its Capture button, and a controller read through SDL sends the
  paddles and extra button SDL's own mapping names. What
  the host makes of them is up to the controller type Dish emulates there, which
  the next updates extend. Not tried on a real Steam Controller or DualSense
  Edge yet.
- **Room on the wire for a controller's extra buttons.** `[wire-coordinated]`
  Protocol 4. Dish now speaks Satellite protocol 4: on a connection that
  settled on it, every controller report carries a second word for the buttons
  an Xbox pad does not have (back paddles, the Steam Controller's "..." button,
  trackpad and trigger clicks, the capacitive touches), and a controller that
  sources them says so in its capabilities. This update adds the word and the
  claim; the controllers that fill it follow. An older Satellite keeps working
  at protocol 3 and sees exactly what it saw before.
- **The 2026 Steam Controller over USB direct, not yet tried on a real one.**
  The wired controller (`28DE:1302`) and its two wireless dongles (`28DE:1304`,
  `28DE:1305`) can be taken over on the direct path, ported from SDL's driver
  for the pad: Dish switches off its keyboard-and-mouse mode and turns on its
  motion sensors, sends that again every 3 seconds because the controller's
  firmware turns the mode back on otherwise, and reads the sticks, triggers,
  buttons, motion and battery. Rumble from the host drives the controller's
  haptics, repeated while it runs because the controller stops it on its own.
  Letting go of the controller turns its keyboard-and-mouse mode back on. Like
  the 2015 Steam Controller it is never taken over automatically, only when you
  pick direct on its card. Its trackpads follow its Trackpads pick, and its
  back paddles and quick-access button reach the host as extra buttons on
  protocol 4.

### Changed

- **A satellite that cannot be reached says why.** A refused connection, one
  that got no answer and one that could not be secured all read "Server
  unreachable — check it's powered on and on the same Wi-Fi". Now a refused
  connection says the machine is on but Satellite is not running there, one
  that got no answer says the satellite stopped responding, and a failed
  secure connection says that. Every other cause keeps the old sentence, and
  Dish retries each of them exactly as before. A remembered satellite that
  stays off is logged once, and again only when the reason changes, instead of
  on every retry.

- **A host is sent the lower of the controller's battery and the PC's.** When
  two batteries compete, the controller's own and the PC's, the lower one is
  what the host sees, on every path and on a Moonlight host too. A controller
  on a cable that reports its own charge (a DualSense or DualShock 4 over USB,
  a Switch Pro) used to send only the PC's battery, and a controller read
  through SDL sent its own level even when the laptop's was lower. A
  controller with no charge reading of its own still sends the PC's battery.
  The controller card keeps showing the controller's own charge.

### Fixed

- **Pairing with a satellite one protocol version behind works again.** The
  pair offered this build's protocol version and nothing else, so a satellite
  that speaks only an older one answered every pairing attempt, from a first
  connect, the PIN sheet and an approval request alike, with "different
  protocol versions", while a session on a key already held negotiated down
  without trouble. The pair now re-offers the version the satellite named, as
  the session does and as dish-android and dish-mac do, and the session that
  follows starts at that version. A satellite with no version in common still
  says which end must update.
- **The privacy policy names the computer's own battery.** Since a
  controller reports the lower of its battery and the computer's, Dish reads
  this computer's battery level and charging state from Windows' power status
  and sends it to the bound satellite; the policy listed only the
  controller's readings. It now lists both.
- **The update-check schedule and the satellite reconnect schedule no longer
  share two names.** Each defined its own `backoffDelayMs` and `kBackoffBaseMs`
  in the same namespace, one counting seconds for a satellite and the other
  minutes for the release host. A source file that needed both would not
  compile, and a MinGW build could have merged the two at link time. The update
  schedule now has a namespace of its own, as in dish-linux. How often Dish
  checks for updates and retries a satellite is unchanged.
- **A remembered satellite or a beacon with a public address no longer raises
  an error on every reconnect.** Dish still refuses to connect to an address
  outside the local network, where a satellite never is, but it now says so
  only when you start the connect or the pairing yourself. Before, every
  background reconnect and every scan showed "Refusing to connect to a
  non-local address" again.

- **Two of the same controller on USB direct are two controllers, not yet tried
  with two real ones.** Two devices of one model plugged in at once (two
  DualSense controllers, two Steam Controller receivers) shared one entry: only
  one of them was taken over on the direct path, and the claim opened whichever
  matching device the system listed first, which was not always the one meant.
  Each device is now tracked and claimed on its own, told apart by the device
  instance Windows gives it, so unplugging one leaves the other's controllers
  where they were, and a pad that fails to claim keeps only itself off the
  direct path. The first device of a model keeps the card it always had, so its
  binding and saved settings carry over; a second one gets a card of its own.
  The direct-path pick is still one per model.

- **The seqlock race test no longer depends on its reader ever finding a gap
  between writes.** Its writer rewrote the value in a loop that never paused
  and the test asserted that at least one of 200,000 reads had landed; a read
  slower than one write cycle (a Debug build on a busy runner) overlaps a
  write every time, so dish-linux's gcc Debug lane, which runs the same file,
  failed with `accepted > 0` while the seqlock was right to refuse each of
  those reads. The writer still runs free,
  but holds off once the reader has failed 64 reads in a row, until one lands;
  the reader decides when the race ends (at least 200,000 reads, 1,000 of them
  landed, and the writer's 1,000th value seen). The torn-read check is as
  strong as before: a seqlock mutated to accept every read fails it.
- **The route-table test that republishes under a reporting thread no longer
  depends on when that thread starts.** It republished a fixed three hundred
  times and then asserted that a report had been routed, which assumed the
  reporting thread had started by then; on a loaded CI runner it had not, and
  the test failed in Release with nothing wrong in the code. The reporter now
  counts its reports and the republishing keeps going until a thousand of them
  have landed under it, and the report the test asserts on is sent after the
  storm, under a table it has just published.

- **Every controller on a Steam Controller wireless receiver reads on USB
  direct, each as a controller of its own, not yet tried on a real receiver.** A
  receiver serves up to four paired controllers, the 2015 one (`28DE:1142`) and
  both 2026 ones alike, but USB direct read one controller per model: only the
  one on the first slot the system listed reached the host, the others read
  nothing, and a first slot with no controller on it kept the claim and stayed
  silent. Picking direct on the receiver now reads every slot. Each controller
  gets its own card and its own satellite or Moonlight binding, shows up when it
  is switched on, leaves when it is switched off and comes back on the same
  card. While none is switched on, the receiver's card says Dish is reading it
  and waits for one. A controller just paired to the receiver counts as
  connected, as it does for SDL. The receiver's own card is where direct is
  picked and carries no binding; each controller's card does. A controller
  switched off and on again shows its battery level again at once, unchanged or
  not. A controller's input no longer pauses while Dish sends it its settings,
  which now go beside the input rather than in its way. Unplugging the receiver
  no longer freezes the window for a moment per controller.
- **Rumble on a DualSense in USB direct mode asks the pad the way its own
  driver does.** Dish set only the "compatible vibration" flag. The Linux
  driver and SDL also switch the pad from audio haptics to classic rumble in
  the same report and, from firmware feature version 2.21 and on every
  DualSense Edge, use the revised rumble mode instead. Dish now reads the
  pad's firmware version once when it takes the pad over and sets the flags
  the kernel does; a pad whose version cannot be read keeps the original mode,
  the one every firmware has.

## [2.6.0] - 2026-11-02

### Added

- **Each release carries its own measurements.** The release workflow runs
  the input-path benchmark on the tagged code and attaches
  `measurements-<version>.md` and `measurements-<version>.json` to the
  release: how long a pad's report takes from the moment Dish has it to the
  satellite, in seven scenarios, and every lock each thread took on the way.
  A release whose controller, receive or microphone threads take a lock is not
  published, and each report is compared with the previous release's.

### Changed

- **Pads are read every half millisecond, and each change goes out once.**
  While a controller is plugged in, Dish reads it every 0.5 ms on a
  high-resolution timer instead of SDL's 1 ms sleep, which read it every 1.5
  to 2 ms. A 1 kHz pad's input reaches the satellite well under half a
  millisecond after Windows sees it, instead of half a millisecond at the
  median, and almost no report is skipped. A stick moved diagonally sends one
  packet instead of two, and a report that changed nothing sends none.
- **Nothing on the input or feedback path waits for anything else.** Sending
  a report takes no lock and never waits for the network: a full send buffer
  drops the packet, as the network itself would, instead of holding the pad's
  next report, and a pad's microphone sends the same way. Rumble, light-bar
  and the other feedback reach a pad through a mailbox its own thread empties,
  so a slow pad on the direct USB path can no longer hold up the session's
  other traffic. The threads that read pads and the network ask Windows for
  game priority, and Dish asks for the 1 ms timer itself rather than relying
  on SDL to.
- **A DualSense or DualShock 4 on the direct USB path sends its touchpad the
  way Android does.** A touch, a lift or a click goes at once, a move at most
  every 8 ms, and an idle touchpad nothing, which takes such a pad from about
  two packets a report to about one.
- **Sending to a Moonlight host no longer waits behind the receive side.** The
  receive thread waits for the host without the lock the senders need.

### Fixed

- **Picking Direct for a pad that was being unplugged no longer crashes
  Dish.** The claim locked the same lock twice when the pad had gone between
  the scan and the claim.

---

## [2.5.0] - 2026-10-26

### Added

- **Dish notices the lid.** It listens for the laptop lid opening and closing
  and logs each change. When a sleep that began with the lid closed paused a
  stream, the window says "Streaming paused while the lid was closed" once
  after the resume, so a stream that stopped in a bag is not a mystery.

### Changed

- **Settings and the README say what keep-awake cannot do.** Keeping the
  computer awake only stops idle sleep: Windows lets go of every such hold when
  the lid closes, and closing the lid still sleeps the way the power plan says.
  Settings, Power now says so and points to Windows' "Choose what closing the
  lid does". The README explains why away mode is not used: it only exists on
  older S3 laptops, does nothing on Modern Standby ones, and makes Windows
  report Dish as playing media.

### Fixed

- **The pairing sheet takes the satellite's 4-digit PIN.** It waited for six
  digits while the satellite shows four, so a typed PIN could never be
  submitted and pairing only worked through approval on the satellite. The
  sheet now has four cells, says "Enter the 4-digit PIN", and reads the length
  from the same constant the tests pin.

## [2.4.0] - 2026-10-25

### Added

- **Diagnostics shows each controller's USB ID**, so a report about a pad Dish
  does not recognise carries the identity needed to add it.

### Fixed

- **A Direct controller that re-enumerates comes back instead of going quiet.**
  Some pads re-enumerate on USB while they stay plugged in: an 8BitDo pad when
  its mode is switched, a wireless adapter cycling through identities. The
  Direct claim died with the old device, and since the pad never left the bus
  the slot stayed, the satellite kept its virtual pad, and nothing moved. Dish
  now notices the ended claim within a second and claims the pad again, or
  settles on Standard with the reason on the card.
- **A Direct claim that reads nothing it can use falls back to Standard.** A pad
  whose reports Dish cannot decode, or a Sony or Nintendo pad that sends none,
  no longer sits in a Direct slot that streams nothing: the claim is released,
  the system path takes over, and the card says "sent nothing Dish could read".
  An 8BitDo adapter in its Switch or PS Classic mode does exactly this.
- **8BitDo pads in D-input mode have their buttons in the right places on
  Direct.** The M30 and both 8BitDo USB wireless adapters declare their buttons
  in 8BitDo's own order, which Dish read as DirectInput's: Start never arrived,
  Heart landed on X, Z and C on Back and Start, and L and R clicked the sticks.
  Z and C are the shoulders now, L and R the triggers, Heart is Guide, and
  Start is Start.
- **The PlayStation Classic controller decodes on Direct.** It, and the 8BitDo
  adapters in their PS Classic mode, were handed the DualShock 4 decoder by a
  rule that made every other Sony product a DualShock 4, so the two-byte report
  never decoded. It has its own layout, with the d-pad read as a d-pad.
- **The Guide button reaches the host from a pad on the Standard path.** It was
  never forwarded; it arrives as Guide on a satellite and Home on a Moonlight
  host.
- **A generic HID pad's axis bounds are scaled in 64 bits**, so an axis that
  spans the whole 32-bit range cannot overflow into a stick that reads wrong.
- **The setup wizard no longer pre-selects a Steam Deck's own controls when
  another pad is plugged in.** The Deck's built-in controls are named "This
  Steam Deck's controls", and the controller list keeps one order from one
  refresh to the next.

## [2.3.0] - 2026-10-20

### Added

- **The installer asks about privacy.** A Privacy page after the tasks page
  says what can leave the PC (the update check against GitHub and, after a
  crash, one report to Sentry), offers both as checkboxes that are on by
  default, and links the full policy. An upgrade keeps the existing choices
  and says so. Silent installs answer with `/UPDATECHECK=yes|no` and
  `/CRASHREPORTS=yes|no`. The installer leaves the answers under
  `Software\TinkerNorth\Dish\InstallDefaults`, and the app applies them once
  at its next start, never over a choice made in Settings afterwards.

### Changed

- **A code signing policy in the README.** Free code signing on Windows is
  being set up through SignPath Foundation; the README states who signs, what
  is signed and from where, and what the signed package contains. Until it
  lands the installer stays unsigned and SmartScreen keeps warning.
- **Opus decoding moved off the receive thread.** Speaker and haptics frames
  are copied onto the playout engine's own thread (at most eight waiting, the
  oldest dropped), so a decode burst no longer delays the heartbeat ack behind
  it or inflates the measured round trip.

### Fixed

- **A stick pushed all the way up now reads as up, not down.** SDL reports a
  stick's Y axis with down positive and the wire carries up positive, so Dish
  flips it. At the very top of the stick's travel SDL reports -32768, the one
  16-bit value with no positive mirror, and the flip wrapped it round to full
  down: in a game, holding a stick fully forward walked backwards and looking
  up looked down. Both sticks of every pad on the Standard path were affected,
  generic pads included, whether streaming to a satellite or a Moonlight host,
  and an Xbox pad reaches that value every time a stick is pushed fully up.
  The flip now saturates, so full up reads as full up.
- **The microphone's sequence no longer restarts on a reopen.** A mute, a
  toggle, a lost and regained route or a device rename closed and reopened the
  capture, and the new capture counted from 0 again; the satellite's reorder
  window then dropped every frame as late for as long as the old count ran
  ahead, up to ten minutes of silent voice after a long call. The engine now
  keeps one count per slot for its whole life.
- **The playout queue is capped.** A burst after a stall, or a pad whose clock
  ran slower than the stream's, piled windows into the device queue that never
  drained back to the two-frame cushion, so latency only grew. A window that
  would push the queue past eight frames (the cushion plus one full burst of
  the reorder window, 160 ms) is dropped instead.
- **A stream that restarts under a living voice plays again.** The satellite
  restarts a lane's count when it re-plugs the pad or heals the session; a
  voice nothing else changed about kept its old window and read the whole new
  stream as late. Ten late frames in a row now prime a fresh window.
- **A replugged audio endpoint reopens.** An unplug and replug that both landed
  between two route resolves kept the dead device handle, because the routes
  read the same by name. A departed device now closes its voices and captures
  at once, and the next resolve reopens them.
- **The local crash files are written again when crash reporting is on.** The
  Sentry SDK's crashpad installs its own exception filter on top of the app's
  during `sentry_init` and never calls on, so with *Share crash reports* on,
  the default, a crash wrote no `crash.dmp` and no `crash.log` at all, against
  what the privacy policy promised. The handler now puts itself back on top
  after every arm and chains to what the SDK installed, as the satellite does,
  so both record the crash; with nothing installed it continues the search so
  WER still sees a real crash instead of a silent exit.
- **Opting out mid-session stops the very next report.** `sentry_close` leaves
  crashpad's handler and database in place on Windows, so a crash after an
  opt-out could still be dumped and uploaded. The SDK now runs with the user's
  consent required: given when the switch arms it, revoked before the close
  when the switch disarms it, which is what the handler reads at the next
  crash.
- **`abort()`, an uncaught exception, a pure-virtual call and an invalid CRT
  parameter now leave crash files too.** None of them reaches an exception
  filter; the handler now catches SIGABRT, names the reason in `crash.log`
  and chains to the previous handler, and routes the other three through it.
- **The privacy policy names the SDK's state directory**
  (`%LOCALAPPDATA%\TinkerNorth\Dish\sentry\`), adds it to the wipe step, and
  says how the opt-out works; the code's comments no longer call the switch
  "opt-in".
- **A Moonlight pairing typed with the wrong PIN is refused by Dish, with its
  secret unsent.** Phase 3 now checks that the hash the host sent in phase 2
  is the one its secret completes, which only a host holding the same PIN can
  produce; before, the host was the only side checking, one phase later.
- **Every Moonlight HTTP call has a deadline.** Five seconds over plain HTTP,
  ten over TLS, two minutes for the pairing phase that waits on the PIN being
  typed. A host that accepted the connection and never answered used to leave
  the call waiting for good.
- **The touchpad click reaches a Moonlight host.** A DualSense's click is a
  button in the pad frame, not a touch event; Dish now replays the frame with
  it on each click edge and keeps it on while held. Only the finger positions
  were forwarded before.
- **One pad for the three Dish clients.** `[wire-coordinated]` with dish-android
  and dish-linux: the emulated Xbox and Nintendo pads now carry trigger rumble
  and a battery; every type's advertised buttons leave out the mic-mute bit the
  frames already strip; a wired pad reports its battery as not present rather
  than charging; a session ends with the termination type Wolf's control
  protocol names (the older one is still read) and keeps alive with the ping
  captured from a real client.

## [2.2.1] - 2026-10-05

### Changed

- **The dish faces its signal.** The dish glyph aimed up and to the left while
  the signal arcs sat at the upper right. The reflector now points at the
  signal in every state glyph and in the app mark, so the window icon, the
  tray icon and the installer read the same way.

## [2.2.0] - 2026-10-04

### Added

- **A Diagnostics page.** Settings opens a page that shows each satellite's
  session (the protocol settled and offered, the epoch and controller bitmap
  on the host against what Dish applied, the round trip's median and tail,
  missed heartbeats, mouse control and audio), each controller down to the
  wire (path, claim, rates, battery, its binding's index and advertised
  capabilities, the declared touchpad mode, and the capability table with
  its reasons), a flight recorder of link and pad changes with a Copy
  button, the Bluetooth adapter's state, and an input inspector with live
  sticks, triggers, buttons, motion and touch, drift and range tests for the
  sticks, and a rumble bench that buzzes a pad whatever its Rumble switch
  says.

### Fixed

- **Switching Motion off stops the gyro reaching a satellite host.** The switch only
  cleared the capability the pad declared; the samples kept flowing.
- **Forgetting a satellite while it was pairing or connecting could crash
  Dish, or bring the satellite back.** A late reply from a forgotten
  satellite was still handled: it could read memory Dish had already freed,
  or write the pairing key back and remember the satellite again. Replies
  for a forgotten satellite are now dropped, and a reply from before a
  Forget no longer reaches a satellite paired afresh under the same name.
- **A reinstalled satellite says so.** Its changed security identity read as
  "unreachable": a PIN pairing failed with that word, and a connection in
  the background retried forever. Dish now says the identity changed and
  asks you to forget the satellite and pair again; an approval request that
  meets a changed identity or another protocol version says which, instead
  of reading as the operator's decline. A satellite that was only ever
  seen, never paired, can still pair after a reinstall, and forgetting a
  satellite forgets the certificate its address was trusted with.
- **A session granted after you pressed Disconnect is handed back** to the
  satellite instead of starting anyway, or holding the satellite's slot
  until its own timeout.
- **A pairing key carried over from an older build no longer stays behind in
  plain text** once it has been wrapped for your account, and forgetting
  that satellite is no longer undone at the next start.
- **A stray datagram from a satellite's address no longer hides that
  satellite from a scan.**
- **The Rumble switch works.** Turning rumble off for a pad did nothing, and
  the switch showed on again whenever the page reopened. The choice is now
  kept per pad, a pad switched off gets no rumble from a satellite or a
  Moonlight host, switching it off stops a motor that is already running,
  and the wizard starts from your choice. A pad's motion, rumble, mic and
  speaker switches now follow it when it is claimed for Direct or released.
- **The touchpad's Pad choice works on a satellite.** Applying it turned the
  touchpad off until the next restart, a host never picked for read as Off
  while Dish forwarded touch, and a DualSense-type binding never forwarded
  touch at all. The wizard starts from the satellite's own pick, and a
  binding that cannot carry the touchpad leaves the host's pick alone.
- **Mouse is no longer offered for the touchpad.** Dish cannot route the
  touchpad as a mouse yet, but the wizard and the binding page offered it
  and could report it as supported, which left a dead touchpad.
- **The Home page no longer says Standard mode cannot carry gyro or
  touchpad.** It can, for every pad whose sensors and touchpad SDL reads.
- **The tray icon comes back after Explorer restarts.** The tray's window
  could not receive the message Windows sends for that, so a Dish hidden to
  the tray was left with no icon to bring it back, and a close sent to
  every window of the process no longer takes the tray's window with it.
- **The Moonlight keepalive no longer runs on the window's thread.** A stall
  there (a host answering slowly while Dish connected) could let Sunshine
  end the session after ten seconds without hearing from Dish.
- **A Moonlight host that refuses a launch is reported as refusing it**,
  with the host's own message, instead of as unreachable, and a pairing
  step the host refuses keeps the host's message.
- **Forgetting a Moonlight host while a request to it was still in flight
  could end Dish.**
- **A paired Moonlight host no longer reads "Trust lost" on the first probe
  of a run** while its mutual-TLS answer is still on its way.
- **Changing a bound pad's emulated type no longer unplugs it on the host.**
  The change went through unbind and bind: on a host carrying one pad that
  ended the game and launched it again, and on a shared host the pad could
  come back under another number. The pad keeps its number and is replugged
  only where the host would build a different pad for it.
- **An app the Moonlight host no longer lists is dropped as the pick**
  instead of being launched and refused on every attempt, and a host with
  no pick starts the first app it lists.
- **A pad's Motion switch holds its motion back from a Moonlight host too.**
  It only reached satellites.
- **A Moonlight binding's touchpad pick is honoured.** Off keeps the touches
  from the host, Pad sends them for a type whose pad has a touchpad, and a
  finger held across a re-apply or a stream restart is lifted on the host
  instead of read as a move of a contact it never saw go down. The binding
  page reads the touchpad as what reaches the host.
- **A Moonlight pairing trusts the certificate the host handed out in its
  first step, and no other.** Whatever answered on the host's TLS port used
  to be pinned on first sight. A completed pairing pins that certificate, so
  a host rebuilt since its certificate was pinned pairs again without being
  forgotten first.
- **Quitting a Moonlight host's app checks the host again** from wherever it
  was asked, since a host answers /cancel with success whether or not
  anything was running.

### Changed

- **A Moonlight app the host removed is named, not replaced.** Dish used to forget
  the pick and start whatever the host listed first. The pick stays, nothing starts,
  and the binding page names the app with the picker under it.
- **Forget says what it does**, in the same words as the other Dish apps: Dish
  deletes its pairing, the host keeps its own record until you remove it there.
- Every HTTP exchange with a satellite or a Moonlight host runs on the
  thread that made it, over one HTTP/1.1 transport shared with the Linux
  app; a host presenting a certificate other than the one Dish pinned is
  sent nothing at all.

## [2.1.0] - 2026-09-21

### Security

- **Pairing secrets are encrypted at rest.** The satellite pairing key and the
  Moonlight client's private key were stored as plain text in the registry
  hive, a documented trade-off that this client alone in the family made
  (Linux keeps them in the keyring, Android in the Keystore, macOS in the
  Keychain). They are now wrapped with the Windows Data Protection API for
  your account: another account on the PC, or a copy of the hive taken
  elsewhere, cannot open them, while a program running as you still can,
  which is the same reach every sibling store has. Keys an older build stored
  are wrapped in place on the first run, so nobody re-pairs for this.

### Added

- **Running in the background.** Closing the window leaves Dish streaming
  behind a notification-area icon whose menu is the way back (*Show Dish*) and
  the way out (*Quit*); a click on the icon brings the window back, and a
  one-time balloon says so the first time it happens. The hide is gated on the
  shell actually accepting the icon, so a session where it refused keeps
  quitting on close rather than stranding a running process with no window
  and no menu; the icon comes back when Explorer restarts. *Keep running in
  the background* in Settings turns it off. Dish for Linux has had this since
  0.1.2; this is the same design on Win32.
- **Sleep and resume.** A suspend (`PBT_APMSUSPEND`) closes the satellite
  sessions before the machine goes down, and the resume rescans and re-opens
  them instead of waiting out the ~10 s heartbeat death. Tearing down first is
  load-bearing: a session the machine slept through comes back Faltering,
  which slips past both reconnect guards, so nothing would ever reopen it.
- **The link-tier cue.** Every host row (Connections, Moonlight hosts, the
  wizard's destination step) carries the rank its link has, the same
  three-word ladder Dish for Android draws: a Satellite link is *Fastest*, a
  Moonlight host's control stream is *Fast*. The word says why the satellite
  is the first pick before the user has tried both.
- **The protocol chip.** A satellite row says when the last session negotiation
  had something to say about versions: a soft *Satellite update recommended*
  when the link works at an older protocol than this build speaks, and a red
  *Satellite update required* or *Dish update required* when the two ranges do
  not overlap and a session cannot open. A satellite that is fine, or one this
  client has not negotiated with yet, wears no chip. The verdict is the
  negotiation's own, so a newer satellite that still accepts this build reads
  as fine rather than as a demand.
- **The app-wide microphone chip.** The shell header, on every page, shows one
  state for the whole machine's controller microphones: *Mic live* when any
  bound pad's headset mic is delivering, *Mic muted* when every armed mic is
  muted, nothing when no mic is armed. One click mutes every armed slot or
  unmutes every armed slot, through the same door the slot card's mute and the
  DualSense's own button use, so the wire latch, the pad's lamp and the
  capture engine all follow. Before this the only place to see or silence a
  live microphone was the Controllers page.

### Changed

- The capability table's verdict now reads **Supported** rather than
  Available: the row says what the path can carry, not what is happening
  right now, and it is the word every Dish client uses for that row.

- **DualSense HD haptics over Satellite.** `[wire-coordinated]` Protocol 3. A
  DualSense game that vibrates through Sony's own pad library authors the
  effect as audio on the pad's two actuator lanes and never writes a motor
  byte, so a streamed DualSense stayed still in it while a local one shook.
  With a DualSense on USB whose 4-channel endpoint this machine can name, the
  client now advertises `hapticAudio` and plays `MSG_HAPTIC_AUDIO` (0x0015)
  straight into that endpoint's actuator pair, as a second stream beside the
  speaker one; the pad feels exactly what it would locally. Any other pad, or a
  DualSense whose endpoint is not reachable, keeps advertising `rumble` alone
  and a protocol-3 host reduces the lanes to motor strength for it. The haptic
  lane rides the speaker toggle and the host's own haptics switch. Older hosts
  never send the stream, and this client still settles on their version.

- **Adaptive triggers, player LEDs and the mic lamp on the Standard path.**
  A DualSense left on the Standard (SDL) path, or attached over Bluetooth,
  now takes `MSG_TRIGGER_EFFECTS`, `MSG_PLAYER_LEDS` and `MSG_MIC_LED` like a
  Direct-claimed one: the same DualSense output report the Direct path writes
  is built on the SDL thread and handed to `SDL_GameControllerSendEffect`,
  which SDL's own DualSense driver frames for USB or Bluetooth. The
  descriptor advertises the three surfaces exactly where that driver has the
  pad (it is the driver that reports the pad's LED), and the binding table's
  Link column now tells the same truth, with the adaptive-trigger and
  player-LED rows finally reading the pad's hardware and the host's catalog
  instead of a flat "no".
- **Bluetooth Sony pads attach with everything.** SDL opens a Bluetooth
  DualSense or DualShock 4 in its simple report mode unless asked otherwise,
  and in that mode reports no rumble, lightbar, gyro, touchpad or effects; a
  Bluetooth pad was buttons and sticks. The bridge now asks for enhanced
  reports at startup, so a Bluetooth Sony pad carries the same surfaces as a
  wired one. SDL's documented cost applies: the pad stays in that mode until
  power-cycled, which confuses non-SDL DirectInput apps.
- **A Direct-claimed pad shows its own charge.** The DualShock 4, DualSense
  and Switch Pro carry their battery in every input report, and the Direct
  decoder now reads it (the same bytes hid-playstation and hid-nintendo
  read), so the slot card shows the pad's charge and whether it is charging
  instead of nothing. A Direct slot also sends `MSG_BATTERY` now; it used to
  send none at all. On the wire it carries the host battery, the rule every
  Dish client applies to a wired pad, while the card keeps the pad's own.
- **Controller audio on the Standard path.** The pad's microphone, speaker
  and (DualSense) haptics used to require Direct: the endpoint matcher only
  looked at claimed pads. The audio function is a separate USB interface the
  OS keeps whichever path owns HID, so a DualSense or DualShock 4 left on the
  Standard (SDL) path now gets the same routes, caps and engines as a claimed
  one. Bluetooth pads have no audio function and are unchanged.

### Fixed

- **Speaker audio no longer buzzes the DualSense's actuators.** The speaker
  voice opened the pad's 4-channel endpoint as stereo and SDL's stereo-to-quad
  conversion duplicated the left/right pair onto channels 3/4, which on a
  DualSense are the haptic lanes. The voice now opens the endpoint at its own
  width and writes the speaker pair only.
- The setup wizard's stage labels (INPUT · DESTINATION · BINDING) and the
  banner slots' sub-lines were missing at the default and minimum window
  sizes, reappearing only once the window was made taller (in practice,
  maximized). The banner's compact threshold read the page's content column —
  about 150px shorter than the window it sits in (title bar, shell header,
  page padding) — against a window-height cutoff, so compact mode was engaged
  at sizes it was never meant for. It now measures the window itself and
  engages only below four-fifths of the minimum window height.

## [2.0.0] - 2026-09-06

Everything below ships as 2.0.0, the release where the whole Dish and
Satellite family aligns on one version number. Since 1.1.0 this client
gained the Moonlight (Sunshine/Apollo/Wolf) host path, the full protocol-2
feedback set, controller audio for Direct-claimed pads, and the unified
build story below.

### Added

- **Crash reports are actually sent now.** The Settings switch has existed since
  1.0 and, until this release, gated nothing at all: `dish::crash::install()` is
  the first statement in `main()` and the opt-out only reached a backend whose
  whole body was one log line. So a user reading "Share crash reports" was told
  something that was not happening, and a user turning it off changed nothing.
  Both halves are now true. The switch stays opt-out, matching dish-android and
  the FAQ, and it routes through the `CrashReportingController` seam that was
  already there.
  - The switch's description is now the sentence Dish for Android shows
    ("Share anonymized crash logs and stack traces with TinkerNorth to help
    fix bugs. No gameplay or controller input is included."), and all six
    catalogues carry Android's translations of it, so the three clients and
    Satellite describe one switch in one way. `PRIVACY.md` says exactly what
    a report contains, and the Help screen's privacy link now points at it
    instead of a hosted page that never existed.
  - Official builds keep debug information and upload it to Sentry at release
    time when the `SENTRY_AUTH_TOKEN` secret exists, so native frames arrive
    symbolicated. Nothing shipped carries the symbols.
  - What is behind the switch is *uploading*, and only that. `UI/CrashHandler`
    still writes `crash.dmp` and `crash.log` to `%LOCALAPPDATA%\Dish\` on every
    crash, armed before the preference has even been read, because a crash
    during startup still deserves a local artifact. Turning reporting off never
    costs you those files; it stops them being sent.
  - A build additionally has to carry a DSN before anything can transmit.
    `DISH_SENTRY_DSN` is empty in CMake and only `release.yml` fills it in, from
    a repository secret. Secrets are not exposed to forks, so a local build, a
    PR build and a fork build cannot report regardless of the switch. Unlike
    satellite there is no separate release-version flag to key an environment
    off (the `release` preset is shared with `windows-ci.yml` and `codeql.yml`),
    so the Sentry environment is *derived* from the DSN: `production` when one
    is compiled in, `development` otherwise. One mechanism, so the label cannot
    drift from the thing that decides whether anything is sent.
  - Session tracking is turned off, because it defaults to on and would report
    every launch and quit of a desktop app; the crash is the payload. PII is off
    by not touching it: sentry-native does not send it by default, and the
    setter that would change that exists only on Nintendo Switch.
  - Disarming is immediate. Flipping the switch off calls `sentry_close()` then
    and there rather than at the next launch, so withdrawing consent stops the
    next crash from being sent and not the one after it.
  - Two new runtime parts ship with the app. `sentry.dll` is a link
    dependency, so a bundle without it will not start at all (0xc0000135).
    `crashpad_handler.exe` is subtler: sentry-native uses the crashpad
    backend, whose handler is a SEPARATE PROCESS that vcpkg keeps in its
    tools directory rather than deploying beside the exe. Missing, Dish
    starts and runs perfectly and captures nothing, so CMake stages it next
    to the executable, `DishSetupImage` copies it into the install image by
    name (the surrounding glob only sees DLLs), the portable bundle carries
    it, the smoke test asserts both, and configuring with the SDK present
    but the handler missing is a hard error rather than a quiet skip.

- **Controller audio, wave 1: wire + capability model** `[wire-coordinated]`
  (satellite's `MSG_MIC_AUDIO`/`MSG_SPEAKER_AUDIO`/`MSG_MIC_LED`; dish-android
  shipped the client reference). This lands the protocol-2 audio extension's
  plumbing without yet turning any audio on:
  - the wire: `MSG_MIC_AUDIO` (0x0012) send path, `MSG_SPEAKER_AUDIO` (0x0013)
    and `MSG_MIC_LED` (0x0014) dispatch, the `mic`/`speaker` descriptor caps,
    and the datagram ceilings (1500-byte receive buffer, 1472-byte inner
    payload guard) a full-size audio frame needs;
  - the pure cores: the 2-frame reorder window (`core/audio/AudioJitter.h`,
    the third mirror of satellite's — edit together) and the pinned Opus
    formats (mic mono VOIP 32 kbps DTX, speaker stereo AUDIO 96 kbps, both
    VBR + in-band FEC) behind `core/audio/AudioCodec.h`, libopus-backed in
    `source/audio/OpusAudioCodec.*` (new vcpkg dependency: `opus`);
  - the host verdict: `GET /api/server/capabilities` is now probed after every
    session PUT for the `controllerAudio` block (per-backend `audio` fallback),
    so the capability table's mic/speaker host layer reflects what the host
    will actually carry — conservative "no audio" until a probe says yes;
  - the model and UI: Microphone and Controller sound rows in the capability
    matrix and per-binding toggles (mic defaults OFF for privacy, speaker ON),
    persisted like the motion toggle; `wButtons` bit 0x0800 reserved as the
    DualSense mic-mute state.
- **Controller audio, wave 2: the audio itself** `[wire-coordinated]`. A
  Direct-claimed DualSense (or DS4 v2) now carries real audio end to end:
  - pad-to-endpoint routing: the claimed pad's HID product string is matched
    against the WASAPI endpoints SDL enumerates, with every ambiguity
    resolving to "no route" (two pads sharing a name, duplicate endpoint
    names, a name containing two pads' strings) — routes re-resolve on claim
    changes and audio hotplug, and a change re-declares the slot's descriptor;
  - the capture engine: the pad's own headset mic, windowed to exact 20 ms
    frames, Opus-encoded and sent as `MSG_MIC_AUDIO`, one seq per window
    including failed encodes. THE PRIVACY INVARIANT: muted, toggled off,
    unrouted, unstreaming or unwelcome at the host means the capture device is
    CLOSED and zero packets leave — never silence in their place;
  - the playout engine: `MSG_SPEAKER_AUDIO` through the reorder window and
    Opus FEC/PLC to the pad's own speaker endpoint, with a two-frame start
    cushion rebuilt as silence after the satellite's suppressed-silence
    stretches;
  - the DualSense mute button: decoded as an edge onto a latch that folds the
    mute STATE into `wButtons` (0x0800) on the read thread, mirrored to the
    app's mute state, stripped from Moonlight's button words; the slot card
    and Configure binding show the local truth with a click-to-toggle control,
    and the pad's mute lamp answers locally at once (a later host `MSG_MIC_LED`
    repaints it — last writer wins on the pad);
  - `MSG_MIC_LED` actuation: the DS5 lamp + mic-amp power-save bit, shadowed in
    the per-claim feedback state so rumble/lightbar/player-LED/trigger writes
    re-assert it instead of stomping it;
  - `SDL_INIT_AUDIO` is owned by the audio gateway, not the gamepad bridge, so
    gamepad re-inits never take a live stream down; the bridge's event loop
    forwards audio hotplug.
  Mute is deliberately session-scoped (not persisted): it clears when the pad
  leaves, the way the hardware's own mute does; the durable off-switch is the
  per-binding Microphone toggle, which still defaults OFF.

- **Protocol 2** `[wire-coordinated]` (satellite #86, #87; dish-android #174,
  #175). The version is now negotiated rather than assumed: the client offers 2,
  the satellite settles the session on that offer and echoes it back, and the
  *settled* version keys the wire frames. A satellite that predates versioning
  echoes 1 and keeps working on the v1 frames. A 409 whose range still overlaps
  ours is re-offered at the satellite's ceiling instead of dead-ending, and one
  that does not names which end has to update.
- **The POINTER frame** (0x000C, v2, 19 bytes). The touchpad click moved out of
  the finger flags into a buttons byte and a signed vertical wheel was appended.
  A physical pad's touch surface reports one click and no wheel, so the right,
  middle and wheel fields ride as zero rather than being synthesised from
  gestures the user never made.
- **Feedback to a Direct-claimed pad.** The USB-direct claim path gained an OUT
  report path, so a raw-HID claim now drives the pad as well as reading it:
  - rumble and the RGB lightbar, which previously fired only on the SDL path;
  - `MSG_TRIGGER_EFFECTS` (0x0010) replays the game's own DualSense
    adaptive-trigger blocks verbatim;
  - `MSG_PLAYER_LEDS` (0x0011) drives the DualSense indicator bar and the Switch
    Pro's player lights.
  The descriptor advertises the actuator, not the hardware: a capability is
  claimed only where a report would actually land, so the satellite never sends
  into a path that would drop it.
- **Moonlight touch.** A bound pad's touchpad now reaches the host as
  `CONTROLLER_TOUCH` events: the full-state frame is diffed into per-pointer
  DOWN / MOVE / UP, with a tracking-id change closing the old contact before
  opening the new one.
- **Moonlight motion is subscription-gated.** Samples go out only after the host
  asks with a `MOTION_EVENT`, per (pad, motion type) and at the requested rate.
  Previously the stream ran whether or not anything wanted it.
- **Moonlight trigger rumble** is folded onto the pad's body motors and
  advertised, so a game whose only haptics are trigger effects is no longer
  silent. No pad this client can claim has impulse-trigger motors (Linux xpad
  publishes no hidraw node for an Xbox pad; Windows XInput hides one from raw
  HID), so the fold is the honest maximum rather than a shortcut. The two host
  rumble streams mix per motor by maximum, so neither can cancel the other.

### Changed

- **Build system: local builds and CI run the same rails.** `CMakePresets.json`
  (new) carries the `debug` and `release` configure lines; `windows-ci.yml`,
  `codeql.yml` and `release.yml` call the presets and the shared gate scripts
  (`scripts/check-format.ps1`, `check-qml.ps1`, `check-tidy.ps1`,
  `stage-bundle.ps1`) instead of inline copies; and new local scripts drive
  the same presets: `scripts/install-deps.ps1` (the five steps
  `install-dependencies.bat` ran, plus the pinned clang-format 22.1.4 CI
  checks with; the .bat now forwards), `scripts/build.ps1` (rewritten onto
  `cmake --preset`; the debug tree is now `build/`, CI's name, instead of
  `build-debug/`), and `scripts/ci-local.ps1` (every PR gate in CI's order;
  `-AllowMissing` downgrades a missing tool to a notice, `-WithInstaller`
  adds the installer round-trip). The presets set
  `DISH_REQUIRE_TRANSLATIONS=ON` like CI always did, so a preset build fails
  where CI would instead of silently shipping English-only.

### Fixed

- Moonlight accelerometer samples were sent in g where the wire wants metres per
  second squared, so a host read every pad as nearly motionless.
- An absent `protocolVersion` in a satellite response was read as this build's
  version rather than as 1, which would have made a pre-versioning satellite
  look like it had agreed to frames it cannot decode.
- The released portable zip (`dish-windows.zip`) shipped without
  `libcrypto-3-x64.dll`, which `dish.exe` imports directly for the Moonlight
  crypto, so it could not start on a machine without its own OpenSSL copy.
  The release smoke test never saw it because GitHub runners carry that DLL
  on `PATH` via Strawberry Perl. Both the CI artifact and the release zip now
  stage through the same `scripts/stage-bundle.ps1`, which also gives the CI
  artifact the licence texts only the release zip used to carry.

## [1.1.0] - 2026-08-24

### Added

- Configurable keep-awake, under *Power* in Settings. **Never**, **While
  playing** (the default: hold only while a bound controller has actually been
  actuated inside a 1–180 minute idle window, 5 by default) or **While
  connected** (hold for as long as a slot streams, however long the pad sits
  still). The hold now asserts `ES_SYSTEM_REQUIRED` by default and adds
  `ES_DISPLAY_REQUIRED` only on request, because forwarding a pad needs the
  computer, not the panel. Activity is measured post-deadzone against a
  reference that only advances when it moves, so a drifting stick cannot pin
  the machine awake and a slow deliberate push still registers. The streaming
  pill names the reach it actually holds and carries a **Configure** button
  through to the setting.

### Fixed

- The `⋯` overflow menus open. A Menu takes its width from its background, and
  both the Connections host menu and the Home row menu restyled that background
  without restating a width, so the menu opened at zero width — it took focus
  and drew nothing, which is indistinguishable from a dead button. Both are now
  sized to their widest item over a shared `Tokens.menuMinWidth` floor, the same
  way `ComboButton` already did it.

- With two same-model pads split across transports — one claimed over USB
  Direct, one on Bluetooth — the twin-dedup picked its suppressed SDL twin by
  list order, so it could hide the Bluetooth pad and leave the claimed pad's
  own SDL twin streaming: the wireless pad went dead and the wired one
  double-streamed. Routed twins now carry their transport and USB twins are
  always hidden first; a Bluetooth instance is only suppressed as a model's
  last remaining twin (the single-pad charging-while-paired case). The
  companion rule — a Bluetooth slot never wears its USB twin's path control —
  moved from the slot rebuild into `slotPathFields` and is pinned there.
  (Windows re-derivation of dish-android's dual-presence fix; the android
  "Use wired" pill does not port — with no USB permission broker here, the
  wired path is claimed automatically or offered by the wired twin's own card.)

- Configure binding pins its Unbind/Cancel/Apply bar to the bottom of the
  window, like the wizard's footer. Only the editor above it scrolls, so the
  primary action no longer scrolls out of reach on a short window.

### Changed

- The title bar and the rail's Home entry draw the app mark (`dish-logo`, the
  window icon's identity) instead of the plain dish silhouette, which read as
  a second satellite glyph. The plain-dish states stay the wire vocabulary's.

- **The installer is now Inno Setup.** `dish-setup.exe` is compiled from
  [`installer.iss`](installer.iss); the bespoke SFX stub, Qt Quick wizard,
  install/uninstall engine and pack tool are gone (~30k lines). The defaults
  survive: per-user with no administrator prompt, all-users on request, Start
  Menu always, Desktop opt-in, Windows 10 1809+ x64. The asset names and the
  whole auto-update chain (staging, three-point SHA-256 verification, the
  two-attempt cap, old-build relaunch on a failed apply) are unchanged. New
  behaviour: a running Dish is closed and restarted through Restart Manager
  instead of blocking the install; the silent grammar is Inno's standard
  switch set; the uninstaller is `unins000.exe` (`uninstall.exe` and
  `--purge-user-data` are gone, and `PRIVACY.md` documents the manual wipe);
  the recovery path for a broken download is `innoextract` instead of
  `7z x`. The installer wizard speaks five of the app's six languages;
  Bosnian has no official Inno catalogue yet.

## [1.0.0] - 2026-08-17

First public release of the Windows client. It reaches protocol-1 parity with
the other Dish clients, so a satellite cannot tell them apart. The list below is
what exists, not a diff against a previous release, because there is no previous
release.

### Added

- **Steam Controller over USB Direct.** The wired pad (`28DE:1102`) and the
  wireless dongle (`28DE:1142`) can be claimed on the raw-HID path: quiet-mode
  feature reports switch off the firmware's stand-alone keyboard/mouse
  emulation and enable the IMU, the 64-byte vendor state packets decode
  (sticks, right trackpad as right stick, analog triggers with Valve's 26000
  full scale, motion), and every release path restores the stand-alone
  identity so the pad keeps working as a desktop mouse afterwards. Never
  auto-claimed: the claim reconfigures a device its owner may be using as a
  mouse, so it is reached only through an explicit Direct pick on the pad's
  card. Decode and config sequences are mirrored 1:1 from dish-android's
  hardware-verified port (#154) of the Linux hid-steam / SDL drivers.
- **PDP wired Switch pads decode correctly in Direct mode.** The five wired
  models (Faceoff Wired Pro, Faceoff Deluxe, Faceoff Deluxe+ Audio, Wired
  Fight Pad Pro, Rock Candy — `0E6F:0180/0181/0184/0185/0187`) declare their
  buttons in the Switch usage order; a positional remap (mirroring
  dish-android #159 and `decodeSwitchProUsb`) maps them onto the XUSB layout,
  with ZL/ZR driving the triggers and Capture unmapped. `0E6F:0186` is
  excluded on purpose (Switch-Pro-protocol pad whose USB port is charge-only).
- **Descriptor-driven decode for generic HID pads in Direct mode.** A claimed
  generic pad is now decoded through its own HID field map (HidP preparsed
  caps: real axis usages, logical ranges, button usage indices) instead of a
  fixed-offset guess that only fit the canonical packing — the Windows analog
  of dish-android #150's "classify by descriptor, not an allowlist". The
  fixed-offset decoder remains only as the fallback when a collection
  declares nothing usable.
- **Catalog prewarm on connect.** Each time a satellite link goes Live its
  type catalog is fetched once in the background (ETag-cached), so the
  Emulate picker usually resolves instantly instead of showing a loader.
  Mirrors dish-android's `CatalogPrewarmer` (#152).

- **Satellite discovery and pairing.** mDNS `_satellite._udp.local.` queries with
  a UDP broadcast fallback for older satellites, PIN pairing over HTTPS against
  the satellite's self-signed certificate, and trust-on-first-use certificate
  pinning that aborts the request when a pinned fingerprint changes. Both pairing
  directions are supported: entering the PIN the satellite shows, or showing a
  PIN to type there.
- **Encrypted input streaming** `[wire-coordinated]`. ChaCha20-Poly1305 over UDP
  under a per-session key derived with HKDF-SHA256 from the pairing key, with a
  direction byte in the nonce. The pairing key itself never travels over UDP.
- **Declarative control plane** `[wire-coordinated]`. `PUT /api/connections`
  carries identity, an HMAC proof of the pairing key, and the whole controller
  topology; the response is the applied state, and a re-PUT converges. Per-slot
  changes (emulated type, motion capabilities, touchpad routing) ride
  per-controller routes without rotating the session token. A coded 401 is
  terminal: the key is dropped and retries stop instead of looping.
- **Controller input via SDL2**, with XInput underneath for Xbox-class pads.
  Buttons, sticks, triggers, motion, battery and touchpad go up; rumble and
  light-bar colour come back down and are applied through SDL.
- **USB-direct raw-HID path**, opt-in per `vid:pid`, for DualSense, DualShock 4,
  Switch Pro and generic HID pads that XInput does not claim. Per-model report
  decoders are pure and allocation-free, and the path is arbitrated against the
  SDL view of the same device so a pad visible to both streams exactly once.
- **Multiple satellites side by side**, each with its own remembered address,
  pairing key, certificate pin and per-slot controller bindings.
- **Guided setup wizard**: five pages across three stages, taking a first-run
  user from no controller to a bound one (input, destination, emulated type,
  feel, review).
- **Per-device tuning**: stick and trigger deadzone profiles, and button, stick
  and trigger remapping for raw joysticks that SDL has no mapping for.
- **Emulated type picker** rendered from the satellite's localised
  `GET /api/catalog`, ETag-cached, so a controller type this build has never
  heard of is still selectable from server-provided strings.
- **Display sleep inhibition** while a slot is streaming, released on the last
  unbind, so input latency does not spike when Windows decides the machine is
  idle.
- **Frameless Win32 window chrome** with Mica, snap hit-testing, and light, dark
  and system themes.
- **`dish-setup.exe`, a single-file installer.** A static-CRT Win32 stub with
  the whole install image appended as a standard ZIP and a 32-byte trailer at
  EOF, so `7z x dish-setup.exe` recovers everything without Dish tooling. The
  wizard is the app's own Qt Quick design system, running from `%TEMP%` against
  the runtime it is about to install. Per-user by default with no administrator
  prompt, all-users on request, both scopes recorded in a manifest that travels
  with the install. Upgrades stage and commit so the previous version stays
  launchable until the last moment, every mutation is journaled and reversed on
  failure, and the uninstaller hands its own removal to a small helper so the
  Add/Remove Programs entry outlives a cleanup that antivirus blocks. The full
  silent command line, the exit-code table and the payload format are in
  [`docs/PACKAGING.md`](docs/PACKAGING.md); a CI round trip installs, repairs,
  upgrades, applies an update and uninstalls on every pull request.
- **Auto-update.** An installed copy asks GitHub for `latest.json` 15 seconds
  after launch and every four hours, downloads the next `dish-setup.exe` in the
  background, verifies it against the manifest's SHA-256 three times (streaming,
  off disk after the download, and again at the next boot), and applies it at
  the next start or immediately from a Restart to update button. Downgrades are
  refused at both ends, a withdrawn release un-stages itself on the next check,
  a failing update is abandoned after two attempts, and the old version is
  relaunched if an apply fails, so the user is never left with no app. No
  service, no scheduled task, and nothing runs while Dish is closed. Two
  switches in Settings, Updates control it; the portable zip detects itself and
  only notifies. See [`SECURITY.md`](SECURITY.md) for the trust model.
- **Six UI languages**: English, Bosnian, German, Spanish, French and Brazilian
  Portuguese, covering the installer wizard as well as the app. English is a
  real catalogue rather than the untranslated fallback, so `%n` plural forms are
  correct in every language including Bosnian's three.
- **Crash diagnostics written locally.** A Win32 unhandled-exception filter
  writes `crash.dmp` and a symbolized `crash.log` to `%LOCALAPPDATA%\Dish\`.
  Nothing is uploaded. See [`PRIVACY.md`](PRIVACY.md) section 3.
- **In-app licenses screen** rendered from a shipped manifest, and
  [`THIRD_PARTY.md`](THIRD_PARTY.md) describing every dependency and the LGPL
  position on Qt.
- **Bluetooth radio presence and power probe**, so the copy shown when no adapter
  exists is accurate rather than a generic failure.
- **CI gates** on every pull request: `clang-format` pinned to 22.1.4, a Debug
  build, the full `ctest` suite, `qmllint`, a QML design-token literal scanner, a
  translation-catalogue freshness check, `clang-tidy`, and a Release build whose
  artifact is staged with `windeployqt` and whose installer is exercised by the
  silent install, upgrade, update-apply and uninstall round trip.
- [`PRIVACY.md`](PRIVACY.md), [`SECURITY.md`](SECURITY.md),
  [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md) and
  [`CONTRIBUTING.md`](CONTRIBUTING.md) for the public release.

### Fixed

- **Every in-app pointer at the Satellite download now names the same URL.**
  The Help FAQ told users to install Satellite from `tinkernorth.com/satellite`,
  a short form that was never stood up; it now names the
  `dish.tinkernorth.com/downloads/satellite` address the Welcome screen, the
  Connections page and the setup wizard already link. The Qt organisation
  domain both executables declare also moved from `tinkernorth.dev` to
  `tinkernorth.com` to match every other reference; QSettings on Windows keys
  the registry path off the organisation *name*, so nothing stored moves.
- **The app no longer exhausts its Window Manager object quota while a
  controller is attached.** SDL2's RawInput joystick backend leaks roughly
  200 USER objects per second on Windows 11 whenever any joystick is present;
  at the process's 10,000-object cap (under a minute in) Qt can no longer
  create timers or dispatcher windows, and everything that needs the event
  loop quietly stalls — surfaced as a bind stuck on "sending descriptor".
  The backend is now disabled (`SDL_HINT_JOYSTICK_RAWINPUT=0`): Xbox pads
  ride the XInput backend, whose semantics this client already assumes (the
  practical cost is the classic four-pad XInput ceiling), and everything
  else rides HIDAPI/DirectInput unchanged. The hint is normal-priority, so
  the environment variable still overrides it for diagnosis.
- **Edge-drag resize works on both frameless windows.** Qt's
  `FramelessWindowHint` creates a bare `WS_POPUP` without `WS_THICKFRAME`,
  and DefWindowProc runs the native sizing loop only for windows that carry
  that style — so the chrome filter answered every edge hit-test with a
  resize code and the drag then did nothing, on the main window and the
  installer alike. The filter now stamps `WS_THICKFRAME` at attach (visual
  no-op: `WM_NCCALCSIZE` still zeroes the frame). The installer window also
  drops its fixed-size clamp: 460×420 stays the design floor, the faces
  stretch above it, and it still offers no maximize.
- **Capabilities now follow the active path, so nothing is advertised where it
  cannot fire** (the dish-android #146 rule, path-resolved for Windows).
  `CAP_RUMBLE` is folded per slot from the SDL probe on the Standard path and
  is never advertised for a USB-direct claim (which has no output write path
  yet), so a satellite no longer offers a rumble channel that silently drops.
  In the other direction, a Direct claim's descriptor now advertises the
  motion and touchpad its decoder actually streams — the bind seams used to
  consult only the SDL device list, miss the synthetic slot, and register a
  Direct DualSense/DS4/Switch Pro with no `CAP_MOTION` and no touchpad
  render mode, so the satellite discarded every MOTION/TOUCHPAD packet the
  claim decoded. The wizard/Configure capability matrix tells the same truth:
  Standard carries everything the pad's driver exposes, Direct refuses rumble
  and lightbar at the Link layer, and the rumble chip reads the per-pad probe
  instead of a hardcoded "Present".

### Notes

- **Privacy policy change.** The update check is the first thing this client
  sends off your own network, so [`PRIVACY.md`](PRIVACY.md) gained a section 2.4
  describing exactly what the request carries (your IP as GitHub sees it and a
  `Dish/<version> (Windows; x64)` user agent, and nothing else), when it fires,
  and how to turn it off. Section 2.1 gained the seven registry values behind
  the two switches, the `%LOCALAPPDATA%\Dish\updates\` cache, and the
  installer's own footprint. The effective date moved to 2026-08-04.
- The *Share crash reports* setting exists and persists, but it is wired to a
  no-op backend. No crash report is transmitted anywhere. This is stated in full
  in [`PRIVACY.md`](PRIVACY.md) section 3, and it will be called out here before
  any real backend ships.
- Physical controllers only. There is no on-screen touch gamepad; that belongs to
  `dish-android`.
- The live session loop, the SDL input threading and the USB claim path cannot be
  exercised in CI, because CI has no socket, no satellite and no controller.
  Those paths are verified by hand. The
  [Known limitations](docs/ARCHITECTURE.md#not-yet-implemented) section of
  `docs/ARCHITECTURE.md` tracks what is landed against what is specified and
  tested but not yet wired.
- Release artifacts are not signed and carry no build provenance. The gaps are
  listed in [`SECURITY.md`](SECURITY.md). In practice this means SmartScreen
  warns the first time a freshly downloaded `dish-setup.exe` is run, and the
  SHA-256 chain from `latest.json` is the only integrity anchor the auto-update
  path has.

[Unreleased]: https://github.com/TinkerNorth/dish-windows/compare/2.9.0...main
[2.9.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.9.0
[2.8.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.8.0
[2.7.1]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.7.1
[2.7.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.7.0
[2.6.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.6.0
[2.5.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.5.0
[2.4.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.4.0
[2.3.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.3.0
[2.2.1]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.2.1
[2.2.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.2.0
[2.1.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.1.0
[2.0.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/2.0.0
[1.1.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/1.1.0
[1.0.0]: https://github.com/TinkerNorth/dish-windows/releases/tag/1.0.0
