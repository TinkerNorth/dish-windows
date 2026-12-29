# 3.25 for two things the warning-free build rests on: CMP0141, which hands the
# MSVC debug-information format to a target property instead of baking /Zi into
# the Debug flags (so a /Z7 target no longer overrides it, D9025), and the SYSTEM
# option of FetchContent_Declare, which keeps /W4 /WX off Catch2's headers.
cmake_minimum_required(VERSION 3.25)
project(Dish
    VERSION 2.9.0
    DESCRIPTION "Dish Windows client for the Satellite gamepad-over-LAN protocol"
    # C is enabled for the vendored ENet fork (Moonlight control stream), whose
    # backend is pure C; everything first-party is C++.
    LANGUAGES C CXX)

# C++20, in step with dish-linux (where it retires the pedantic warning on
# Qt's zero-argument streaming log macros).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DISH_BUILD_TESTS     "Build the Dish test suite"          ON)
option(DISH_ENABLE_WARNINGS "Treat compiler warnings as errors"  ON)
option(DISH_ENABLE_LTO      "Enable LTO/IPO for Release builds"  ON)
# Opt-in precompiled headers for dish_core: speeds up clean from-source MSVC
# builds where sccache cannot be used (e.g. LTO benchmark/release builds).
# Kept OFF by default because sccache does not cache MSVC /Yu compilations.
option(DISH_ENABLE_PCH      "Enable precompiled headers for dish_core" OFF)
# OFF so a contributor without qttools still gets a working build; CI and the
# release workflow turn it ON, where shipping an English-only binary silently
# is not acceptable.
option(DISH_REQUIRE_TRANSLATIONS
       "Fail configuration if the Qt Linguist tools are missing"  OFF)
# A measurement build, configured in its own build directory: every TrackedMutex counts its use per
# lock and thread role. The release preset never sets it, so the shipped binary has plain mutexes.
option(DISH_LOCK_STATS "Count tracked-lock use per lock and thread role" OFF)
option(DISH_BUILD_BENCH "Build the input-path latency bench (tools/bench)" OFF)

if(DISH_ENABLE_LTO AND (CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_CONFIGURATION_TYPES))
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ipo_supported OUTPUT _ipo_error)
    if(_ipo_supported)
        if(CMAKE_CONFIGURATION_TYPES)
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        else()
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
        endif()
    endif()
endif()

# dish_warnings carries the warning set, dish_strict adds /WX (-Werror). Both
# apply to every first-party target, tests included; third-party headers stay
# out of their reach as SYSTEM (external) includes, Catch2's via the SYSTEM
# option in tests/CMakeLists.txt.
add_library(dish_warnings INTERFACE)
add_library(dish_strict   INTERFACE)

if(MSVC)
    # /Zc:__cplusplus because MSVC otherwise reports __cplusplus as 199711L.
    # UNICODE/_UNICODE so the Win32 API resolves to the wide-char variants.
    target_compile_options(dish_warnings INTERFACE
        /W4 /permissive- /Zc:__cplusplus /Zc:preprocessor
        /utf-8)
    target_compile_definitions(dish_warnings INTERFACE
        UNICODE _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX)
    if(DISH_ENABLE_WARNINGS)
        target_compile_options(dish_strict INTERFACE /WX)
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(dish_warnings INTERFACE
        -Wall -Wextra -Wpedantic
        -Wshadow -Wnon-virtual-dtor -Wold-style-cast
        -Wcast-align -Wunused -Woverloaded-virtual
        -Wconversion -Wsign-conversion -Wnull-dereference
        -Wdouble-promotion -Wformat=2)
    if(DISH_ENABLE_WARNINGS)
        target_compile_options(dish_strict INTERFACE -Werror)
    endif()
endif()

# --- Dependencies ---
find_package(Threads REQUIRED)
# No TLS package is needed: Qt 6.2+ on Windows ships the Schannel backend, so
# the HTTPS clients get QSsl* with no OpenSSL DLLs to deploy. A Qt built with
# no TLS backend fails at runtime with "TLS initialization failed".
find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui GuiPrivate Network Svg Quick Qml QuickControls2 ShaderTools)
qt_standard_project_setup(REQUIRES 6.7)
# Optional: without qttools the .ts → .qm step is skipped and every tr() falls
# back to its English source string, which still builds a working app.
find_package(Qt6 6.2 QUIET OPTIONAL_COMPONENTS LinguistTools)

# vcpkg (see vcpkg.json). The `unofficial-` prefix is vcpkg's convention for a
# port with no upstream CMake config.
find_package(unofficial-sodium CONFIG REQUIRED)
find_package(SDL2 CONFIG REQUIRED)
# Controller audio (source/audio/OpusAudioCodec). Opus ships its own upstream
# CMake config, so no `unofficial-` prefix: the port installs lib/cmake/Opus
# exporting Opus::opus.
find_package(Opus CONFIG REQUIRED)
# OpenSSL backs the Moonlight (GameStream) path only: it needs AES-128-ECB,
# AES-128-GCM, RSA-2048 sign/verify and X.509 generation, none of which libsodium
# offers. The Satellite protocol-1 crypto (core/wire/SessionCrypto) stays on
# libsodium. See THIRD_PARTY.md.
find_package(OpenSSL REQUIRED)

# --- ENet (Moonlight control stream, MIT) ------------------------------------
# The Moonlight control channel runs over the cgutman ENet fork (IPv4+IPv6),
# vendored via FetchContent and pinned to a commit for reproducibility, the same
# way tests/ pins Catch2.
#
# We fetch the SOURCE only and compile it as our own `enet` static target rather
# than add_subdirectory'ing the fork's CMakeLists: that file declares
# cmake_minimum_required well below CMake's current floor, so its project() call
# fails to inherit this build's MSVC toolchain and the compiler check dies on
# kernel32.lib. Building the handful of .c files directly sidesteps all of that.
# See THIRD_PARTY.md.
include(FetchContent)
# SOURCE_SUBDIR points at a path with no CMakeLists.txt, so MakeAvailable
# POPULATES the source (reliably setting enet_SOURCE_DIR across re-configures)
# but never add_subdirectory's the fork's ancient CMakeLists.
FetchContent_Declare(
    enet
    GIT_REPOSITORY https://github.com/cgutman/enet.git
    GIT_TAG        44c85e16279553d9c052e572bcbfcd745fb74abf
    SOURCE_SUBDIR  _dish_no_such_subdir
    # Nine `command | flag` ORs of two different enum types, which current
    # MSVC reports as C5287 (level 1, so at any warning level), get the
    # explicit casts it asks for. Applied once, at fetch time; see
    # cmake/PatchEnet.cmake and THIRD_PARTY.md.
    PATCH_COMMAND  ${CMAKE_COMMAND}
                   -DENET_SOURCE_DIR=<SOURCE_DIR>
                   -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/enet-msvc-c5287.patch
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchEnet.cmake)
FetchContent_MakeAvailable(enet)

if(NOT enet_SOURCE_DIR OR NOT EXISTS "${enet_SOURCE_DIR}/callbacks.c")
    message(FATAL_ERROR "ENet source was not populated at '${enet_SOURCE_DIR}'")
endif()

# The platform backend: win32.c on Windows, unix.c elsewhere. The rest are
# portable.
set(_enet_sources
    ${enet_SOURCE_DIR}/callbacks.c
    ${enet_SOURCE_DIR}/compress.c
    ${enet_SOURCE_DIR}/host.c
    ${enet_SOURCE_DIR}/list.c
    ${enet_SOURCE_DIR}/packet.c
    ${enet_SOURCE_DIR}/peer.c
    ${enet_SOURCE_DIR}/protocol.c)
if(WIN32)
    list(APPEND _enet_sources ${enet_SOURCE_DIR}/win32.c)
else()
    list(APPEND _enet_sources ${enet_SOURCE_DIR}/unix.c)
endif()

add_library(enet STATIC ${_enet_sources})
# Pure-C target: keep Qt's autogen machinery off it.
set_target_properties(enet PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)
target_include_directories(enet SYSTEM PUBLIC ${enet_SOURCE_DIR}/include)
if(WIN32)
    target_link_libraries(enet PUBLIC ws2_32 winmm)
