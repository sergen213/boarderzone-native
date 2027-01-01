cmake_minimum_required(VERSION 3.30)
project(boarderzone_native VERSION 0.6.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(CTest)
find_package(SDL3 3.2 REQUIRED CONFIG)
find_package(Qt6 REQUIRED COMPONENTS Widgets)
# Qt 6.8 exports the private target with Gui; newer Qt packages split it out.
if(NOT TARGET Qt6::GuiPrivate)
    find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
endif()
find_package(glm REQUIRED CONFIG)
find_package(nlohmann_json 3.11 REQUIRED CONFIG)
find_package(LibArchive REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(Unshield REQUIRED IMPORTED_TARGET libunshield)
pkg_check_modules(Xcb REQUIRED IMPORTED_TARGET xcb xcb-xinput)
file(GLOB HR_KERNELS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/kernels/*.comp)
add_subdirectory(third_party/hotrod)
add_compile_options(-Wall -Wextra -Wpedantic)

add_library(surrender STATIC libs/surrender/hx.cpp)
target_include_directories(surrender PUBLIC libs)
add_library(boarder_data STATIC
    src/config.cpp src/installation.cpp src/import.cpp src/art_pack.cpp src/terrain.cpp src/surface.cpp src/ground_row.cpp
    src/material_tile.cpp src/material_blend.cpp src/material_masks.cpp src/material_mips.cpp
    src/course_materials.cpp src/material_profile.cpp
    src/cue_sheet.cpp src/cd_audio.cpp src/cd_track.cpp src/offline_setup.cpp src/save_data.cpp
    src/score_table.cpp src/record_book.cpp src/snapshot.cpp src/unlocks.cpp
    src/career_roster.cpp src/career_round.cpp src/career_save.cpp src/qualification.cpp src/championship.cpp
    src/rival_routes.cpp src/route_recorder.cpp src/rival_pilot.cpp src/rival_evasion.cpp src/race_field.cpp src/race_voice.cpp src/arcade.cpp
    src/judged_ride.cpp src/club_stage.cpp
    src/rider_bounds.cpp src/rider_impulse.cpp
    src/race_link.cpp src/race_discovery.cpp src/race_messages.cpp src/network_session.cpp src/network_field.cpp
    src/network_trace.cpp src/verify_network_trace.cpp src/compare_network_traces.cpp
    src/remote_motion.cpp src/remote_pose.cpp src/remote_rotation.cpp src/remote_rider.cpp
    src/font_data.cpp src/movie_data.cpp src/hms_colour.cpp src/hms_lzss.cpp src/hms_plane.cpp src/path_summary.cpp
    src/ride_replay.cpp src/time_attack.cpp src/diagnostic_pilot.cpp
    src/gate_audio_probe.cpp src/loopback_probe.cpp src/championship_probe.cpp
    src/equipment_probe.cpp src/impact_probe.cpp src/halfpipe_probe.cpp src/practice_probe.cpp src/motion_probe.cpp
    src/halfpipe.cpp src/trick_judge.cpp src/trick_tracker.cpp src/trick_speech.cpp
    src/announcer_rules.cpp src/ride_announcer.cpp
    src/media.cpp src/music.cpp src/trajectory.cpp src/diagnostics.cpp src/camera.cpp src/world_config.cpp src/model_axes.cpp
    src/pose.cpp src/rider_body.cpp src/body_pose.cpp src/leg_correction.cpp src/path_report.cpp src/mod_profiles.cpp src/course_project.cpp src/sound.cpp
    src/new_downhill.cpp src/downhill_terrain.cpp src/downhill_scene.cpp src/downhill_routes.cpp src/downhill_weather.cpp
    src/big_air_rise.cpp src/halfpipe_rise.cpp src/downhill_judge.cpp
    src/terrain_brush.cpp src/material_brush.cpp src/route_edit.cpp src/menu_data.cpp src/player_info.cpp src/replay_animation.cpp src/snow_contact.cpp
    src/replay_transform.cpp src/review_actor.cpp src/replay_metrics.cpp src/board_dust.cpp src/dust_launch.cpp src/dust_probe.cpp
    src/stream_column.cpp src/snow_stream.cpp src/board_trail.cpp
    src/trail_projection.cpp src/trail_pose.cpp
    src/ride_surface.cpp src/jump_charge.cpp src/simulation_clock.cpp src/movement.cpp src/motion_trace.cpp
    src/ride_forces.cpp src/ride_controls.cpp src/board_contact.cpp src/contact_response.cpp
    src/start_body.cpp src/ride_impulse.cpp src/ride_finish.cpp src/ride_sweep.cpp src/ride_objects.cpp src/downhill.cpp
    src/ground_spline.cpp src/fence_layout.cpp src/mesh_materials.cpp src/banner_sequence.cpp src/texture_sequence.cpp
    src/scenery_detail.cpp src/detail_arguments.cpp src/mesh_normals.cpp src/mesh_lighting.cpp src/lamp_grid.cpp
    src/ground_paint.cpp src/ground_shadows.cpp src/shadow_projection.cpp src/rider_detail.cpp src/snow_field.cpp
    src/ground_visibility.cpp
    src/shadow_rays.cpp src/shadow_edges.cpp
    src/ride_balance.cpp src/ride_dispatch.cpp src/rider_config.cpp src/board_config.cpp src/ride_animation.cpp src/ride_recovery.cpp
    src/bone_math.cpp src/bone_keys.cpp
    src/ride_legs.cpp src/live_ride.cpp src/ride_script.cpp src/ride_audio.cpp src/rider_sounds.cpp src/downhill_sound.cpp
    src/live_audio.cpp
    src/race_timing.cpp src/follow_camera.cpp src/replay_director.cpp src/hud_layout.cpp)
# Preserve separate HTL float stores even when the target enables FMA.
set_source_files_properties(src/movement.cpp src/jump_charge.cpp src/ride_forces.cpp src/board_contact.cpp src/ride_surface.cpp
    src/surface.cpp src/ground_row.cpp src/contact_response.cpp src/ride_audio.cpp src/downhill_sound.cpp src/race_timing.cpp src/follow_camera.cpp src/replay_director.cpp
    src/material_masks.cpp src/material_blend.cpp src/material_mips.cpp
    src/start_body.cpp src/ride_impulse.cpp src/ride_finish.cpp src/ride_sweep.cpp src/ride_objects.cpp src/downhill.cpp
    src/ground_spline.cpp src/fence_layout.cpp src/banner_sequence.cpp src/texture_sequence.cpp
    src/scenery_detail.cpp src/mesh_normals.cpp src/mesh_lighting.cpp src/lamp_grid.cpp src/scenery.cpp
    src/ground.cpp src/ground_draw.cpp src/ground_far.cpp src/ground_runs.cpp src/ground_seams.cpp src/ground_shadows.cpp
    src/course_view.cpp src/snow_field.cpp src/snow.cpp src/snow_contact.cpp
    src/shadow_projection.cpp src/rider_shadow.cpp src/rider_detail.cpp src/rider_model.cpp
    src/ground_visibility.cpp src/textures.cpp src/sun_flare.cpp src/light_occlusion.cpp src/dazzle.cpp src/lamp_halos.cpp
    src/shadow_rays.cpp src/shadow_edges.cpp
    src/board_dust.cpp src/dust_launch.cpp src/dust_probe.cpp src/stream_column.cpp src/snow_stream.cpp src/board_trail.cpp
    src/trail_projection.cpp src/trail_pose.cpp
    src/ride_balance.cpp src/ride_dispatch.cpp src/ride_animation.cpp src/ride_recovery.cpp src/live_ride.cpp src/ride_legs.cpp
    src/pose.cpp src/bone_math.cpp src/bone_keys.cpp src/leg_correction.cpp src/replay_transform.cpp src/review_actor.cpp
    src/halfpipe.cpp src/trick_judge.cpp src/trick_tracker.cpp
    src/career_roster.cpp src/qualification.cpp src/rival_routes.cpp src/rival_pilot.cpp src/rival_evasion.cpp src/race_field.cpp src/race_voice.cpp src/arcade.cpp
    src/judged_ride.cpp
    src/network_field.cpp src/model_axes.cpp src/rider_bounds.cpp src/rider_impulse.cpp
    src/remote_motion.cpp src/remote_pose.cpp src/remote_rotation.cpp src/remote_rider.cpp
    PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
target_include_directories(boarder_data PUBLIC src)
target_link_libraries(boarder_data PUBLIC surrender nlohmann_json::nlohmann_json glm::glm
    PRIVATE LibArchive::LibArchive PkgConfig::Unshield OpenSSL::Crypto SDL3::SDL3)
target_compile_definitions(boarder_data PRIVATE BOARDERZONE_VERSION="${PROJECT_VERSION}")
add_library(boarder_launcher STATIC src/launcher.cpp src/menu_progress.cpp src/mod_manager.cpp src/studio.cpp src/sound_browser.cpp
    src/launcher_home.cpp src/launcher_button.cpp src/launcher_rider.cpp
    src/launcher_workspace.cpp src/launcher_controls.cpp src/launcher_gallery.cpp src/launcher_sections.cpp
    src/desktop_entry.cpp src/launcher_payload.cpp
    src/sound_options.cpp src/scene_transform.cpp src/track_validation.cpp src/course_assets.cpp src/material_audio_editor.cpp
    src/landscape_editor.cpp src/material_editor.cpp src/route_editor.cpp src/menu_art.cpp src/menu_view.cpp src/menu_model.cpp
    src/intro_movie.cpp src/intro_decoder.cpp src/menu_surface.cpp src/display_modes.cpp
    src/race_menu.cpp src/menu_results.cpp src/championship_menu.cpp src/ceremony.cpp src/graphics_menu.cpp
    src/detail_menu.cpp src/detail_settings.cpp
    src/profile_menu.cpp src/player_profiles.cpp src/menu_list.cpp src/club_session.cpp src/club_menu.cpp src/club_event.cpp
    src/network_flow.cpp src/network_endpoint.cpp src/network_picker.cpp src/network_wait.cpp src/network_summary.cpp
    src/keyboard_menu.cpp src/keyboard_bindings.cpp src/ride_device.cpp src/music_session.cpp
    src/gamepad.cpp src/gamepad_navigation.cpp src/controller_name.cpp src/replay_snapshot.cpp)
target_link_libraries(boarder_launcher PUBLIC boarder_data Qt6::Widgets PRIVATE SDL3::SDL3 Qt6::GuiPrivate PkgConfig::Xcb)
# Art releases are independent of the application version. Keep this URL
# with the release that hosts the archive pinned in src/art_release.hpp.
set(BOARDERZONE_ART_URL
    "https://github.com/sergen213/boarderzone-native/releases/download/v0.5.0/BoarderZone-Native-Art-2.tar"
    CACHE STRING "HTTPS download for the pinned art pack (empty for local installation only)")
if(NOT BOARDERZONE_ART_URL STREQUAL "")
    if(NOT BOARDERZONE_ART_URL MATCHES "^https://[^ \t\r\n\"\\\\;#]+$")
        message(FATAL_ERROR "BOARDERZONE_ART_URL must be an HTTPS URL")
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Network)
    target_link_libraries(boarder_launcher PRIVATE Qt6::Network)
    target_compile_definitions(boarder_launcher PRIVATE BOARDERZONE_ART_URL="${BOARDERZONE_ART_URL}")
endif()
set(launcher_icon packaging/io.github.sergen213.BoarderZoneNative.svg)
set_source_files_properties(${launcher_icon} PROPERTIES QT_RESOURCE_ALIAS icon.svg)
set(launcher_entry packaging/io.github.sergen213.BoarderZoneNative.desktop)
set_source_files_properties(${launcher_entry} PROPERTIES QT_RESOURCE_ALIAS launcher.desktop)
qt_add_resources(boarder_launcher "launcher_icon" PREFIX "/launcher" FILES ${launcher_icon} ${launcher_entry})
add_library(boarder_lighting STATIC src/textures.cpp src/light_occlusion.cpp src/sun_flare.cpp src/dazzle.cpp
    src/lamp_halos.cpp
    src/ground.cpp src/ground_draw.cpp src/ground_far.cpp src/ground_runs.cpp src/ground_seams.cpp
    src/snow_crust.cpp src/snow_banks.cpp src/deck_clearance.cpp
    src/powder_field.cpp src/powder_geometry.cpp src/powder_plume.cpp
    src/board_coating.cpp src/board_snow_map.cpp src/tree_snow.cpp src/rider_coating.cpp
    src/powder_flow.cpp src/powder_cloud.cpp
    src/snow.cpp src/rider_model.cpp src/rider_shadow.cpp)
target_link_libraries(boarder_lighting PUBLIC boarder_data Qt6::Gui hr_render PRIVATE Threads::Threads)
add_library(boarder_game OBJECT src/preview.cpp src/course_view.cpp
    src/career_run.cpp src/network_game.cpp src/network_menu.cpp src/ride_music.cpp src/ride_menu.cpp
    src/scenery.cpp src/scenery_motion.cpp src/snow_drift.cpp src/snow_glints.cpp src/cloud_layer.cpp
    src/replay_marks.cpp src/replay_video.cpp
    src/rider_view.cpp src/replay_hud.cpp src/ride_map.cpp src/ride_meters.cpp)
target_link_libraries(boarder_game PUBLIC boarder_launcher boarder_lighting)
add_executable(boarderzone-native src/main.cpp)
target_link_libraries(boarderzone-native PRIVATE boarder_game)

if(BUILD_TESTING)
    foreach(suite IN ITEMS resources art_pack banner_sequence texture_sequence scenery_detail detail_arguments terrain media import camera music pose sound path_report course_project mod_profiles
                           downhill_terrain downhill_scene downhill_routes downhill_weather
                           mesh_normals lamp_grid ground_strip ground_paint ground_shadows rider_detail snow_field
                           material_tile material_blend material_masks material_mips
                           shadow_rays shadow_edges fence_geometry
                           terrain_brush material_brush route_edit menu_data player_info replay_animation snow_contact replay_transform replay_metrics review_actor
                           board_dust dust_launch dust_probe stream_column snow_stream board_trail trail_projection trail_pose
                           ride_surface jump_charge simulation_clock movement leg_correction
                           ride_forces ride_controls board_contact contact_response ride_audio race_timing follow_camera replay_director
                           hud_times hud_layout hud_prompts hud_tricks
                           start_body ride_impulse ride_finish ride_sweep ride_objects rider_bounds rider_impulse
                           ride_balance ride_dispatch ride_animation ride_recovery ride_script live_ride ride_legs rider_sounds downhill_sound sound_bounds sound_residents
                           bone_math bone_keys cue_sheet cd_audio cd_track offline_setup save_data font_data movie_data path_summary diagnostics
                           ride_replay time_attack halfpipe trick_judge trick_tracker trick_speech announcer_rules ride_announcer
                           career_roster career_round career_save qualification championship arcade rival_routes route_recorder rival_pilot rival_evasion
                           score_table record_book unlocks race_link race_discovery race_messages network_field network_session
                           network_trace network_trace_comparison
                           remote_motion remote_pose remote_rotation ghost_fade rider_body)
        add_executable(test_${suite} tests/${suite}.cpp)
        target_link_libraries(test_${suite} PRIVATE boarder_data)
        add_test(NAME ${suite} COMMAND test_${suite})
    endforeach()
    foreach(suite IN ITEMS light_occlusion sun_flare dazzle mesh_lighting ride_map ride_meters rider_trails rider_model
                           ground_draw ground_runs ground_seams ground_surface shadow_projection snowfall flake_texture
                           lamp_halos lens_assets sky_panels snow_glints snow_crust deck_clearance
                           powder_field powder_geometry board_coating tree_snow rider_coating)
        add_executable(test_${suite} tests/${suite}.cpp)
        target_link_libraries(test_${suite} PRIVATE boarder_lighting)
        add_test(NAME ${suite} COMMAND test_${suite})
    endforeach()
    # Tests that render offscreen, run on Mesa's software drivers (not the graphics card). They are skipped
    # when Mesa has no driver for a backend: exit 77, or no lavapipe manifest for tests/mesa-display.sh.
    set(gpu_tests compute powder_flow powder_cloud powder_plume)
    find_program(XVFB_EXECUTABLE Xvfb)
    foreach(suite IN LISTS gpu_tests)
        add_executable(test_${suite} tests/${suite}.cpp)
        target_link_libraries(test_${suite} PRIVATE boarder_lighting SDL3::SDL3)
        if(XVFB_EXECUTABLE)
            add_test(NAME ${suite} COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/tests/mesa-display.sh" $<TARGET_FILE:test_${suite}>)
            set_tests_properties(${suite} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
                SKIP_REGULAR_EXPRESSION "Set LVP_ICD" ENVIRONMENT "XVFB_EXECUTABLE=${XVFB_EXECUTABLE}")
        endif()
    endforeach()
    file(GLOB test_kernels CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/*.comp)
    hr_embed_kernels(test_compute testKernels ${test_kernels})
    target_sources(test_scenery_detail PRIVATE src/scenery.cpp src/scenery_motion.cpp)
    target_link_libraries(test_scenery_detail PRIVATE boarder_lighting)
    target_sources(test_ride_map PRIVATE src/ride_map.cpp)
    target_sources(test_ride_meters PRIVATE src/ride_meters.cpp)
    target_sources(test_rider_trails PRIVATE src/replay_marks.cpp)
    target_sources(test_snow_glints PRIVATE src/snow_glints.cpp)
    target_link_libraries(test_import PRIVATE LibArchive::LibArchive)
    target_link_libraries(test_media PRIVATE hr_render)
    target_sources(test_sound PRIVATE src/ride_music.cpp src/music_session.cpp)
    target_link_libraries(test_sound PRIVATE SDL3::SDL3 Qt6::Core)
    target_link_options(test_sound PRIVATE "LINKER:--wrap=SDL_BindAudioStream")
    target_link_libraries(test_downhill_sound PRIVATE SDL3::SDL3)
    foreach(suite IN ITEMS desktop_entry display_modes ride_device keyboard_bindings gamepad gamepad_navigation menu_keys replay_snapshot
                           event_standings ceremony_timing network_summary track_validation)
        add_executable(test_${suite} tests/${suite}.cpp)
        target_link_libraries(test_${suite} PRIVATE boarder_launcher SDL3::SDL3)
        add_test(NAME ${suite} COMMAND test_${suite})
    endforeach()
    set_tests_properties(gamepad_navigation PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy" TIMEOUT 20)
    pkg_check_modules(XTest QUIET IMPORTED_TARGET xcb-xtest)
    if(XVFB_EXECUTABLE AND XTest_FOUND)
        add_executable(test_menu_surface tests/menu_surface.cpp)
        target_link_libraries(test_menu_surface PRIVATE boarder_launcher SDL3::SDL3 PkgConfig::Xcb PkgConfig::XTest)
        add_test(NAME menu_surface COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/tests/mesa-display.sh"
            --input-only $<TARGET_FILE:test_menu_surface>)
        set_tests_properties(menu_surface PROPERTIES TIMEOUT 20 ENVIRONMENT "XVFB_EXECUTABLE=${XVFB_EXECUTABLE}")
    endif()
    set(installed_menu_tests club_menu network_flow detail_menu race_loading keyboard_menu menu_press)
    foreach(suite IN ITEMS ${installed_menu_tests} ride_menu)
        add_executable(test_${suite} tests/${suite}.cpp)
        target_link_libraries(test_${suite} PRIVATE boarder_launcher)
    endforeach()
    target_sources(test_ride_menu PRIVATE src/ride_menu.cpp)
    target_link_libraries(test_ride_menu PRIVATE boarder_lighting SDL3::SDL3)
    set(BOARDERZONE_TEST_SOURCE "" CACHE FILEPATH "Optional private original installation or archive for launcher test")
    add_executable(test_ride_schedules tests/ride_schedules.cpp tests/ride_cadence.cpp
        tests/ride_course_schedule.cpp tests/ride_air.cpp tests/ride_braking.cpp tests/ride_recovery_schedule.cpp)
    target_link_libraries(test_ride_schedules PRIVATE boarder_data)
    add_executable(test_judged_ride tests/judged_ride.cpp)
    target_link_libraries(test_judged_ride PRIVATE boarder_game)
    add_executable(test_field_reference tests/field_reference.cpp)
    target_link_libraries(test_field_reference PRIVATE boarder_data)
    add_executable(test_time_reference tests/time_reference.cpp)
    target_link_libraries(test_time_reference PRIVATE boarder_data)
    add_executable(test_rig_catalog tests/rig_catalog.cpp)
    target_link_libraries(test_rig_catalog PRIVATE boarder_data)
    add_executable(test_verify_network_trace tests/verify_network_trace.cpp)
    target_link_libraries(test_verify_network_trace PRIVATE boarder_data)
    if(IS_DIRECTORY "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME ride_schedules COMMAND test_ride_schedules "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME judged_ride COMMAND test_judged_ride "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME rig_catalog COMMAND test_rig_catalog "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME rider_body_fit COMMAND test_rider_body "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME verify_network_trace COMMAND test_verify_network_trace "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME installed_trick_venues COMMAND test_track_validation "${BOARDERZONE_TEST_SOURCE}")
        add_test(NAME installed_ride_objects COMMAND test_ride_objects "${BOARDERZONE_TEST_SOURCE}")
    endif()
    if(BOARDERZONE_TEST_SOURCE)
        foreach(suite IN LISTS installed_menu_tests)
            add_test(NAME ${suite} COMMAND test_${suite} "${BOARDERZONE_TEST_SOURCE}")
        endforeach()
        add_test(NAME ride_menu COMMAND test_ride_menu "${BOARDERZONE_TEST_SOURCE}")
        set_tests_properties(ride_menu PROPERTIES TIMEOUT 30 ENVIRONMENT
            "QT_QPA_PLATFORM=offscreen;SDL_VIDEO_DRIVER=offscreen;__EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json;LIBGL_ALWAYS_SOFTWARE=1;LP_NUM_THREADS=1")
        add_executable(test_launcher tests/launcher.cpp)
        target_link_libraries(test_launcher PRIVATE boarder_launcher)
        add_test(NAME launcher COMMAND test_launcher "${BOARDERZONE_TEST_SOURCE}")
        set_tests_properties(launcher ${installed_menu_tests} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_AUDIO_DRIVER=dummy" TIMEOUT 60)
    endif()
endif()

install(TARGETS boarderzone-native RUNTIME DESTINATION bin)
install(FILES LICENSE THIRD_PARTY.md DESTINATION share/licenses/boarderzone-native)
install(FILES third_party/hotrod/volk/LICENSE.md DESTINATION share/licenses/boarderzone-native RENAME volk-MIT.md)
install(FILES packaging/io.github.sergen213.BoarderZoneNative.desktop DESTINATION share/applications)
install(FILES packaging/io.github.sergen213.BoarderZoneNative.svg DESTINATION share/icons/hicolor/scalable/apps)
