# FetchContent fallback so contributors don't need a system Catch2 package.
# The tag is pinned: an unpinned FetchContent makes the test suite's result
# depend on whatever upstream tagged today.
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
    include(FetchContent)
    # SYSTEM so Catch2's headers reach the tests as external includes, the way
    # an installed package's would: /W4 /WX below then apply to the tests' own
    # code and never to a third-party header.
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.16.1
        SYSTEM)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
endif()

include(Catch)

set(DISH_TEST_SOURCES
    test_home_cards.cpp
    # Routes debug-CRT assertions to stderr+abort. Without it a failed assert
    # pops a modal dialog and hangs ctest on a headless runner.
    CrtAssertToStderr.cpp
    test_kernel.cpp
    test_async_state.cpp
    test_tracked_mutex.cpp
    test_bench_support.cpp
    test_session_crypto.cpp
    test_http_framing.cpp
    test_image_completeness.cpp
    test_host_lookup.cpp
    test_lan_socket.cpp
    test_wake_on_lan_sender.cpp
    test_wake_session_machine.cpp
    # Moonlight (GameStream) path.
    test_moonlight_control.cpp
    test_moonlight_touch_differ.cpp
    test_moonlight_telemetry.cpp
    test_moonlight_trigger_rumble.cpp
    test_moonlight_crypto.cpp
    test_moonlight_pairing.cpp
    test_moonlight_rtsp.cpp
    test_moonlight_rtsp_client.cpp
    test_controllers_moonlight_reattach.cpp
    test_moonlight_session.cpp
    test_moonlight_session_machine.cpp
    test_moonlight_session_ui.cpp
    test_moonlight_host_repository.cpp
    test_moonlight_binding_reattach.cpp
    test_moonlight_http_xml.cpp
    test_moonlight_http_wire.cpp
    test_moonlight_manager_rows.cpp
    test_moonlight_manager_flow.cpp
    test_legacy_catalog.cpp
    test_moonlight_behaviour.cpp
    test_moonlight_keepalive.cpp
    test_moonlight_rx_lock.cpp
    test_moonlight_control_channel.cpp
    test_moonlight_launch_audio.cpp
    test_moonlight_replug.cpp
    test_moonlight_motion_switch.cpp
    test_moonlight_touchpad_pick.cpp
    test_moonlight_pad_slots.cpp
    test_nvstream_discovery.cpp
    test_hex.cpp
    test_byte_boundaries.cpp
    test_bits.cpp
    test_models.cpp
    test_beacon_parser.cpp
    test_mdns_discovery.cpp
    test_stable_key.cpp
    test_tofu.cpp
    test_ip_literals.cpp
    test_ip_literals_parse.cpp
    test_mdns_mapping.cpp
    test_discovery_gateway.cpp
    test_satellite_tls_verifier.cpp
    test_pin_repository.cpp
    test_shared_key_repository.cpp
    test_dpapi_secret_cipher.cpp
    test_remembered_satellite_repository.cpp
    test_remembered_wifi_eq.cpp
    test_connection_store_identity.cpp
    test_connection_store_migration.cpp
    test_install_identity_verdict.cpp
    test_install_identity.cpp
    test_user_notice_copy.cpp
    test_remembered_reconnect.cpp
    test_gamepad_input_processor.cpp
    test_sdl_motion_convert.cpp
    test_joystick_mapping.cpp
    test_gamepad_mapping.cpp
    test_joystick_remap_assign.cpp
    test_capture_mode.cpp
    test_joystick_remap_repository.cpp
    test_gamepad_button_layouts.cpp
    test_deadzones.cpp
    test_deadzone_repository.cpp
    test_slot_toggle_repository.cpp
    test_motion_enabled_store.cpp
    test_rumble_enabled_store.cpp
    test_slot_switch_carry.cpp
    test_motion_backend_status_store.cpp
    test_motion_capability_composer.cpp
    test_physical_motion_source.cpp
    test_pairing_outcome.cpp
    test_pairing_wire.cpp
    test_http_client_wire.cpp
    test_http_exchange.cpp
    test_rest_control_plane.cpp
    test_transport_failure.cpp
    test_reverse_pairing.cpp
    test_battery_ui.cpp
    test_config_blocker.cpp
    test_touchpad_mode_resolve.cpp
    test_trackpad_pick_resolve.cpp
    test_steam_trackpads.cpp
    test_trackpad_pick_repository.cpp
    test_trackpad_pick_store.cpp
    test_touchpad_mode_repository.cpp
    test_touchpad_mode_store.cpp
    test_udp_opcodes.cpp
    test_session_reconcile.cpp
    test_satellite_link_state.cpp
    test_satellite_trust.cpp
    test_connection_maps.cpp
    test_connection_card_assembly.cpp
    test_controller_card_maps.cpp
    test_connection_rows.cpp
    test_link_tier.cpp
    test_resend_pacer.cpp
    test_late_slot_converge.cpp
    test_binding_presence.cpp
    test_slot_identity.cpp
    test_pad_identity_seed.cpp
    test_connections_composer.cpp
    test_connection_coordinator.cpp
    test_connection_hub_bindings.cpp
    test_found_visibility.cpp
    test_session_lifecycle.cpp
    test_session_manager.cpp
    test_wifi_connection_manager.cpp
    test_wifi_manager_effects.cpp
    test_catalog_repository.cpp
    test_catalog_dto.cpp
    test_controller_type_store.cpp
    test_picker_visibility.cpp
    test_screen_wake_controller.cpp
    test_wake_state_composer.cpp
    test_wake_state_controller.cpp
    test_keep_awake.cpp
    test_keep_awake_preference_store.cpp
    test_controller_activity_source.cpp
    test_dish_notifications.cpp
    test_input_rate_tracker.cpp
    test_input_rate_store.cpp
    test_latency_window.cpp
    test_slot_live_stats.cpp
    test_motion_indicator_state.cpp
    test_mic_indicator_state.cpp
    test_winsock_init.cpp
    test_set_thread_execution_state_inhibitor.cpp
    test_thread_priority.cpp
    test_sleep_cycle.cpp
    test_lid_sleep.cpp
    test_sleep_coordinator.cpp
    test_windows_power_sleep_monitor.cpp
    test_tray_presentation.cpp
    test_tray_composer.cpp
    test_tray_controller.cpp
    test_win32_tray_icon.cpp
    test_background_mode.cpp
    test_background_preference_store.cpp
    test_background_coordinator.cpp
    test_satellite_client_rumble.cpp
    test_satellite_client_motion.cpp
    test_satellite_client_touchpad.cpp
    test_satellite_client_pointer.cpp
    test_satellite_client_input.cpp
    test_satellite_client_session.cpp
    test_satellite_client_lightbar.cpp
    test_satellite_client_send_counter.cpp
    test_wifi_connection_rekey.cpp
    test_client_ref.cpp
    test_controller_shadow.cpp
    test_slot_router.cpp
    test_output_mailbox.cpp
    test_output_worker.cpp
    test_sdl_bridge_devices.cpp
    test_sdl_bridge_feedback.cpp
    test_sdl_bridge_input.cpp
    test_lightbar_routing.cpp
    test_feature_settings.cpp
    test_host_battery.cpp
    test_rumble_routing.cpp
    test_rumble_helpers.cpp
    test_battery_routing.cpp
    test_battery_validator.cpp
    test_physical_battery_mapping.cpp
    test_touchpad_routing.cpp
    test_usb_path_machine.cpp
    test_usb_path_machine_edge_cases.cpp
    test_usb_poll_rate.cpp
    test_poll_rate_sampler.cpp
    test_pump_pacing.cpp
    test_dirty_set.cpp
    test_touch_gate.cpp
    test_thread_primitives.cpp
    test_turn_queue.cpp
    test_fixed_slab_pool.cpp
    test_satellite_client_send_path.cpp
    test_satellite_sender.cpp
    test_path_choice.cpp
    test_usb_path_resolution.cpp
    test_usb_claim_health.cpp
    test_host_built_in_pad.cpp
    test_usb_path_preference_store.cpp
    test_usb_gamepad_manager.cpp
    test_usb_report_parsers.cpp
    test_usb_output_reports.cpp
    test_steam_triton.cpp
    test_output_cadence.cpp
    test_pad_identity.cpp
    test_pad_transport.cpp
    test_usb_gamepad_manager_feedback.cpp
    test_usb_receiver_slots.cpp
    test_usb_same_model_devices.cpp
    test_usb_hid_items.cpp
    test_usb_hid_layout.cpp
    test_usb_hid_layout_orders.cpp
    test_usb_twin_dedup.cpp
    test_hid_transport.cpp
    test_win_usb_topology.cpp
    test_catalog_prewarm.cpp
    test_onboarding_store.cpp
    test_license_manifest.cpp
    test_theme_store.cpp
    test_crash_reporting.cpp
    test_main_ui_state.cpp
    test_window_hit_test.cpp
    test_list_model_roles.cpp
    test_slot_list_model.cpp
    test_slot_path_fields.cpp
    test_direct_pad_key.cpp
    test_connection_list_model.cpp
    test_app_view_model_maps.cpp
    test_app_view_model_connections.cpp
    test_app_view_model_bind_availability.cpp
    test_qml_facades_direct.cpp
    test_capability_solver.cpp
    test_catalog_feature_gate.cpp
    test_feedback_routing.cpp
    # Controller audio.
    test_audio_jitter.cpp
    test_audio_codec.cpp
    test_satellite_client_audio.cpp
    test_host_audio_verdict.cpp
    test_audio_enabled_store.cpp
    test_wifi_connection_audio.cpp
    test_wifi_connection_descriptor.cpp
    test_pad_audio_matcher.cpp
    test_audio_engine_policy.cpp
    test_audio_refusal.cpp
    test_mic_capture_engine.cpp
    test_speaker_playout_engine.cpp
    test_mic_mute_store.cpp
    test_protocol_negotiation.cpp
    test_apply_binding_machine.cpp
    test_font_stacks.cpp
    test_theme_contrast.cpp
    # Auto-updater.
    test_update_version.cpp
    test_update_manifest.cpp
    test_update_machine.cpp
    test_backoff_ladders.cpp
    test_update_staging_store.cpp
    test_update_coordinator.cpp
    test_update_handoff.cpp
    test_update_request.cpp
    test_ui_preference_store.cpp
    test_update_preference_store.cpp
    test_install_defaults.cpp
    # Diagnostics page.
    test_session_diagnostics.cpp
    test_input_readout.cpp
    test_stick_health.cpp
    test_diagnostics_log.cpp
    test_diagnostics_recorder.cpp
    test_diagnostics_maps.cpp
    test_feedback_bench.cpp
    test_bench_surfaces.cpp
    test_bench_audio.cpp
    test_feedback_bench_coordinator.cpp
    test_bench_paths.cpp
    # The controller database and diagnostics at every level.
    test_controller_db_core.cpp
    test_pad_model.cpp
    test_usb_hardware.cpp
    test_usb_served_models.cpp
    test_controller_db_json.cpp
    test_controller_db_bundled.cpp
    test_controller_db_fetch.cpp
    test_controller_db_gateway.cpp
    test_controller_record_rows.cpp
    test_diagnostics_levels.cpp
    test_diagnostics_bundle.cpp
    test_diagnostics_handoff.cpp
    # The support report: the report, both ends of each host, every path.
    test_support_report.cpp
    test_connection_snapshot_gateway.cpp
    test_translations.cpp
    # Dish 1.0 token parity, Protocol v5, D-83 discovery, and static architecture purity gates.
    test_card_context_menu.cpp
    test_dish_deep_link.cpp
    test_single_instance_guard.cpp
    test_taskbar_presentation.cpp
    test_startup_registration.cpp
    test_foreground_discovery.cpp
    test_dish_tokens_parity.cpp
    test_protocol_v5.cpp
    test_screen_vectors.cpp
    test_screen_core.cpp
    test_screen_desktop_ui.cpp
    test_screen_control_plane.cpp
    test_screen_windows_media.cpp
    test_critical_flows.cpp
    test_screen_thread_a.cpp
    test_d98_d102_core.cpp
    test_d103_stream_settings.cpp
    test_d104_rich_library.cpp
    test_corrupt_json_preservation.cpp
    test_forget_completeness.cpp
    test_protocol7_golden_vectors.cpp
    test_moonlight_video_stream.cpp
    test_screen_audio_output.cpp
    test_desktop_input_capture.cpp
    test_client_reaper.cpp
    test_multi_stream_v8.cpp
    test_app_library_model.cpp
    test_virtual_pad_filter.cpp
    test_play_overlay_stack.cpp
    test_gamepad_ownership_reducer.cpp
    test_audio_video_settings_reducer.cpp
    test_multi_stream_session_reducer.cpp
    test_gamepad_ui_routing.cpp
    test_handheld_detection.cpp
    test_app_model_lifecycle.cpp
    test_app_model_composition.cpp
    test_app_model_sleep.cpp
    test_win_hid_collection.cpp
    test_win_hid_gateway.cpp
    test_screen_media_viewer_adapter.cpp
    test_pure_core_properties.cpp
    test_pure_core_contracts.cpp
    test_cross_client_golden_vectors.cpp
    test_screen_transient_clock.cpp
    test_cast_target_poller.cpp
    test_screen_session_registry.cpp
    test_media_pipeline_supervisor.cpp
    test_multi_stream_controller.cpp
    test_power_lifecycle_bridge.cpp
    test_audio_video_settings_controller.cpp
    test_app_library_coordinator.cpp
    test_input_ownership_coordinator.cpp
    test_special_key_map.cpp
    test_desktop_remote_input.cpp
    test_slot_identity_tracker.cpp
    test_capture_mode_coordinator.cpp
    test_apply_binding_coordinator.cpp
    test_diagnostics_session_coordinator.cpp
    test_bluetooth_radio_source.cpp
    test_performance_invariants.cpp
    test_hermetic_process.cpp
    test_hermetic_pads.cpp
    test_hermetic_network.cpp
    test_architecture_purity.cpp)