endif()

# --- Core library: everything except main.cpp and the UI, so tests can link it ---
set(DISH_CORE_SOURCES
    src/architecture/Observable.h
    src/architecture/Combiner.h
    src/architecture/Composer.h
    src/architecture/StateSource.h
    src/architecture/Controller.h
    src/architecture/Repository.h
    src/core/thread/TrackedMutex.h
    src/core/wire/SessionCrypto.h
    src/core/wire/SessionCrypto.cpp
    src/core/wire/HttpFraming.h
    src/core/wire/HttpFraming.cpp
    # Moonlight (GameStream) protocol core: control-stream codec, pairing
    # crypto, RTSP text and the session FSM. Pure logic; sockets live in
    # src/Network, persistence in src/repository.
    src/core/moonlight/MoonlightControl.h
    src/core/moonlight/MoonlightControl.cpp
    src/core/moonlight/MoonlightCrypto.h
    src/core/moonlight/MoonlightCrypto.cpp
    src/core/moonlight/MoonlightIdentity.h
    src/core/moonlight/MoonlightIdentity.cpp
    src/core/moonlight/MoonlightPairing.h
    src/core/moonlight/MoonlightPairing.cpp
    src/core/moonlight/MoonlightRtsp.h
    src/core/moonlight/MoonlightRtsp.cpp
    src/core/moonlight/HostVendor.h
    src/core/moonlight/MoonlightVideoStream.h
    src/core/moonlight/MoonlightVideoStream.cpp
    src/core/moonlight/MoonlightAudioStream.h
    src/core/moonlight/MoonlightAudioStream.cpp
    src/core/moonlight/MoonlightPadSlots.h
    src/core/moonlight/MoonlightSessionMachine.h
    # Protocol 6 screen & sound pure Qt-free media core.
    src/core/screen/AspectFit.h
    src/core/screen/PlayLayout.h
    src/core/screen/Secret.h
    src/core/screen/Gf256.h
    src/core/screen/Gf256.cpp
    src/core/screen/ScreenWire.h
    src/core/screen/ShardRebuild.h
    src/core/screen/ShardRebuild.cpp
    src/core/screen/ReplayWindow.h
    src/core/screen/MediaCrypto.h
    src/core/screen/MediaCrypto.cpp
    src/core/screen/ViewerIdentity.h
    src/core/screen/ViewerIdentity.cpp
    src/core/screen/StreamClock.h
    src/core/screen/WindowedMinimum.h
    src/core/screen/DecoderLoad.h
    src/core/screen/FrameStore.h
    src/core/screen/FrameStore.cpp
    src/core/screen/ViewerLink.h
    src/core/screen/LaneReceiver.h
    src/core/screen/LaneReceiver.cpp
    src/core/screen/PlaybackBuffer.h
    src/core/screen/AudioRenderFeeder.h
    src/core/screen/SoundDecoder.h
    src/core/screen/SoundDecoder.cpp
    src/core/screen/ScreenDecisions.h
    src/core/screen/ScreenDecisions.cpp
    src/core/screen/ScreenTelemetry.h
    src/core/screen/HdrColorMath.h
    src/core/screen/DxgiPresenterPolicy.h
    src/core/screen/SessionInputMode.h
    src/core/screen/StreamQuickSettings.h
    src/core/screen/StreamDiagnostics.h
    src/core/input/VirtualPadFilter.h
    src/core/library/FallbackArt.h
    src/core/library/GameLibraryFilter.h
    src/core/model/Protocol.h
    src/core/model/Protocol7Wire.h
    src/core/model/IdentityKey.h
    src/core/net/Tofu.h
    src/core/net/Tofu.cpp
    src/core/net/IpLiterals.h
    src/core/net/IpLiterals.cpp
    src/core/net/AutoProbe.h
    src/core/net/HostProtocolAdapter.h
    src/core/net/WakeOnLan.h
    src/core/net/WakeOnLan.cpp
    src/core/reducer/AudioVideoSettingsReducer.h
    src/core/reducer/GamepadOwnershipReducer.h
    src/core/reducer/HandheldMode.h
    src/core/reducer/HostDeduplication.h
    src/core/reducer/MultiStreamSessionReducer.h
    src/core/reducer/PlayOverlayStack.h
    # Auto-update: the release manifest grammar and the one version comparison
    # the updater is allowed to use.
    src/core/update/UpdateVersion.h
    src/core/update/UpdateVersion.cpp
    src/core/update/UpdateManifest.h
    src/core/update/UpdateManifest.cpp
    # The fleet's controller database (dish-website docs/controller-db.md): the records, the
    # index, the strings fallback and every decision over them in core; the Qt JSON reader, the
    # store and the network gateway at the source edge; the check's sequencing in composer.
    src/core/controllerdb/ControllerRecord.h
    src/core/controllerdb/Vocabulary.h
    src/core/controllerdb/ControllerCatalog.h
    src/core/controllerdb/ControllerCatalog.cpp
    src/core/controllerdb/DirectModel.h
    src/core/controllerdb/ExpectCheck.h
    src/core/controllerdb/IssueMatch.h
    src/core/controllerdb/DbFetch.h
    src/core/controllerdb/AttachedRecords.h
    # The third cut: a pad's model resolved once at attach and pinned (served rows drive Direct),
    # its descriptors parsed, and the capture's twenty reports at rest.
    src/core/controllerdb/PadModel.h
    src/core/controllerdb/PadModel.cpp
    src/core/diagnostics/UsbDescriptors.h
    src/core/diagnostics/UsbDescriptors.cpp
    src/core/diagnostics/ReportCapture.h
    src/core/diagnostics/ReportCapture.cpp
    src/core/input/BluetoothServices.h
    src/source/controllerdb/ControllerDbJson.h
    src/source/controllerdb/ControllerDbJson.cpp
    src/source/controllerdb/ControllerDbStore.h
    src/source/controllerdb/ControllerDbStore.cpp
    src/source/controllerdb/ControllerDbGateway.h
    src/source/controllerdb/ControllerDbGateway.cpp
    src/source/store/ControllerDbPreferenceStore.h
    src/composer/ControllerDbCoordinator.h
    src/composer/ControllerDbCoordinator.cpp
    # Diagnostics at every level and the bundle by email (docs/diagnostics-bundle.md): the
    # write verdict, the test outcomes, the mail decisions and the JSON writer in core, the
    # bundle builder in composer, the MAPI hand-off and the machine's identity at the system edge.
    src/core/diagnostics/WriteVerdict.h
    src/core/diagnostics/PadTestOutcomes.h
    src/core/diagnostics/MailHandoff.h
    src/core/diagnostics/HostIdentity.h
    src/core/diagnostics/Json.h
    src/core/diagnostics/Json.cpp
    src/source/store/PadTestOutcomeStore.h
    src/composer/DiagnosticsBundle.h
    src/composer/DiagnosticsBundle.cpp
    src/source/system/MachineIdentity.h
    src/source/system/MachineIdentity.cpp
    src/source/system/DiagnosticsHandoff.h
    src/source/system/DiagnosticsHandoff.cpp
    # The support report's second cut (docs/diagnostics-bundle.md, "Second cut"): the report's
    # category, the host-snapshot decisions, the wire and lane counters and the PC's power facts in
    # core, the snapshot collector in composer, the snapshot route's reader and the power-status
    # read at the source edge.
    src/core/diagnostics/ReportForm.h
    src/core/diagnostics/HostSnapshot.h
    src/core/diagnostics/WireCounters.h
    src/core/diagnostics/PadLanes.h
    src/core/diagnostics/DeviceFacts.h
    src/composer/HostSnapshotCollector.h
    src/composer/HostSnapshotCollector.cpp
    src/source/http/ConnectionSnapshotGateway.h
    src/source/http/ConnectionSnapshotGateway.cpp
    src/source/system/PowerStatus.h
    src/source/system/PowerStatus.cpp
    # The third cut: usbHost measured (SetupAPI's host controller interfaces, decided in core).
    src/core/diagnostics/UsbHost.h
    src/source/system/UsbHostProbe.h
    src/source/system/UsbHostProbe.cpp
    src/core/reducer/RestOutcome.h
    src/core/reducer/Backoff.h
    src/core/reducer/KeepAwake.h
    src/core/reducer/Reconcile.h
    src/core/reducer/CloseNotify.h
    src/core/reducer/PathChoice.h
    src/core/reducer/DirectClaimFailure.h
    src/core/reducer/UsbPollRate.h
    src/core/reducer/PollRateSampler.h
    src/core/reducer/UsbPathMachine.h
    src/core/reducer/UsbPathMachine.cpp
    src/core/reducer/DirectPadKey.h
    src/core/reducer/UsbTwinDedup.h
    src/core/reducer/SatelliteLinkState.h
    src/core/reducer/SlotOccupancy.h
    src/core/reducer/ConnectionRows.h
    src/core/reducer/LateSlotConverge.h
    src/core/reducer/ResendPacer.h
    src/core/reducer/BindingPresence.h
    src/core/reducer/SlotIdentity.h
    src/core/reducer/PickerVisibility.h
    src/core/reducer/RumbleRouting.h
    src/core/reducer/BatteryRouting.h
    src/core/reducer/TouchpadRouting.h
    src/core/reducer/InputRateTracker.h
    src/core/reducer/MotionIndicatorState.h
    src/core/reducer/LatencyWindow.h
    src/core/net/HostAddress.h
    src/core/net/DishDeepLink.h
    src/core/reducer/CardContextMenu.h
    src/core/reducer/ForegroundDiscovery.h
    # The Diagnostics page: the session's own account of itself, the flight
    # recorder's diff, and the input inspector's readout and stick tests.
    src/core/reducer/SessionDiagnostics.h
    src/core/reducer/DiagnosticsLog.h
    src/core/input/InputReadout.h
    src/core/input/StickHealth.h
    src/core/reducer/FeedbackBench.h
    src/core/reducer/BenchItems.h
    src/core/reducer/BenchSteps.h
    src/core/reducer/BenchSurfaces.h
    src/core/reducer/BenchRuns.h
    src/core/audio/BenchAudio.h
    src/core/reducer/CapabilitySolver.h
    src/core/reducer/CapabilitySolver.cpp
    src/core/reducer/HostAudioVerdict.h
    # Controller audio: the reorder window, the pure codec seam, the
    # pad-to-endpoint matcher and the engine rules in core; the libopus link,
    # the SDL device gateway and the engines at the source edge with the other
    # third-party-facing code.
    src/core/audio/AudioJitter.h
    src/core/audio/AudioCodec.h
    src/core/audio/PadAudioMatcher.h
    src/core/audio/AudioEnginePolicy.h
    src/core/audio/AudioRefusal.h
    src/source/audio/OpusAudioCodec.h
    src/source/audio/OpusAudioCodec.cpp
    src/source/audio/AudioDeviceGateway.h
    src/source/audio/SdlAudioGateway.h
    src/source/audio/SdlAudioGateway.cpp
    src/source/audio/MicCaptureEngine.h
    src/source/audio/MicCaptureEngine.cpp
    src/source/audio/SpeakerPlayoutEngine.h
    src/source/audio/SpeakerPlayoutEngine.cpp
    # Protocol 6 screen & sound native Windows adapters: Winsock2/qWave media
    # socket, native Windows Media Foundation video decoder (D3D11 zero-copy /
    # software fallback, mfplat.dll and d3d11.dll loaded from System32),
    # WASAPI IAudioClient3 low-latency audio output, Windows SMTC, and viewer.
    src/source/screen/DisplayProbe.h
    src/source/screen/DisplayProbe.cpp
    src/source/screen/ScreenMediaSocket.h
    src/source/screen/ScreenMediaSocket.cpp
    src/source/screen/ScreenVideoFrame.h
    src/source/screen/ScreenVideoPresenter.h
    src/source/screen/ScreenVideoDecoder.h
    src/source/screen/ScreenVideoDecoder.cpp
    src/source/screen/ScreenAudioOutput.h
    src/source/screen/ScreenAudioOutput.cpp
    src/source/screen/ScreenMediaControls.h
    src/source/screen/ScreenMediaControls.cpp
    src/source/screen/ScreenViewer.h
    src/source/screen/ScreenViewer.cpp
    src/source/screen/ScreenSessionCoordinator.h
    src/source/screen/ScreenSessionCoordinator.cpp
    src/core/reducer/ApplyBindingMachine.h
    src/core/reducer/UpdateMachine.h
    src/core/reducer/UpdateMachine.cpp
    src/core/input/GamepadButtonLayouts.h
    src/core/input/Deadzones.h
    src/core/input/PhysicalMotionSource.h
    src/core/input/PumpPacing.h
    src/core/input/DirtySet.h
    src/Input/TouchGate.h
    src/core/thread/GraceEpoch.h
    src/core/thread/MpscQueue.h
    src/core/thread/MpscRing.h
    src/core/thread/WorkerWake.h
    src/core/input/OutputMailbox.h
    src/core/input/OutputCadence.h
    src/core/thread/LatestValue.h
    src/core/thread/Seqlock.h
    src/core/thread/SpscRing.h
    # Byte layouts mirrored 1:1 from dish-android's usb_parsers.cpp /
    # usb_hid_descriptor.cpp; keep the two in step when either side gains a
    # model.
    src/core/input/UsbReportParsers.h
    src/core/input/UsbHidLayout.h
    src/core/reducer/CatalogPrewarm.h
    src/Util/AtomicCounter.h
    src/Util/Hex.h
    src/Util/Hex.cpp
    src/Util/Endian.h
    src/Util/HostBattery.h
    src/Util/HostBattery.cpp
    # In dish_core so test_translations exercises the real locale-fallback path
    # rather than a copy of it.
    src/Util/Localization.h
    src/Util/Localization.cpp
    src/Models/Models.h
    src/Models/Models.cpp
    src/Network/WinsockInit.h
    src/Network/WinsockInit.cpp
    src/Network/SatelliteClient.h
    src/Network/SatelliteClient.cpp
    src/Network/ClientReaper.h
    src/Network/ClientReaper.cpp
    src/Network/PairingOutcome.h
    src/Network/PairingOutcome.cpp
    src/Network/HTTPClient.h
    src/Network/HTTPClient.cpp
    src/Network/WifiConnection.h
    src/Network/WifiConnection.cpp
    src/Network/WifiConnectionManager.h
    src/Network/WifiConnectionManager.cpp
    src/Network/WifiManagerEffects.h
    src/Network/WifiManagerEffects.cpp
    src/Network/ConnectionHub.h
    src/Network/ConnectionHub.cpp
    src/Network/ConnectionStore.h
    src/Network/ConnectionStore.cpp
    # Moonlight (GameStream) IO layer: the HTTP/HTTPS control API, the plaintext
    # RTSP handshake, the ENet control channel and the session coordinator.
    src/Network/MoonlightHost.h
    src/Network/MoonlightHost.cpp
    src/Network/MoonlightHttpClient.h
    src/Network/MoonlightHttpClient.cpp
    src/Network/MoonlightRtspClient.h
    src/Network/MoonlightRtspClient.cpp
    src/Network/MoonlightControlChannel.h
    src/Network/MoonlightControlChannel.cpp
    src/Network/MoonlightMediaReceiver.h
    src/Network/MoonlightMediaReceiver.cpp
    src/Network/MoonlightSession.h
    src/Network/MoonlightSession.cpp
    src/Network/MoonlightManager.h
    src/Network/MoonlightManager.cpp
    src/source/connection/NvstreamDiscovery.h
    src/source/connection/NvstreamDiscovery.cpp
    src/source/connection/PunktfunkDiscovery.h
    src/source/connection/PunktfunkDiscovery.cpp
    src/source/net/WakeOnLanSender.h
    src/source/net/WakeOnLanSender.cpp
    src/source/library/AppArtworkCache.h
    src/source/library/AppArtworkCache.cpp
    src/source/store/StreamQuickSettingsStore.h
    src/repository/MoonlightHostRepository.h
    src/repository/MoonlightHostRepository.cpp
    src/source/connection/LANDiscovery.h
    src/source/connection/LANDiscovery.cpp
    src/source/connection/MdnsDiscovery.h
    src/source/connection/MdnsDiscovery.cpp
    src/source/connection/MdnsScan.cpp
    src/source/connection/DiscoveryGateway.h
    src/source/connection/DiscoveryGateway.cpp
    # The HTTP/1.1 transport both REST clients ride: one socket per call, on
    # the caller's thread, behind a seam a test answers through in-process.
    src/source/http/HttpExchange.h
    src/source/http/HttpExchange.cpp
    src/source/http/HttpTransport.h
    src/source/http/HttpTransport.cpp
    src/source/http/SatelliteTlsVerifier.h
    src/source/http/SatelliteTlsVerifier.cpp
    # An ETag cache over HTTPClient::getCatalog, not a durable Repository,
    # despite the name.
    src/source/http/SatelliteCatalogRepository.h
    src/source/http/SatelliteCatalogRepository.cpp
    src/source/store/ControllerTypeStore.h
    src/source/store/KeepAwakePreferenceStore.h
    src/source/store/ControllerTypeStore.cpp
    src/source/store/MotionEnabledStore.h
    src/source/store/MotionEnabledStore.cpp
    src/source/store/RumbleEnabledStore.h
    src/source/store/RumbleEnabledStore.cpp
    src/source/store/LightbarEnabledStore.h
    src/source/store/LightbarEnabledStore.cpp
    src/source/store/SlotSwitches.h
    src/source/store/SlotSwitches.cpp
    src/source/store/AudioEnabledStore.h
    src/source/store/AudioEnabledStore.cpp
    src/source/store/MicMuteStore.h
    src/source/store/MicMuteStore.cpp
    src/source/store/SatelliteMotionBackendStatusStore.h
    src/source/store/SatelliteMotionBackendStatusStore.cpp
    src/source/store/UsbPathPreferenceStore.h
    src/source/store/UsbPathPreferenceStore.cpp
    # Keyed under "joystick_remaps", deliberately disjoint from the
    # "usb_path_choices" key above.
    src/source/store/JoystickRemapStore.h
    src/source/store/JoystickRemapStore.cpp
    src/source/store/OnboardingPreferenceStore.h
    src/source/store/OnboardingPreferenceStore.cpp
    src/source/store/ThemePreferenceStore.h
    src/source/store/ThemePreferenceStore.cpp
    src/source/store/CrashReportingStore.h
    src/source/store/CrashReportingStore.cpp
    # Windows-shell-only prefs, so the default QSettings() hive
    # (HKCU\Software\TinkerNorth\Dish) rather than the cross-client one.
    src/source/store/UpdatePreferenceStore.h
    src/source/store/InstallDefaults.h
    src/source/store/InstallDefaults.cpp
    # XInput hides Xbox pads from raw HID, so this path serves DualSense/DS4/
    # 8BitDo and Xbox pads fall back to SDL/XInput.
    src/source/usb/UsbDeviceGateway.h
    src/source/usb/UsbDeviceNotification.h
    src/source/usb/UsbDeviceNotification.cpp
    src/source/usb/WinHidGateway.h
    src/source/usb/WinHidGateway.cpp
    # The pad's raw hardware through its hub (USBView's method): the topology and the request in
    # core, the device-tree walk and the hub's IOCTL at the source edge.
    src/core/input/WinUsbTopology.h
    src/source/usb/UsbHardwareReading.h
    src/source/usb/UsbHardwareReading.cpp
    src/source/usb/WinUsbHardware.h
    src/source/usb/WinUsbHardware.cpp
    src/source/usb/UsbGamepadManager.h
    src/source/usb/UsbGamepadManager.cpp
    src/source/usb/HidReportWriter.h
    src/source/usb/HidReportWriter.cpp
    src/source/usb/OutputWorker.h
    src/source/usb/OutputWorker.cpp
    src/source/notification/EventChannel.h
    src/source/notification/DishNotifications.h
    src/source/notification/DishNotifications.cpp
    src/source/input/ControllerActivitySource.h
    src/source/input/DesktopInputCapture.h
    src/source/input/DesktopInputCapture.cpp
    src/source/inputrate/SlotInputRates.h
    src/source/inputrate/InputRateStore.h
    src/source/inputrate/InputRateStore.cpp
    # Win32-only; returns {false,false} elsewhere, which renders the safe
    # "no adapter" copy rather than claiming Bluetooth is off.
    src/source/system/BluetoothRadioProbe.h
    src/source/system/BluetoothRadioProbe.cpp
    src/source/system/WakeInhibitor.h
    src/source/system/WakeInhibitor.cpp
    src/source/system/ThreadPriority.h
    src/source/system/ThreadPriority.cpp
    # Auto-update runtime: gateways, staging store, coordinator and the boot
    # handoff. In dish_core (not the exe) because main.cpp's boot gate runs
    # before the composition root and the tests link this library, not the exe.
    src/update/UpdatePorts.h
    src/update/HttpGateways.h
    src/update/HttpGateways.cpp
    src/update/FileStagingStore.h
    src/update/FileStagingStore.cpp
    src/update/UpdateCoordinator.h
    src/update/UpdateCoordinator.cpp
    src/update/UpdateHandoff.h
    src/update/UpdateHandoff.cpp
    src/repository/SettingsKeys.h
    src/repository/RememberedWifiEq.h
    src/repository/SatellitePinRepository.h
    src/repository/SatellitePinRepository.cpp
    src/repository/SatelliteSharedKeyRepository.h
    src/repository/SatelliteSharedKeyRepository.cpp
    # Secrets at rest: the cipher seam, its DPAPI implementation and the
    # stored shape the two secret-holding repositories share.
    src/repository/SecretValue.h
    src/source/system/SecretCipher.h
    src/source/system/DpapiSecretCipher.h
    src/source/system/DpapiSecretCipher.cpp
    src/repository/RememberedSatelliteRepository.h
    src/repository/RememberedSatelliteRepository.cpp
    src/repository/RememberedScreenGrantRepository.h
    src/repository/RememberedScreenGrantRepository.cpp
    src/repository/ConnectionStore.h
    src/repository/ConnectionStore.cpp
    src/repository/DeadzoneRepository.h
    src/repository/DeadzoneRepository.cpp
    src/repository/MotionPreferenceRepository.h
    src/repository/MotionPreferenceRepository.cpp
    src/repository/RumblePreferenceRepository.h
    src/repository/RumblePreferenceRepository.cpp
    src/repository/LightbarPreferenceRepository.h
    src/repository/LightbarPreferenceRepository.cpp
    src/repository/AudioPreferenceRepository.h
    src/repository/AudioPreferenceRepository.cpp
    src/composer/ConnectionsComposer.h
    src/composer/ConnectionsComposer.cpp
    src/composer/ConnectionCoordinator.h
    src/composer/ConnectionCoordinator.cpp
    src/composer/CatalogComposer.h
    src/composer/CatalogComposer.cpp
    src/composer/MotionCapabilityComposer.h
    src/composer/MotionCapabilityComposer.cpp
    src/composer/StreamingSlotCount.h
    src/source/store/DiagnosticsLogStore.h
    src/composer/DiagnosticsRecorder.h
    src/composer/DiagnosticsRecorder.cpp
    src/composer/WakeStateComposer.h
    src/composer/WakeStateController.h
    src/composer/WakeStateController.cpp
    src/composer/RumbleSwitchController.h
    src/composer/RumbleSwitchController.cpp
    src/composer/BenchActuators.h
    src/composer/FeedbackBenchCoordinator.h
    src/composer/FeedbackBenchCoordinator.cpp
    # Running in the background: the close policy, the tray item and the
    # suspend/resume edge (the port of dish-linux's tray and sleep handling).
    src/core/reducer/BackgroundMode.h
    src/core/reducer/SleepCycle.h
    src/core/reducer/LidSleep.h
    src/core/reducer/TrayPresentation.h
    src/core/reducer/TaskbarPresentation.h
    src/source/store/BackgroundPreferenceStore.h
    src/source/notification/DesktopNotifier.h
    src/source/system/SingleInstanceGuard.h
    src/source/system/SingleInstanceGuard.cpp
    src/source/system/SleepMonitor.h
    src/source/system/SleepMonitor.cpp
    src/source/system/StartupRegistration.h
    src/source/system/StartupRegistration.cpp
    src/source/system/TaskbarGateway.h
    src/source/system/Win32TaskbarGateway.h
    src/source/system/Win32TaskbarGateway.cpp
    src/source/tray/TrayIcon.h
    src/source/tray/NotifyIconShell.h
    src/source/tray/Win32TrayIcon.h
    src/source/tray/Win32TrayIcon.cpp
    src/source/tray/TrayBalloonNotifier.h
    src/source/tray/TrayBalloonNotifier.cpp
    src/composer/BackgroundCoordinator.h
    src/composer/BackgroundCoordinator.cpp
    src/composer/SleepCoordinator.h
    src/composer/SleepCoordinator.cpp
    src/composer/TaskbarController.h
    src/composer/TaskbarController.cpp
    src/composer/TrayComposer.h
    src/composer/TrayController.h
    src/composer/TrayController.cpp
    src/composer/AppLibraryCoordinator.h
    src/composer/AppLibraryCoordinator.cpp
    src/composer/AudioVideoSettingsController.h
    src/composer/AudioVideoSettingsController.cpp
    src/composer/InputOwnershipCoordinator.h
    src/composer/InputOwnershipCoordinator.cpp
    src/composer/MediaPipelineSupervisor.h
    src/composer/MediaPipelineSupervisor.cpp
    src/composer/MultiStreamController.h
    src/composer/MultiStreamController.cpp
    src/composer/PowerLifecycleBridge.h
    src/composer/PowerLifecycleBridge.cpp
    src/composer/ThemeController.h
    src/composer/ThemeController.cpp
    src/composer/CrashReportingBackend.h
    src/composer/CrashReportingBackend.cpp
    src/composer/CrashRearmHook.cpp
    src/composer/CrashReportingController.h
    src/composer/CrashReportingController.cpp
    # Theme and FontStacks are in dish_core, not the exe, so ThemeController,
    # ThemeBridge/TokensBridge and the tests can all reach them; the tests
    # cannot link the exe target.
    src/UI/AdaptiveLayout.h
    src/UI/DishTokens.h
    src/UI/Theme.h
    src/UI/Theme.cpp
    src/UI/FontStacks.h
    src/UI/FontStacks.cpp
    src/UI/SlotLiveStats.h
    src/UI/licenses/LicenseManifest.h
    src/UI/licenses/LicenseManifest.cpp
    src/Input/GamepadInputProcessor.h
    src/Input/GamepadInputProcessor.cpp
    src/Input/SdlMotionConvert.h
    src/Input/SdlMotionConvert.cpp
    src/Input/JoystickMapping.h
    src/Input/JoystickMapping.cpp
    src/Input/ControllerShadow.h
    src/Input/ControllerShadow.cpp
    src/Input/PumpWaiter.h
    src/Input/PumpWaiter.cpp
    src/Input/SDLGamepadBridge.h
    src/Input/SDLGamepadBridge.cpp
    src/Input/GamepadNavBridge.h
    src/Input/GamepadNavBridge.cpp
    src/FeatureSettings.h
    src/FeatureSettings.cpp
    src/LightbarRouting.h
    src/SlotRouter.h
    src/SlotRouter.cpp
    src/AppModel.h
    src/AppModel.cpp
    # The pure hit-test math only. The side-effecting Win32 chrome
    # (FramelessWindowChrome) is in the exe target below.
    src/qml/chrome/WindowHitTest.h
    # QObject/QAbstractListModel only, no Qml/Quick, so the tests link them
    # directly. Registration into QML happens in the exe's QmlEntryPoint.
    src/qml/RenderTokens.h
    src/qml/ModelListDiff.h
    src/qml/SlotListModel.h
    src/qml/SlotListModel.cpp
    src/qml/ConnectionListModel.h
    src/qml/ConnectionListModel.cpp
    src/qml/AppLibraryModel.h
    src/qml/AppLibraryModel.cpp
    src/qml/PlayUiController.h
    src/qml/PlayUiController.cpp
    src/qml/AppViewModel.h
    src/qml/AppViewModel.cpp
    # Split out of AppViewModel so the mapping is testable without AppModel.
    src/qml/AppSettingsMaps.h
    src/qml/AppSettingsMaps.cpp
    src/qml/DiagnosticsMaps.h
    src/qml/DiagnosticsMaps.cpp)