add_executable(DishTests ${DISH_TEST_SOURCES})
# dish_strict too: the tests are first-party code and carry the same /WX as the
# rest, which is what keeps a new test warning from surviving CI.
target_link_libraries(DishTests
    PRIVATE
        dish_app_qml
        Qt6::Network
        Catch2::Catch2WithMain
        dish_warnings
        dish_strict)

# Pure Qt-free host unit test binary proving dish_pure_core links and runs with
# zero Qt headers, zero Qt libraries, and AUTOMOC OFF.
add_executable(DishCoreTests
    CrtAssertToStderr.cpp
    test_update_version.cpp
    test_update_machine.cpp
    test_catalog_prewarm.cpp
    test_sdl_motion_convert.cpp
    test_capture_mode.cpp
    test_capability_solver.cpp
    test_moonlight_binding_reattach.cpp
    test_screen_transient_clock.cpp
    test_special_key_map.cpp
    test_turn_queue.cpp
    test_fixed_slab_pool.cpp
    test_wake_session_machine.cpp
    test_image_completeness.cpp
    test_install_identity_verdict.cpp
    test_win_hid_collection.cpp
    test_pure_core_properties.cpp
    test_pure_core_contracts.cpp)
set_target_properties(DishCoreTests PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF)
target_link_libraries(DishCoreTests
    PRIVATE
        dish_pure_core
        Catch2::Catch2WithMain
        dish_warnings
        dish_strict)
set(_dish_asan_dl_paths "")
if(DISH_ENABLE_ASAN AND DISH_ASAN_RUNTIME_DIR)
    list(APPEND _dish_asan_dl_paths "${DISH_ASAN_RUNTIME_DIR}")
endif()
if(WIN32)
    catch_discover_tests(DishCoreTests
        TEST_PREFIX "purecore/"
        DL_PATHS
            $<TARGET_FILE_DIR:DishCoreTests>
            ${_dish_asan_dl_paths})
else()
    catch_discover_tests(DishCoreTests TEST_PREFIX "purecore/")
endif()

# Deterministic parser fuzz corpus & mutation suite (103a §4.3): runs committed
# seeds + 5,000 SplitMix64 mutations per parser under Debug, ASan, and Coverage.
add_executable(DishFuzzCorpusTests
    CrtAssertToStderr.cpp
    fuzz/test_fuzz_corpus.cpp)
target_include_directories(DishFuzzCorpusTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(DishFuzzCorpusTests
    PRIVATE
        dish_io
        Qt6::Core
        Qt6::Network
        Catch2::Catch2WithMain
        dish_warnings
        dish_strict)
add_test(NAME DishFuzzCorpusTests COMMAND DishFuzzCorpusTests)
if(WIN32)
    set(_dish_fuzz_env
        "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Network>")
    if(DISH_ENABLE_ASAN AND DISH_ASAN_RUNTIME_DIR)
        list(APPEND _dish_fuzz_env "PATH=path_list_prepend:${DISH_ASAN_RUNTIME_DIR}")
    endif()
    set_tests_properties(DishFuzzCorpusTests PROPERTIES
        ENVIRONMENT_MODIFICATION "${_dish_fuzz_env}")
endif()

# Mechanical static architecture, coverage-gate, and test-map guards.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME ArchitectureGuardSelfTests
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/test_check_architecture.py)
    add_test(NAME CoverageGateSelfTests
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/test_check_coverage.py)
    add_test(NAME TestMapSelfTests
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/test_generate_test_map.py)
    add_test(NAME ArchitectureGuards
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/check-architecture.py)
    add_test(NAME TestMapSync
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/generate_test_map.py --check)
endif()