# Crash reporting (Sentry). Two gates, and only one of them is load-bearing.
#
# The DSN is the real one. It is empty here and only .github/workflows/
# release.yml fills it in, from the SENTRY_DSN repository secret. Secrets are
# not exposed to forks, so a local build, a PR build and a build from a fork all
# carry no DSN and cannot transmit, whatever the Settings switch says. The other
# gate is that switch itself (source/store/CrashReportingStore.h), which is
# opt-out to match dish-android.
#
# Unlike satellite there is no separate release-version flag to key an
# environment off: the `release` preset is shared by windows-ci.yml, codeql.yml
# and release.yml alike. So the environment is DERIVED from the DSN in
# CrashReportingBackend.cpp ("production" when one is compiled in, else
# "development"). One mechanism, so the label cannot drift from the thing that
# actually decides whether anything is sent.
#
# The `+dev` suffix keeps a developer build that sets $SENTRY_DSN by hand from
# filing itself against a real release and mixing unsymbolicated frames in.
set(DISH_SENTRY_DSN "" CACHE STRING
    "Sentry DSN. Empty (the default) disables crash uploading at compile time.")
if(DISH_SENTRY_DSN STREQUAL "")
    set(DISH_SENTRY_RELEASE "dish-windows@${PROJECT_VERSION}+dev")
else()
    set(DISH_SENTRY_RELEASE "dish-windows@${PROJECT_VERSION}")
endif()

# Optional dependency: absent means CrashReportingBackend.cpp compiles to inert
# stubs and everything else still builds, so a source checkout needs no extra
# package. The local crash.dmp / crash.log writer is unaffected either way.
find_package(sentry CONFIG QUIET)
if(sentry_FOUND)
    message(STATUS "dish: Sentry SDK found; crash uploading compiled in (${DISH_SENTRY_RELEASE})")
    # The vcpkg port builds sentry-native with SENTRY_BACKEND=crashpad, whose
    # handler is a SEPARATE PROCESS. vcpkg's applocal step copies sentry.dll
    # beside the freshly linked exe but not this, because it is a tool rather
    # than a link dependency. Without it Dish starts perfectly and silently
    # captures nothing, which is the worst failure this feature could have, so
    # it is located here and staged next to the exe like any other runtime part.
    find_program(DISH_CRASHPAD_HANDLER
        NAMES crashpad_handler
        HINTS "${sentry_DIR}/../../tools/sentry-native"
        NO_DEFAULT_PATH)
    if(NOT DISH_CRASHPAD_HANDLER)
        message(FATAL_ERROR
            "sentry-native was found but crashpad_handler was not, so crashes "
            "would never be captured. Expected it under the Sentry package's "
            "tools/sentry-native. Configure with -DDISH_SENTRY_DSN=\"\" and no "
            "Sentry package to build without crash uploading instead.")
    endif()
    message(STATUS "dish: crashpad handler at ${DISH_CRASHPAD_HANDLER}")