# The input-path bench's pure helpers, tested here because they decide what the bench reports.
target_include_directories(DishTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../tools/bench)

# The manifest is a resource of the Dish exe, not of dish_core, which is what
# DishTests links — so the test reads the source file by absolute path instead.
target_compile_definitions(DishTests PRIVATE
    DISH_LICENSES_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../assets/licenses/licenses.json")

# Same reason for the .qm files, which land beside the top-level binary dir.
target_compile_definitions(DishTests PRIVATE
    DISH_QM_DIR="${CMAKE_BINARY_DIR}"
    DISH_TS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../translations"
    DISH_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_definitions(DishTests PRIVATE
    DISH_INSTALLER_ISS_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../installer.iss")
# The bundled controller database is a resource of the Dish exe too, so its tests read the
# vendored folder the resource is built from.
target_compile_definitions(DishTests PRIVATE
    DISH_CONTROLLER_DB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets/controllers/v1")
# The future-reader set: a dbVersion 2 the website may publish later, byte for byte as the
# website's contract round gave it, which test_controller_db_fetch serves to the check.
target_compile_definitions(DishTests PRIVATE
    DISH_FUTURE_DB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/controllerdb-future")
# The `release_translations` dependency is wired from the TOP-LEVEL CMakeLists:
# that target does not exist until this directory scope is finalized.

# The process the tray test starts below its own integrity level, to post
# Explorer's TaskbarCreated the way Explorer reaches an elevated Dish.
add_executable(TaskbarCreatedSender TaskbarCreatedSender.cpp)
target_link_libraries(TaskbarCreatedSender PRIVATE user32 dish_warnings dish_strict)
add_dependencies(DishTests TaskbarCreatedSender)
target_compile_definitions(DishTests PRIVATE
    DISH_TASKBAR_CREATED_SENDER="$<TARGET_FILE:TaskbarCreatedSender>")

# The TLS tests run on Qt's OpenSSL backend (tests/FakeHttpsListener.h says why
# not Schannel), and Qt loads libssl at run time. dish_core links libcrypto
# alone, so vcpkg's applocal step never puts libssl beside the exe, and this
# does not either: DishTests.exe shares its directory with dish.exe, and Qt
# takes OpenSSL over Schannel whenever it can load it, so a libssl there would
# move the developer's dish.exe off the Schannel it ships with, and into any
# install image staged from this tree. It gets a directory of its own, which
# only the test runs below put on PATH; libssl finds its libcrypto already
# loaded by then.
set(DISH_TEST_TLS_DIR "${CMAKE_BINARY_DIR}/test-tls")
add_custom_command(TARGET DishTests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DISH_TEST_TLS_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/$<$<CONFIG:Debug>:debug/>bin/libssl-3-x64.dll"
        "${DISH_TEST_TLS_DIR}")

# Catch2's discovery step launches DishTests.exe, which needs Qt6's DLLs. vcpkg
# drops libsodium/SDL2 beside the exe at link time, but Qt is not vcpkg-managed,
# so without DL_PATHS discovery exits with STATUS_DLL_NOT_FOUND (0xc0000135).
# DL_PATHS holds for every test run as well as for discovery, which is how the
# TLS tests reach their libssl.
# The statistics half of test_tracked_mutex.cpp, so a plain build runs both halves. The header is
# all it needs, so nothing of dish_core (whose mutexes are plain here) links in.
if(NOT DISH_LOCK_STATS)
    add_executable(DishTrackedMutexStatsTests CrtAssertToStderr.cpp test_tracked_mutex.cpp)
    target_include_directories(DishTrackedMutexStatsTests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src)
    target_compile_definitions(DishTrackedMutexStatsTests PRIVATE DISH_LOCK_STATS)
    target_link_libraries(DishTrackedMutexStatsTests
        PRIVATE
            Catch2::Catch2WithMain
            Threads::Threads
            dish_warnings
            dish_strict)
    if(WIN32 AND _dish_asan_dl_paths)
        catch_discover_tests(DishTrackedMutexStatsTests
            TEST_PREFIX "lockstats/"
            DL_PATHS ${_dish_asan_dl_paths})
    else()
        catch_discover_tests(DishTrackedMutexStatsTests TEST_PREFIX "lockstats/")
    endif()
endif()

# The lock-law ratchet reads the lock statistics, so only a DISH_LOCK_STATS build has it. It wires
# the real objects through tests/HotPathRig.h, which the input-path bench shares.
if(DISH_LOCK_STATS)
    add_executable(DishLockLawTests CrtAssertToStderr.cpp test_lock_laws.cpp)
    target_link_libraries(DishLockLawTests
        PRIVATE
            dish_app_qml
            Qt6::Network
            Catch2::Catch2WithMain
            dish_warnings
            dish_strict)
    target_compile_definitions(DishLockLawTests PRIVATE DISH_QM_DIR="${CMAKE_BINARY_DIR}")
    catch_discover_tests(DishLockLawTests
        DL_PATHS
            $<TARGET_FILE_DIR:Qt6::Core>
            $<TARGET_FILE_DIR:Qt6::Network>
            $<TARGET_FILE_DIR:Qt6::Gui>
            ${_dish_asan_dl_paths})
endif()

# Zero-allocation hot-path ratchet: standalone executable so the global
# operator new/delete counter stays completely isolated from DishTests.
# Gated OFF under MSVC ASan (ERR-R4-10) because ASan replaces global operator new/delete.
if(NOT DISH_ENABLE_ASAN)
    add_executable(DishAllocLawTests CrtAssertToStderr.cpp test_allocation_laws.cpp)
    target_compile_definitions(DishAllocLawTests PRIVATE DISH_QM_DIR="${CMAKE_BINARY_DIR}")
    target_link_libraries(DishAllocLawTests
        PRIVATE
            dish_app_qml
            Qt6::Network
            Catch2::Catch2WithMain
            dish_warnings
            dish_strict)
    if(WIN32)
        catch_discover_tests(DishAllocLawTests
            TEST_PREFIX "alloclaws/"
            DL_PATHS
                $<TARGET_FILE_DIR:Qt6::Core>
                $<TARGET_FILE_DIR:Qt6::Network>
                $<TARGET_FILE_DIR:Qt6::Gui>)
    else()
        catch_discover_tests(DishAllocLawTests TEST_PREFIX "alloclaws/")
    endif()
endif()

# Opt-in real-Satellite loopback E2E harness (driven by scripts/e2e_local.ps1).
# Always compiled so /W4 /WX keeps the wire assertions honest; skips cleanly
# unless DISH_E2E_SATELLITE_HOST and DISH_E2E_SATELLITE_PORT are provided.
add_executable(DishLiveSatelliteE2ETests CrtAssertToStderr.cpp test_live_satellite_e2e.cpp)
target_link_libraries(DishLiveSatelliteE2ETests
    PRIVATE
        dish_app_qml
        Qt6::Network
        Catch2::Catch2WithMain
        dish_warnings
        dish_strict)

# Headless QtQuickTest runtime flow suite (AppShell navigation, shell-owned
# pairing continuity, PcCard click isolation, and D-96 Play window flows).
# Gated OFF under MSVC ASan (ERR-R4-10) to avoid software Quick / Qt STL ASan friction.
find_package(Qt6 6.12 QUIET OPTIONAL_COMPONENTS QuickTest)
if(Qt6QuickTest_FOUND AND NOT DISH_ENABLE_ASAN)
    add_executable(DishQmlFlowTests
        CrtAssertToStderr.cpp
        qml/tst_qml_flows.cpp
        ${CMAKE_SOURCE_DIR}/src/qml/chrome/ThemeBridge.h
        ${CMAKE_SOURCE_DIR}/src/qml/chrome/ThemeBridge.cpp
        ${CMAKE_SOURCE_DIR}/src/qml/chrome/TokensBridge.h
        ${CMAKE_SOURCE_DIR}/src/qml/chrome/TokensBridge.cpp)
    target_include_directories(DishQmlFlowTests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src/qml
        ${CMAKE_SOURCE_DIR}/src/qml/chrome)
    target_compile_definitions(DishQmlFlowTests PRIVATE
        QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml"
        DISH_QML_SRC_DIR="${CMAKE_SOURCE_DIR}/src/qml"
        DISH_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/qml")
    target_link_libraries(DishQmlFlowTests
        PRIVATE
            dish_app_qml
            dish_kit_face
            dish_kit_faceplugin
            Qt6::Quick
            Qt6::Qml
            Qt6::QuickControls2
            Qt6::QuickTest
            Qt6::Svg
            dish_warnings
            dish_strict)
    add_test(NAME DishQmlFlowTests
        COMMAND DishQmlFlowTests -v1 -input "${CMAKE_CURRENT_SOURCE_DIR}/qml")
    if(WIN32)
        set_tests_properties(DishQmlFlowTests PROPERTIES
            ENVIRONMENT "QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=FluentWinUI3;QT_ASSUME_STDERR_HAS_CONSOLE=1;QT_FORCE_STDERR_LOGGING=1"
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Network>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Gui>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Qml>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Quick>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::QuickControls2>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::QuickTest>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Svg>")
    else()
        set_tests_properties(DishQmlFlowTests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=FluentWinUI3")
    endif()
endif()

# When DISH_TEST_SHARDS > 0 (used by CI on Windows), register DishTests as N
# parallel Catch2 shards instead of one CTest entry per TEST_CASE. On Windows,
# spawning 3,600+ separate processes for catch_discover_tests burns ~80s in
# CreateProcess + DLL loading; sharding runs the exact same test set in N
# processes while keeping full per-test Catch2 failure reporting. Local builds
# default to 0 (catch_discover_tests) so `ctest -R <name>` keeps working.
#
# A shard is one slice of the ordered list of cases, so every shard has to order
# it alike: by name, because the default order is a shuffle each process seeds
# for itself. shards_run_every_case_once holds the registered commands to that.
set(DISH_TEST_SHARDS 0 CACHE STRING
    "When > 0, register DishTests as N Catch2 shards instead of per-test discovery")

if(DISH_TEST_SHARDS GREATER 0)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_dish_shard_tests DishTests.shards_run_every_case_once)
    add_test(NAME ${_dish_shard_tests}
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/check-test-shards.py
            ${CMAKE_CTEST_COMMAND} ${CMAKE_BINARY_DIR})
    math(EXPR _dish_last_shard "${DISH_TEST_SHARDS} - 1")
    foreach(_dish_shard RANGE 0 ${_dish_last_shard})
        set(_dish_test_name "DishTests.shard_${_dish_shard}_of_${DISH_TEST_SHARDS}")
        add_test(NAME "${_dish_test_name}"
            COMMAND DishTests --order lex
                --shard-count ${DISH_TEST_SHARDS} --shard-index ${_dish_shard})
        list(APPEND _dish_shard_tests "${_dish_test_name}")
    endforeach()
    if(WIN32)
        set(_dish_shard_env
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Network>;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Gui>;PATH=path_list_prepend:${DISH_TEST_TLS_DIR}")
        if(DISH_ENABLE_ASAN AND DISH_ASAN_RUNTIME_DIR)
            list(APPEND _dish_shard_env "PATH=path_list_prepend:${DISH_ASAN_RUNTIME_DIR}")
        endif()
        set_tests_properties(${_dish_shard_tests} PROPERTIES
            ENVIRONMENT_MODIFICATION "${_dish_shard_env}")
    endif()
elseif(WIN32)
    catch_discover_tests(DishTests
        DL_PATHS
            $<TARGET_FILE_DIR:Qt6::Core>
            $<TARGET_FILE_DIR:Qt6::Network>
            $<TARGET_FILE_DIR:Qt6::Gui>
            "${DISH_TEST_TLS_DIR}"
            ${_dish_asan_dl_paths})
else()
    catch_discover_tests(DishTests)
endif()

# Every executable declared here or in a folder below, so a new one cannot run on the settings of
# whoever starts it (HermeticProcess.cpp), open their controllers (HermeticPads.cpp) or reach a host
# on their network (HermeticNetwork.cpp). It runs once all are declared, so neither the place of one
# nor what it links matters. What needs less is named here.
function(dish_isolate_tests folder)
    set(runs_no_test TaskbarCreatedSender)
    # Two without any network code, and the harness for the satellite its environment names.
    set(no_network_guard DishCoreTests DishTrackedMutexStatsTests DishLiveSatelliteE2ETests)
    get_property(targets DIRECTORY ${folder} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(NOT type STREQUAL "EXECUTABLE")
            continue()
        endif()
        set_target_properties(${target} PROPERTIES JOB_POOL_LINK dish_exe_deploy)
        if(target IN_LIST runs_no_test)
            continue()
        endif()
        target_sources(${target} PRIVATE HermeticProcess.cpp HermeticPads.cpp)
        if(NOT target IN_LIST no_network_guard)
            target_sources(${target} PRIVATE HermeticNetwork.cpp)
        endif()
        if(DISH_COVERAGE)
            # Instrument test TUs with MC/DC as well so header-only units under
            # src/core/ and src/architecture/ instantiated inside tests record
            # full Line/Branch/Region/Function/MC/DC coverage. llvm-cov filters
            # out tests/ at export time.
            if(MSVC)
                target_compile_options(${target} PRIVATE
                    /clang:-fprofile-instr-generate
                    /clang:-fcoverage-mapping
                    /clang:-fcoverage-mcdc
                    "SHELL:-Xclang -fmcdc-max-conditions=16")
            else()
                target_compile_options(${target} PRIVATE
                    -fprofile-instr-generate
                    -fcoverage-mapping
                    -fcoverage-mcdc
                    "SHELL:-Xclang -fmcdc-max-conditions=16")
            endif()
            if(DISH_CLANG_PROFILE_RT)
                target_link_libraries(${target} PRIVATE "${DISH_CLANG_PROFILE_RT}")
            else()
                target_link_options(${target} PRIVATE -fprofile-instr-generate)
            endif()
        endif()
    endforeach()
    get_property(folders DIRECTORY ${folder} PROPERTY SUBDIRECTORIES)
    foreach(below IN LISTS folders)
        dish_isolate_tests(${below})
    endforeach()
endfunction()
cmake_language(DEFER CALL dish_isolate_tests ${CMAKE_CURRENT_SOURCE_DIR})

# Holds the rule above to its word.
add_subdirectory(isolation)