else()
    message(STATUS "dish: Sentry SDK not found; crash uploading stubbed out")
endif()

add_library(dish_core STATIC ${DISH_CORE_SOURCES})
target_include_directories(dish_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# The cgutman ENet CMake adds its include dir only to its own target, so
# consumers name it explicitly. SYSTEM keeps /W4 /WX off its C headers.
target_include_directories(dish_core SYSTEM PUBLIC ${enet_SOURCE_DIR}/include)
# From the project VERSION so the About screen can't drift from dish.rc.
target_compile_definitions(dish_core PUBLIC DISH_VERSION="${PROJECT_VERSION}")
# PUBLIC: TrackedMutex changes layout with it, so every consumer must agree.
if(DISH_LOCK_STATS)
    target_compile_definitions(dish_core PUBLIC DISH_LOCK_STATS)
    message(STATUS "dish: lock statistics ON (a measurement build, never a release)")
endif()
# Crash-reporting identity. PRIVATE: only the backend needs these, and a
# PUBLIC define would leak the DSN into every consumer's command line.
target_compile_definitions(dish_core PRIVATE
    DISH_SENTRY_DSN="${DISH_SENTRY_DSN}"
    DISH_SENTRY_RELEASE="${DISH_SENTRY_RELEASE}")
if(sentry_FOUND)
    target_compile_definitions(dish_core PRIVATE DISH_HAS_SENTRY=1)
    target_link_libraries(dish_core PRIVATE sentry::sentry)
endif()
target_link_libraries(dish_core
    PUBLIC
        Qt6::Core Qt6::Network
        # For the theme palette (QColor + QStyleHints) and the role models.
        Qt6::Gui
        unofficial-sodium::sodium
        # Controller audio (see the find_package comment above).
        Opus::opus
        # Direct3D 11 / DXGI zero-copy video presentation, WASAPI audio, and WinRT SMTC.
        # Media Foundation (mfplat.dll) and d3d11.dll are loaded dynamically from System32
        # inside ScreenVideoDecoder so Windows N launches cleanly without Media Feature Pack.
        mmdevapi
        ksuser
        runtimeobject
        # Moonlight path only; see the find_package comment above. Just libcrypto:
        # the Moonlight crypto uses EVP / RSA / X.509 (all in libcrypto), and TLS
        # rides Qt's Schannel backend, so libssl is never linked or shipped.
        OpenSSL::Crypto
        # The vendored cgutman ENet fork (Moonlight control stream). Its CMake
        # exports no INTERFACE include dir, so it is added explicitly below.
        enet
        $<TARGET_NAME_IF_EXISTS:SDL2::SDL2> $<TARGET_NAME_IF_EXISTS:SDL2::SDL2-static>
        Threads::Threads
        ws2_32
        # ENet's Win32 backend uses timeGetTime; ThreadPriority, timeBeginPeriod.
        winmm
        # ThreadPriority: the MMCSS Games task (AvSetMmThreadCharacteristicsW).
        avrt
        # Raw-HID claim path: SetupAPI enumeration, the HID class API, and the
        # device tree that names the USB device a HID collection belongs to.
        setupapi
        hid
        cfgmgr32
        # BluetoothRadioProbe. Its header also carries a #pragma comment(lib)
        # under MSVC; naming it here keeps the link set owned by one file.
        bthprops
        # DpapiSecretCipher: CryptProtectData / CryptUnprotectData.
        crypt32
        # The notification-area item (Shell_NotifyIcon), Jump Lists, taskbar
        # overlays (ITaskbarList3 / ICustomDestinationList), and startup Run key.
        shell32
        user32
        # DiagnosticsHandoff + Win32TaskbarGateway: COM + PropertyStore/PKEY_Title.
        ole32
        propsys
        advapi32
    PRIVATE
        dish_warnings
        dish_strict)

if(DISH_ENABLE_PCH)
    # Standard C++ headers only: never include Qt headers in dish_core's PCH
    # because Qt defines `slots`/`signals`/`emit` macros by default, which
    # breaks pure-C++ files under src/core/ (e.g. PadModel.cpp's `slots` var).
    target_precompile_headers(dish_core PRIVATE
        <algorithm>
        <array>
        <atomic>
        <chrono>
        <cstddef>
        <cstdint>
        <cstring>
        <functional>
        <map>
        <memory>
        <mutex>
        <optional>
        <string>
        <string_view>
        <utility>
        <vector>)
endif()

# AppViewModel and the two role models live here, but their QML identities are
# declared from the Dish target (src/qml/chrome/ForeignTypes.h). qmltyperegistrar
# can only expand a QML_FOREIGN declaration when it can read the foreign class's
# meta-object, which reaches it as a --foreign-types argument: this call writes
# dish_core's metatypes .json and puts it on Dish's SOURCES through the
# INTERFACE_SOURCES genex that qt_add_qml_module's QT_CONSUMES_METATYPES enables.
# Without it the App singleton lands in the qmltypes with no properties at all.
qt_extract_metatypes(dish_core)

# --- UI executable ---
set(DISH_UI_SOURCES
    src/UI/CrashHandler.h
    src/UI/CrashHandler.cpp
    src/UI/common/ExternalLink.h
    src/UI/common/ExternalLink.cpp
    src/main.cpp
    # Embeds the app icon + version metadata so Explorer/taskbar show them.
    packaging/dish.rc
    # dish.ico + the brand SVG glyphs, compiled by AUTORCC.
    packaging/dish.qrc)

add_executable(Dish WIN32 ${DISH_UI_SOURCES})

# Beside the exe: where sentry-native is pointed at it, and where
# DishSetupImage and stage-bundle.ps1 pick it up. No TARGET guard, because
# this must run whenever the SDK is compiled in -- a guard here would fail
# silently and ship a bundle that starts fine and captures nothing.
if(sentry_FOUND)
    add_custom_command(TARGET Dish POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${DISH_CRASHPAD_HANDLER}" "$<TARGET_FILE_DIR:Dish>"
        COMMENT "Staging crashpad_handler beside dish.exe")
endif()
set_target_properties(Dish PROPERTIES OUTPUT_NAME dish)
target_link_libraries(Dish PRIVATE dish_core Qt6::Gui Qt6::Svg dish_warnings dish_strict)
# MSVC Release size & codegen optimizations: unconditional (independent of
# Sentry) so every shipped or local Release binary strips unreferenced COMDATs
# and folds identical functions/data across LTCG.
if(MSVC)
    target_compile_options(dish_core PRIVATE
        $<$<CONFIG:Release>:/Gw>
        $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Zc:inline>)
    target_compile_options(Dish PRIVATE
        $<$<CONFIG:Release>:/Gw>
        $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Zc:inline>)
    target_link_options(Dish PRIVATE
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>)
endif()
# Debug information for the symbol upload in release.yml. Embedded (/Z7) keeps
# it in the objects, /DEBUG:FULL writes dish.pdb beside dish.exe, and neither
# the install image nor the portable bundle picks a .pdb up, so nothing shipped
# carries it. The format goes through the CMP0141 target property rather than a
# raw /Z7, so the Debug configuration's own /Zi is replaced instead of overridden
# on the command line (cl reports that as D9025 on every translation unit).
if(sentry_FOUND AND MSVC)
    # CMake fills CMAKE_<LANG>_FLAGS_<CONFIG> once, when a tree is first
    # configured, and a tree configured before 3.25 became the floor keeps the
    # /Zi the older default put there. The property would then add /Z7 on top of
    # it, which is D9025 back on every unit of these two targets, so such a tree
    # is refused with the one-time remedy instead of built with the warning.
    foreach(_dish_config IN LISTS CMAKE_CONFIGURATION_TYPES CMAKE_BUILD_TYPE)
        string(TOUPPER "${_dish_config}" _dish_config)
        foreach(_dish_lang C CXX)
            set(_dish_flags_var CMAKE_${_dish_lang}_FLAGS_${_dish_config})
            if("${${_dish_flags_var}}" MATCHES "[-/]Z[iI]( |$)")
                message(FATAL_ERROR
                    "${_dish_flags_var} is \"${${_dish_flags_var}}\": its /Zi would be "
                    "overridden by the /Z7 dish_core and Dish carry as a target property "
                    "(D9025 on every translation unit). This build tree was configured before "
                    "CMake 3.25 became the floor; delete ${CMAKE_BINARY_DIR}/CMakeCache.txt "
                    "and configure again.")
            endif()
        endforeach()
    endforeach()
    set_target_properties(dish_core Dish PROPERTIES MSVC_DEBUG_INFORMATION_FORMAT Embedded)
    target_link_options(Dish PRIVATE /DEBUG:FULL)
endif()
# CrashHandler.cpp: dbghelp writes the minidump and symbolizes the stack;
# shell32 + ole32 resolve %LOCALAPPDATA%. The latter two are already in Qt's
# link set, but named here so the crash path never relies on transitive linkage.
target_link_libraries(Dish PRIVATE dbghelp shell32 ole32)

# --- Qt Quick UI: the frameless Win32 chrome and the Dish.Chrome QML module ---
target_sources(Dish PRIVATE
    src/qml/QmlEntryPoint.h
    src/qml/QmlEntryPoint.cpp
    src/qml/AppArtworkImageProvider.h
    src/qml/AppArtworkImageProvider.cpp
    src/qml/ScreenVideoItem.h
    src/qml/ScreenVideoItem.cpp
    src/qml/DirectDxgiPresenter.h
    src/qml/DirectDxgiPresenter.cpp
    src/qml/chrome/FramelessWindowChrome.h
    src/qml/chrome/FramelessWindowChrome.cpp
    src/qml/chrome/ChromeBridge.h
    src/qml/chrome/ChromeBridge.cpp
    src/qml/chrome/ThemeBridge.h
    src/qml/chrome/ThemeBridge.cpp
    src/qml/chrome/TokensBridge.h
    src/qml/chrome/TokensBridge.cpp
    # QML_FOREIGN declarations for dish_core's view-model types; see the header.
    src/qml/chrome/ForeignTypes.h)

# --- Dish.Kit.Face: 3-file Windows FluentWinUI3 face adapter (D-26, D-76) ---
set_source_files_properties(src/qml/kit/face/ButtonFace.qml PROPERTIES QT_RESOURCE_ALIAS ButtonFace.qml)
set_source_files_properties(src/qml/kit/face/ControlFace.qml PROPERTIES QT_RESOURCE_ALIAS ControlFace.qml)
set_source_files_properties(src/qml/kit/face/FocusFace.qml PROPERTIES QT_RESOURCE_ALIAS FocusFace.qml)
qt_add_library(dish_kit_face STATIC)
qt_add_qml_module(dish_kit_face
    URI Dish.Kit.Face
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/qml/Dish/Kit/Face"
    CLASS_NAME DishKitFacePlugin
    DEPENDENCIES QtQuick QtQuick.Controls.FluentWinUI3
    QML_FILES
        src/qml/kit/face/ButtonFace.qml
        src/qml/kit/face/ControlFace.qml
        src/qml/kit/face/FocusFace.qml)
target_link_libraries(dish_kit_face PRIVATE Qt6::Quick Qt6::Qml Qt6::QuickControls2)
if(MSVC)
    get_target_property(_dish_face_qmlcache_sources dish_kit_face SOURCES)
    list(FILTER _dish_face_qmlcache_sources INCLUDE REGEX "/\\.rcc/qmlcache/")
    if(_dish_face_qmlcache_sources)
        set_source_files_properties(${_dish_face_qmlcache_sources} PROPERTIES COMPILE_OPTIONS /wd4702)
    endif()
endif()

# DISH_KIT_QML_FILES: the canonical design-kit file list, kept in its own
# file so the kit reads as a unit rather than as lines lost in this one.
include(src/qml/kit/KitFiles.cmake)

qt_add_qml_module(Dish
    URI Dish.Chrome
    VERSION 1.0
    # So qmllint/qmlcachegen load QtQuick's type database when analysing this
    # module; without it the singletons' QColor properties don't resolve.
    DEPENDENCIES QtQuick Dish.Kit.Face
    QML_FILES
        src/qml/Main.qml
        src/qml/WindowTitleBar.qml
        src/qml/AppShell.qml
        src/qml/CastingLiveCard.qml
        src/qml/MultiStreamJoinDialog.qml
        src/qml/MultiStreamRosterDrawer.qml
        src/qml/PlayDestinationSheet.qml
        src/qml/PlayAudioStreamDrawer.qml
        src/qml/PlayCommandOverlay.qml
        src/qml/PlayQuickSettingsDrawer.qml
        src/qml/PlayStatusBanner.qml
        src/qml/PlayTelemetryHud.qml
        src/qml/PlayVirtualKeyboard.qml
        src/qml/PlaySurfaceHost.qml
        src/qml/ScreenPlaySurface.qml
        src/qml/ScreenPlayWindow.qml
        src/qml/UpdatePill.qml
        src/qml/UpdatePopover.qml
        ${DISH_KIT_QML_FILES}
        src/qml/shared/BindingDraft.qml
        src/qml/shared/StreamSettingsEditor.qml
        src/qml/shared/LinkVocabulary.qml
        src/qml/shared/ControllerDbVocabulary.qml
        src/qml/shared/MoonlightVocabulary.qml
        src/qml/pages/HomePage.qml
        src/qml/pages/ControllerGrid.qml
        src/qml/pages/SavedConnectionGrid.qml
        src/qml/pages/ControllersPage.qml
        src/qml/pages/ConnectionsPage.qml
        src/qml/pages/SettingsPage.qml
        # Detail pages pushed via Qt.resolvedUrl, so they must be listed in the
        # module or the resolved URL maps to no registered component.
        src/qml/pages/PcDetailPage.qml
        src/qml/pages/AppLibraryPage.qml
        src/qml/pages/ControllerPage.qml
        src/qml/pages/EditBindingPage.qml
        src/qml/pages/DeadzoneSettingsPage.qml
        src/qml/pages/DonatePage.qml
        src/qml/pages/LicensesPage.qml
        src/qml/pages/ControlsRemapPage.qml
        src/qml/pages/DiagnosticsPage.qml
        src/qml/pages/InputInspectorPage.qml
        src/qml/pages/ReportProblemPage.qml
        src/qml/pages/PairingDialog.qml
        src/qml/pages/CustomConnectionDialog.qml
        src/qml/pages/MoonlightPairDialog.qml
        src/qml/onboarding/OnboardingFlow.qml
        src/qml/onboarding/WelcomeScreen.qml
        src/qml/onboarding/HelpScreen.qml
        src/qml/wizard/SetupWizardPage.qml
        src/qml/wizard/WizardInputPage.qml
        src/qml/wizard/WizardDestinationPage.qml
        src/qml/wizard/WizardTypePage.qml
        src/qml/wizard/WizardSessionPage.qml
        src/qml/wizard/WizardFeelPage.qml
        src/qml/wizard/WizardReviewPage.qml)

# Precompiled BT.709 limited-range NV12/P010 shaders for ScreenVideoItem.
qt_add_shaders(Dish "dish_screen_shaders"
    PREFIX "/shaders"
    BASE "src/qml/shaders"
    FILES
        src/qml/shaders/screen_nv12.vert
        src/qml/shaders/screen_nv12.frag)

# qmltyperegistrar's generated .cpp #includes the bridge headers by BASENAME,
# so their directories have to be on the include path for it to compile.
target_include_directories(Dish PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/qml/chrome)

# The AOT-compiled QML (qmlcachegen's *_qml.cpp, attached to Dish by
# qt_add_qml_module above) instantiates Qt's own QJSEngine / QVariant templates,
# whose `if constexpr` early returns leave code MSVC's optimizer reports as
# unreachable (C4702) inside qjsengine.h, qvariant.h and qmetatype.h. That is a
# back-end warning, which -external:W0 does not reach (documented under
# /external, "Limitations"), so /wd47XX is the compiler's own remedy for it.
# Scoped to the generated units only: every first-party unit in this target
# keeps C4702 live.
if(MSVC)
    get_target_property(_dish_qmlcache_sources Dish SOURCES)
    list(FILTER _dish_qmlcache_sources INCLUDE REGEX "/\\.rcc/qmlcache/")
    if(_dish_qmlcache_sources)
        set_source_files_properties(${_dish_qmlcache_sources} PROPERTIES COMPILE_OPTIONS /wd4702)
    endif()
endif()

target_link_libraries(Dish PRIVATE
    dish_kit_face dish_kit_faceplugin
    Qt6::GuiPrivate Qt6::Quick Qt6::Qml Qt6::QuickControls2
    # Zero-copy D3D11 shared-handle QRhi video presentation.
    d3d11 dxgi
    # Mica/dark mode + the shadow and resize frame.
    dwmapi)

# --- Install image: the payload dish-setup.exe carries -----------------------
# The installer itself is Inno Setup (installer.iss at the repo root); CMake's
# whole contribution is this staging target. installer.iss ships
# ${CMAKE_BINARY_DIR}/setup-image verbatim, and cmake/DishSetupImage.cmake is
# the ONE place that decides what an installed Dish consists of (dish.exe, the
# windeployqt output, the vcpkg DLLs dish.exe imports, named one by one, the
# five app-local CRT DLLs, the Dish.Chrome module entry, licenses/, and never
# libssl). Outside ALL because it re-runs windeployqt over ~100 MB, which is a
# release chore, not a build chore.
get_target_property(_dish_image_qmake Qt6::qmake IMPORTED_LOCATION)
get_filename_component(_dish_image_qt_bin "${_dish_image_qmake}" DIRECTORY)
add_custom_target(dish_setup_image
    COMMAND ${CMAKE_COMMAND}
        -DIMAGE_DIR=${CMAKE_BINARY_DIR}/setup-image
        -DDISH_EXE=$<TARGET_FILE:Dish>
        -DQMLDIR_FILE=${CMAKE_BINARY_DIR}/Dish/Chrome/qmldir
        -DFACE_QMLDIR_FILE=${CMAKE_BINARY_DIR}/qml/Dish/Kit/Face/qmldir
        -DQT_BIN_DIR=${_dish_image_qt_bin}
        -DSRC_DIR=${CMAKE_SOURCE_DIR}
        -DDEPLOY_CONFIG=$<CONFIG>
        -P ${CMAKE_SOURCE_DIR}/cmake/DishSetupImage.cmake
    DEPENDS Dish
    COMMENT "Staging the install image into ${CMAKE_BINARY_DIR}/setup-image"
    VERBATIM)

# --- i18n: .ts -> .qm at build time, embedded at :/i18n/ ---
# English is a catalogue like any other, not the untranslated fallback: a %n
# message has one source string but needs one form per plural category, so
# without dish_en.qm "1 slots free" ships. Non-plural English messages are left
# untranslated on purpose and lrelease drops them, so dish_en.qm ends up holding
# only the forms the source string cannot express.
#
# TARGETS names the binary that embeds the compiled .qm; SOURCE_TARGETS names
# everything lupdate scans. Passing SOURCE_TARGETS makes qt_add_translations
# run IMMEDIATELY instead of deferring to the end of this scope, so it has to
# stay below the targets it names.
#
# dish_core is in SOURCE_TARGETS even though it embeds no catalogue of its own:
# five of its translation units call tr() (AppModel, FeatureSettings,
# WifiConnectionManager, AppViewModel, ThemePreferenceStore). Omitting it makes
# this target scan disagree with the DIRECTORY scan in
# scripts/check-translations.ps1 by 26 strings, so `update_translations` would
# delete exactly what the CI gate then demands back.
if(Qt6LinguistTools_FOUND)
    set(_dish_ts_files
        translations/dish_en.ts
        translations/dish_bs.ts
        translations/dish_de.ts
        translations/dish_es.ts
        translations/dish_fr.ts
        translations/dish_pt_BR.ts)
    if(Qt6_VERSION VERSION_LESS 6.9)
        # Below 6.9, lupdate loses a class's namespace after an enum with a base
        # type that a struct follows and re-files that class's tr() strings
        # under a bare context the app never looks up, while the check still
        # reads "in sync". This Qt therefore only compiles the catalogues;
        # update_translations refuses with the reason, and
        # scripts/check-translations.ps1 with a 6.9+ -LinguistBin is the way
        # to refresh them.
        qt_add_lrelease(TS_FILES ${_dish_ts_files} QM_FILES_OUTPUT_VARIABLE _dish_qm_files)
        qt_add_resources(Dish "Dish_translations"
            PREFIX "/i18n"
            BASE "${CMAKE_CURRENT_BINARY_DIR}"
            FILES ${_dish_qm_files})
        add_custom_target(update_translations
            COMMAND ${CMAKE_COMMAND} -E echo
                "update_translations needs lupdate 6.9 or newer and this build Qt is ${Qt6_VERSION}: run scripts/check-translations.ps1 -LinguistBin <Qt 6.9+ bin> instead"
            COMMAND ${CMAKE_COMMAND} -E false
            VERBATIM)
    else()
        qt_add_translations(
            TARGETS Dish
            SOURCE_TARGETS Dish dish_core
            TS_FILES ${_dish_ts_files}
            RESOURCE_PREFIX "/i18n"
            # Must stay identical to $lupdateArgs in scripts/check-translations.ps1,
            # or the staleness gate fails on formatting instead of content.
            # -locations none: the catalogues are tracked and the gate fails a stale
            # PR, so the files must change only when a STRING changes. With line
            # numbers in them, one inserted blank line rewrites hundreds of
            # <location> tags and the gate cries wolf.
            # -no-obsolete: drop messages whose source is gone rather than hoard.
            LUPDATE_OPTIONS -locations none -no-obsolete)
    endif()
else()
    if(DISH_REQUIRE_TRANSLATIONS)
        message(FATAL_ERROR
            "Qt6LinguistTools not found and DISH_REQUIRE_TRANSLATIONS is ON. "
            "Install the Qt Linguist tools (qttools) — a build without them "
            "ships English-only with no other signal that anything is missing.")
    endif()
    message(WARNING "Qt6LinguistTools not found — building WITHOUT translation "
                    "catalogues. The app will be English-only, and %n plural "
                    "forms will fall back to their source spelling.")
endif()

# The WIN32 (windowed subsystem) target still defines a plain main(): Qt6
# autolinks its WinMain shim, so no explicit Qt6::EntryPoint link is needed.

# Qt isn't vcpkg-managed, so its DLLs and the platforms/qwindows.dll plugin
# live under <qt>/bin rather than next to dish.exe. windeployqt copies them
# into the output dir so the exe runs from a fresh shell or a double-click.
if(WIN32)
    get_target_property(_qt_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qt_bin_dir "${_qt_qmake}" DIRECTORY)
    find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "${_qt_bin_dir}")
    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET Dish POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                    --no-translations
                    --no-system-d3d-compiler
                    --no-opengl-sw
                    --no-compiler-runtime
                    # Walks our sources so only the QML modules the app really
                    # imports get shipped.
                    --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/src/qml"
                    "$<IF:$<CONFIG:Debug>,--debug,--release>"
                    "$<TARGET_FILE:Dish>"
            COMMENT "Deploying Qt runtime next to $<TARGET_FILE_NAME:Dish>"
            VERBATIM)
    else()
        message(WARNING "windeployqt not found under ${_qt_bin_dir}; dish.exe will need Qt's bin/ on PATH at runtime.")
    endif()
endif()

install(TARGETS Dish RUNTIME DESTINATION bin)

if(DISH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)

    # test_translations.cpp asserts against the COMPILED .qm, so it must build
    # after them or it silently checks whatever an earlier build left on disk.
    # This cannot move into tests/CMakeLists.txt: qt_add_translations creates
    # `release_translations` only when THIS scope is finalized, which is after
    # add_subdirectory(tests) has run, so an if(TARGET) guard over there is
    # always false and the dependency vanishes. The DEFER is what makes it work.
    if(Qt6LinguistTools_FOUND)
        cmake_language(DEFER CALL add_dependencies DishTests release_translations)
    endif()
endif()

if(DISH_BUILD_BENCH)
    add_subdirectory(tools/bench)
endif()
