cmake_minimum_required(VERSION 3.25)

# The development launcher also builds Release. Only the separate formal USER
# configuration includes the static CRT, from the compiler checks onward.
option(HUD_DISTRIBUTION_BUILD "Configure the formal USER release only" OFF)
include(cmake/runtime.cmake)
set(HUD_RELEASE_PRODUCT_VERSION 1.1.2)
if(HUD_DISTRIBUTION_BUILD)
    set(HUD_PRODUCT_VERSION ${HUD_RELEASE_PRODUCT_VERSION})
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${HUD_USER_RELEASE_CRT}")
    set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Formal USER configurations" FORCE)
else()
    set(HUD_PRODUCT_VERSION 0.0.1)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()
project(WallpaperHUD VERSION ${HUD_PRODUCT_VERSION} LANGUAGES CXX)

option(HUD_CANVAS_POPUP_ENABLED "Prefer the Direct2D canvas context menu" ON)
option(HUD_PUBLIC_CONTENT_FIXTURES "Enable the isolated native public-install fixture" OFF)
if(HUD_PUBLIC_CONTENT_FIXTURES AND NOT HUD_DISTRIBUTION_BUILD)
    message(FATAL_ERROR "The public-install fixture requires the isolated static USER configuration.")
endif()

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "The image probe requires Windows and MSVC v143.")
endif()
if(HUD_DISTRIBUTION_BUILD AND NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
    message(FATAL_ERROR "The formal DMeloper's Wallpaper HUD build requires a Visual Studio x64 configuration.")
endif()

add_library(wallpaper_hud_options INTERFACE)
target_compile_features(wallpaper_hud_options INTERFACE cxx_std_20)
target_compile_options(wallpaper_hud_options INTERFACE /utf-8 /W4 /permissive- /EHsc)
target_compile_definitions(wallpaper_hud_options INTERFACE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00
    HUD_DISTRIBUTION_BUILD=$<BOOL:${HUD_DISTRIBUTION_BUILD}>
)
target_include_directories(wallpaper_hud_options INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src")

include(cmake/particle-baker-signature.cmake)
hud_configure_particle_baker("${CMAKE_CURRENT_SOURCE_DIR}")

add_library(wallpaper_hud_logging STATIC src/native/logging_system.cpp)
target_compile_features(wallpaper_hud_logging PRIVATE cxx_std_20)
target_compile_options(wallpaper_hud_logging PRIVATE /utf-8 /W4 /permissive- /EHsc)
target_compile_definitions(wallpaper_hud_logging PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 HUD_DISTRIBUTION_BUILD=$<BOOL:${HUD_DISTRIBUTION_BUILD}>)
target_include_directories(wallpaper_hud_logging PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/third_party")
# Studio and development tools/tests share the writer. A USER host never links it.
target_link_libraries(wallpaper_hud_options INTERFACE
    "$<$<NOT:$<STREQUAL:$<TARGET_PROPERTY:HUD_CONTENT_HOST>,USER>>:wallpaper_hud_logging>")
include(cmake/host-boundaries.cmake)
hud_apply_runtime_contract()
target_compile_definitions(wallpaper_hud_logging PRIVATE NTDDI_VERSION=${HUD_WINDOWS_NTDDI})

if(HUD_DISTRIBUTION_BUILD AND HUD_APP_UPDATE_CHANNEL STREQUAL "test" AND HUD_PUBLIC_CONTENT_KEY)
    message(FATAL_ERROR "An app-update test build cannot use the official public content key.")
endif()
include(cmake/content.cmake)

set(HUD_PROBE_SOURCE src/native/image_probe.cpp)
set(HUD_DRAG_MONITOR_SOURCE src/native/drag_monitor.cpp)
set(HUD_RUNTIME_SOURCES
    ${HUD_PROBE_SOURCE}
    src/native/hud_context_menu.cpp
    src/native/runtime_lock.cpp
    src/native/domains/editor/edit_mode_controller.inl
    src/native/domains/editor/edit_mode_prefab.hpp
    src/native/domains/editor/edit_mode_scene.hpp
    src/native/domains/editor/edit_mode_source.hpp
    src/native/systems/project_utility_system.cpp
    src/native/systems/project_system.cpp
    src/native/systems/system_resource_system.cpp
    src/native/managers/clock_manager.cpp
    src/native/domains/scene/scene_manager.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp
    src/native/image_assets.cpp
    src/native/domains/rendering/renderer.cpp
    src/native/launch.cpp
    src/native/launch_picker.cpp
    src/native/favorites.cpp
    src/native/domains/persistence/probe_state.cpp
    src/native/domains/editor/selection_overlay.cpp
    src/native/desktop_surface.cpp
    src/native/domains/editor/edit_mode_overlay.cpp
)
set(HUD_STUDIO_SOURCES
    src/native/telemetry.cpp
    ${HUD_DRAG_MONITOR_SOURCE}
    src/native/domains/editor/text_editor.cpp
    src/native/domains/editor/image_editor.cpp
    src/native/block_skin.cpp
    src/native/dev_session.cpp
    src/native/command_line.cpp
)
set(HUD_STUDIO_INCLUDE_SOURCES
    src/native/studio_profile_bootstrap.inl
    src/native/studio_authoring_controller.inl
    src/native/studio_native_controls.inl
    src/native/studio_native_diagnostics.inl
    src/native/studio_native_smoke.inl
    src/native/studio_development_session.inl
    src/native/studio_native_ui_helpers.inl
    src/native/studio_native_messages.inl
    src/native/studio_host_lifecycle.inl
    src/native/studio_library_controller.inl
    src/native/domains/editor/studio_project_edit_controller.inl
    src/native/domains/editor/project_preview_controller.inl
    src/native/domains/editor/text_controller.inl
    src/native/domains/editor/image_shadow_controller.inl
)
set_source_files_properties(${HUD_STUDIO_INCLUDE_SOURCES} PROPERTIES HEADER_FILE_ONLY TRUE)
source_group("HUD Studio Only" FILES ${HUD_STUDIO_SOURCES} ${HUD_STUDIO_INCLUDE_SOURCES})
set(HUD_USER_INCLUDE_SOURCES src/native/user_authoring_adapters.inl)
set_source_files_properties(${HUD_USER_INCLUDE_SOURCES} PROPERTIES HEADER_FILE_ONLY TRUE)
source_group("HUD User Only" FILES ${HUD_USER_INCLUDE_SOURCES})
set(HUD_LIBRARY_SHARED_INCLUDES
    src/native/domains/assets/asset_public_definitions.inl
    src/native/domains/assets/public_preset_library.inl
)
set(HUD_LIBRARY_AUTHORING_INCLUDES src/native/domains/assets/managers/studio_workspace_authoring.inl)
set(HUD_SERVICE_AUTHORING_INCLUDES src/native/domains/assets/studio_library_service_helpers.inl)
set_source_files_properties(${HUD_LIBRARY_SHARED_INCLUDES} ${HUD_LIBRARY_AUTHORING_INCLUDES} ${HUD_SERVICE_AUTHORING_INCLUDES}
    src/native/domains/editor/edit_mode_controller.inl
    PROPERTIES HEADER_FILE_ONLY TRUE)
source_group("HUD Authoring Only" FILES ${HUD_LIBRARY_AUTHORING_INCLUDES} ${HUD_SERVICE_AUTHORING_INCLUDES})
set_property(SOURCE ${HUD_PROBE_SOURCE} tests/native_probe_host.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS HUD_CANVAS_POPUP_ENABLED=$<BOOL:${HUD_CANVAS_POPUP_ENABLED}>)
set(HUD_APP_TARGETS WallpaperHUD)
if(NOT HUD_DISTRIBUTION_BUILD)
    list(APPEND HUD_APP_TARGETS WallpaperHUDStudio)
endif()
foreach(HUD_APP_TARGET IN LISTS HUD_APP_TARGETS)
    if(HUD_APP_TARGET STREQUAL "WallpaperHUDStudio")
        add_executable(${HUD_APP_TARGET} WIN32 ${HUD_RUNTIME_SOURCES} ${HUD_STUDIO_SOURCES}
            ${HUD_STUDIO_INCLUDE_SOURCES} ${HUD_LIBRARY_SHARED_INCLUDES} ${HUD_LIBRARY_AUTHORING_INCLUDES} ${HUD_SERVICE_AUTHORING_INCLUDES})
        target_compile_definitions(${HUD_APP_TARGET} PRIVATE WALLPAPER_HUD_STUDIO=1)
        hud_target_content(${HUD_APP_TARGET} AUTHORING)
    else()
        add_executable(${HUD_APP_TARGET} WIN32 ${HUD_RUNTIME_SOURCES} ${HUD_USER_INCLUDE_SOURCES} ${HUD_LIBRARY_SHARED_INCLUDES}
            src/native/compatibility_case.cpp src/native/compatibility_case.hpp)
        if(NOT HUD_DISTRIBUTION_BUILD)
            set_property(TARGET ${HUD_APP_TARGET} PROPERTY EXCLUDE_FROM_ALL TRUE)
        endif()
        target_compile_definitions(${HUD_APP_TARGET} PRIVATE WALLPAPER_HUD_STUDIO=0)
        hud_target_content(${HUD_APP_TARGET} USER)
    endif()
    target_compile_options(${HUD_APP_TARGET} PRIVATE /bigobj /MP)
    target_link_libraries(${HUD_APP_TARGET} PRIVATE wallpaper_hud_options
        d3d11 dxgi d2d1 dwrite dcomp windowscodecs ole32 uuid shcore
        comctl32 comdlg32 user32 gdi32 shell32 dwmapi pdh bcrypt cabinet dxguid windowsapp
    )
    target_link_options(${HUD_APP_TARGET} PRIVATE
        /MANIFEST:EMBED
        "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/src/native/app.manifest"
    )
endforeach()
if(NOT HUD_DISTRIBUTION_BUILD)
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT WallpaperHUDStudio)
else()
    include(cmake/app-update.cmake)
    hud_configure_app_update(WallpaperHUD)
    target_include_directories(WallpaperHUD PRIVATE "${PROJECT_SOURCE_DIR}/installer/wix")
endif()
include(cmake/builtin-asset.cmake)
include(cmake/settings.cmake)
include(cmake/build-info.cmake)

function(hud_add_library_fixture target source host)
    add_executable(${target} "${source}"
        src/native/domains/assets/library_service.cpp src/native/domains/assets/asset_library.cpp src/native/domains/persistence/probe_state.cpp
        src/native/favorites.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp
        src/native/runtime_lock.cpp ${ARGN})
    target_link_libraries(${target} PRIVATE wallpaper_hud_options
        windowscodecs ole32 uuid shell32 user32 bcrypt cabinet)
    target_link_options(${target} PRIVATE
        /MANIFEST:EMBED "/MANIFESTINPUT:${PROJECT_SOURCE_DIR}/src/native/app.manifest")
    hud_target_content(${target} ${host})
    if(host STREQUAL "AUTHORING")
        target_sources(${target} PRIVATE ${HUD_LIBRARY_AUTHORING_INCLUDES} ${HUD_SERVICE_AUTHORING_INCLUDES})
    else()
        target_compile_definitions(${target} PRIVATE WALLPAPER_HUD_STUDIO=0)
    endif()
endfunction()

if(NOT HUD_DISTRIBUTION_BUILD)
enable_testing()
add_executable(DesktopSurfaceTests tests/desktop_surface_tests.cpp src/native/desktop_surface.cpp)
target_link_libraries(DesktopSurfaceTests PRIVATE wallpaper_hud_options user32 gdi32 shell32 ole32 uuid comctl32 dwmapi)
add_test(NAME DesktopSurfaceTests COMMAND DesktopSurfaceTests)

add_executable(CanvasContextMenuTests tests/domains/editor/canvas_context_menu_tests.cpp src/native/hud_context_menu.cpp)
target_link_libraries(CanvasContextMenuTests PRIVATE wallpaper_hud_options d2d1 dwrite user32 gdi32 ole32)
add_test(NAME CanvasContextMenuTests COMMAND CanvasContextMenuTests)

add_executable(SettingsLoadStateTests tests/domains/settings/settings_load_state_tests.cpp)
target_link_libraries(SettingsLoadStateTests PRIVATE wallpaper_hud_options)
add_test(NAME SettingsLoadStateTests COMMAND SettingsLoadStateTests)
add_executable(SettingsWindowGeometryTests tests/domains/settings/settings_window_geometry_tests.cpp)
target_link_libraries(SettingsWindowGeometryTests PRIVATE wallpaper_hud_options)
add_test(NAME SettingsWindowGeometryTests COMMAND SettingsWindowGeometryTests)
add_executable(SettingsInputExclusionTests tests/domains/settings/settings_input_exclusion_tests.cpp
    src/native/domains/editor/selection_overlay.cpp src/native/desktop_surface.cpp)
target_link_libraries(SettingsInputExclusionTests PRIVATE wallpaper_hud_options user32 gdi32 shell32 ole32 uuid comctl32 dwmapi)
add_test(NAME SettingsInputExclusionTests COMMAND SettingsInputExclusionTests)
set_tests_properties(SettingsInputExclusionTests PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
add_executable(SceneSnapshotPersistenceTests tests/scene_snapshot_persistence_tests.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp src/native/domains/assets/asset_library.cpp)
target_compile_options(SceneSnapshotPersistenceTests PRIVATE /bigobj)
target_link_libraries(SceneSnapshotPersistenceTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 bcrypt windowscodecs cabinet)
hud_target_content(SceneSnapshotPersistenceTests AUTHORING)
add_test(NAME SceneSnapshotPersistenceTests COMMAND SceneSnapshotPersistenceTests "${PROJECT_SOURCE_DIR}/out/ns/scene-snapshot-persistence-$<CONFIG>")
set_tests_properties(SceneSnapshotPersistenceTests PROPERTIES TIMEOUT 30)
add_executable(Migration01StorageTests tests/migration01_storage_tests.cpp tests/migration01_storage_faults.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp)
target_link_libraries(Migration01StorageTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 bcrypt windowscodecs cabinet)
add_test(NAME Migration01StorageTests COMMAND Migration01StorageTests "${PROJECT_SOURCE_DIR}/out/verification-migration01/storage")
set_tests_properties(Migration01StorageTests PROPERTIES TIMEOUT 600)
add_executable(Migration01LibraryTests tests/migration01_library_tests.cpp src/native/domains/assets/asset_library.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp
    ${HUD_LIBRARY_AUTHORING_INCLUDES})
target_link_libraries(Migration01LibraryTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 bcrypt)
add_test(NAME Migration01LibraryTests COMMAND Migration01LibraryTests "${PROJECT_SOURCE_DIR}/out/verification-migration01/library")
set_tests_properties(Migration01LibraryTests PROPERTIES TIMEOUT 600)
add_executable(Migration01ServiceTests tests/migration01_service_tests.cpp src/native/domains/assets/library_service.cpp src/native/domains/assets/asset_library.cpp
    src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp src/native/command_line.cpp
    src/native/runtime_lock.cpp src/native/domains/scene/scene_manager.cpp
    ${HUD_LIBRARY_AUTHORING_INCLUDES} ${HUD_SERVICE_AUTHORING_INCLUDES})
target_link_libraries(Migration01ServiceTests PRIVATE wallpaper_hud_options windowscodecs ole32 uuid shell32 user32 bcrypt cabinet)
target_compile_options(Migration01ServiceTests PRIVATE /bigobj)
add_test(NAME Migration01ServiceTests COMMAND Migration01ServiceTests "${PROJECT_SOURCE_DIR}/out/verification-migration01/service")
set_tests_properties(Migration01ServiceTests PROPERTIES TIMEOUT 180)
foreach(HUD_MIGRATION_TEST Migration01StorageTests Migration01LibraryTests Migration01ServiceTests)
    target_link_options(${HUD_MIGRATION_TEST} PRIVATE /MANIFEST:EMBED "/MANIFESTINPUT:${PROJECT_SOURCE_DIR}/src/native/app.manifest")
endforeach()
add_executable(ObjectGeometryTests tests/domains/scene/object_tests.cpp)
target_link_libraries(ObjectGeometryTests PRIVATE wallpaper_hud_options)
add_test(NAME ObjectGeometryTests COMMAND ObjectGeometryTests)
add_executable(ObjectGraphTests tests/domains/scene/object_graph_tests.cpp)
target_link_libraries(ObjectGraphTests PRIVATE wallpaper_hud_options)
add_test(NAME ObjectGraphTests COMMAND ObjectGraphTests)
add_executable(HoverSessionTests tests/domains/scene/hover_session_tests.cpp)
target_link_libraries(HoverSessionTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME HoverSessionTests COMMAND HoverSessionTests)
add_executable(MonitorPlacementTests tests/domains/scene/monitor_placement_tests.cpp)
target_link_libraries(MonitorPlacementTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME MonitorPlacementTests COMMAND MonitorPlacementTests)
add_executable(PlacementPersistenceTests tests/domains/persistence/placement_persistence_tests.cpp src/native/domains/assets/asset_library.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp
    ${HUD_LIBRARY_AUTHORING_INCLUDES})
target_link_libraries(PlacementPersistenceTests PRIVATE wallpaper_hud_options bcrypt shell32 ole32 uuid user32 windowscodecs cabinet)
target_compile_options(PlacementPersistenceTests PRIVATE /bigobj)
add_test(NAME PlacementPersistenceTests COMMAND PlacementPersistenceTests)
add_executable(MonitorUiTests tests/monitor_ui_tests.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp)
target_link_libraries(MonitorUiTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 gdi32)
add_dependencies(MonitorUiTests WallpaperHUDStudio)
add_test(NAME MonitorUiTests COMMAND MonitorUiTests $<TARGET_FILE:WallpaperHUDStudio>)
set_tests_properties(MonitorUiTests PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
add_executable(MonitorRenderTests tests/domains/rendering/monitor_render_tests.cpp src/native/domains/rendering/renderer.cpp)
target_link_libraries(MonitorRenderTests PRIVATE wallpaper_hud_options d3d11 dxgi d2d1 dcomp ole32 uuid user32 dxguid)
add_test(NAME MonitorRenderTests COMMAND MonitorRenderTests)
add_executable(RenderCompositionCacheTests tests/domains/rendering/render_composition_cache_tests.cpp src/native/domains/rendering/renderer.cpp)
target_link_libraries(RenderCompositionCacheTests PRIVATE wallpaper_hud_options wallpaper_hud_text d3d11 dxgi d2d1 dcomp ole32 uuid user32 dxguid)
add_test(NAME RenderCompositionCacheTests COMMAND RenderCompositionCacheTests)

add_executable(HierarchicalPresentationTests tests/domains/rendering/hierarchical_presentation_tests.cpp)
target_link_libraries(HierarchicalPresentationTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME HierarchicalPresentationTests COMMAND HierarchicalPresentationTests)
set_tests_properties(HierarchicalPresentationTests PROPERTIES TIMEOUT 60)
add_executable(PresentationFrameCacheTests tests/domains/rendering/presentation_frame_cache_tests.cpp)
target_link_libraries(PresentationFrameCacheTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME PresentationFrameCacheTests COMMAND PresentationFrameCacheTests)
add_executable(SpongePresentationIntegrationTests tests/sponge_presentation_integration_tests.cpp
    src/native/domains/assets/asset_library.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp src/native/domains/rendering/renderer.cpp
    ${HUD_LIBRARY_AUTHORING_INCLUDES})
target_compile_definitions(SpongePresentationIntegrationTests PRIVATE WALLPAPER_HUD_STUDIO=1)
target_compile_options(SpongePresentationIntegrationTests PRIVATE /bigobj)
hud_target_content(SpongePresentationIntegrationTests AUTHORING)
target_link_libraries(SpongePresentationIntegrationTests PRIVATE wallpaper_hud_options wallpaper_hud_text
    bcrypt shell32 ole32 uuid user32 windowscodecs cabinet d3d11 dxgi d2d1 dcomp dxguid)
target_link_options(SpongePresentationIntegrationTests PRIVATE /MANIFEST:EMBED
    "/MANIFESTINPUT:${PROJECT_SOURCE_DIR}/src/native/app.manifest")
add_test(NAME SpongePresentationIntegrationTests COMMAND "${CMAKE_COMMAND}"
    "-DHUD_SPONGE_EXE=$<TARGET_FILE:SpongePresentationIntegrationTests>"
    "-DHUD_SPONGE_SOURCE=${PROJECT_SOURCE_DIR}/content/assets/sponge-hud/revisions/r1.dev.40"
    "-DHUD_FIXTURE_PARENT=${PROJECT_SOURCE_DIR}/out/ha-sponge-fixtures"
    -P "${PROJECT_SOURCE_DIR}/tests/run_sponge_presentation_tests.cmake")
set_tests_properties(SpongePresentationIntegrationTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
set(HUD_PRESENTATION_BASELINE_HEADER "" CACHE FILEPATH "Isolated baseline presentation header for the requested timing comparison")
if(HUD_PRESENTATION_BASELINE_HEADER)
    add_executable(HierarchicalPresentationBaseline EXCLUDE_FROM_ALL tests/domains/rendering/hierarchical_presentation_tests.cpp)
    target_compile_definitions(HierarchicalPresentationBaseline PRIVATE
        "HUD_PRESENTATION_BASELINE_HEADER=\"${HUD_PRESENTATION_BASELINE_HEADER}\"")
    target_link_libraries(HierarchicalPresentationBaseline PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
endif()
add_executable(NineSliceDensityTests tests/domains/rendering/nine_slice_density_tests.cpp)
target_link_libraries(NineSliceDensityTests PRIVATE wallpaper_hud_options)
add_test(NAME NineSliceDensityTests COMMAND NineSliceDensityTests)
set(HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER "" CACHE FILEPATH "Isolated original raster header for a requested scale comparison")
if(HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER)
    add_executable(NineSliceDensityBaseline EXCLUDE_FROM_ALL tests/domains/rendering/nine_slice_density_tests.cpp)
    target_compile_definitions(NineSliceDensityBaseline PRIVATE
        "HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER=\"${HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER}\"")
    target_include_directories(NineSliceDensityBaseline PRIVATE "${PROJECT_SOURCE_DIR}/src/native")
    target_link_libraries(NineSliceDensityBaseline PRIVATE wallpaper_hud_options)
endif()
set(HUD_IMAGE_PIXEL_PLACEMENT_SETTLE_BASELINE_HEADER "" CACHE FILEPATH "Isolated original endpoint snapping header for a requested scale comparison")
if(HUD_IMAGE_PIXEL_PLACEMENT_SETTLE_BASELINE_HEADER)
    add_executable(NineSliceDensitySettleBaseline EXCLUDE_FROM_ALL tests/domains/rendering/nine_slice_density_tests.cpp)
    target_compile_definitions(NineSliceDensitySettleBaseline PRIVATE
        "HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER=\"${HUD_IMAGE_PIXEL_PLACEMENT_SETTLE_BASELINE_HEADER}\"")
    target_include_directories(NineSliceDensitySettleBaseline PRIVATE "${PROJECT_SOURCE_DIR}/src/native")
    target_link_libraries(NineSliceDensitySettleBaseline PRIVATE wallpaper_hud_options)
endif()
add_executable(SceneTests tests/scene_tests.cpp src/native/domains/persistence/probe_state.cpp src/native/block_skin.cpp src/native/launch.cpp src/native/favorites.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp)
target_link_libraries(SceneTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 bcrypt windowscodecs cabinet)
add_test(NAME SceneTests COMMAND SceneTests $<TARGET_FILE:LaunchFixture>)
set_tests_properties(SceneTests PROPERTIES TIMEOUT 15)
add_executable(TelemetryMetricTests tests/telemetry_tests.cpp)
target_link_libraries(TelemetryMetricTests PRIVATE wallpaper_hud_options)
add_test(NAME TelemetryMetricTests COMMAND TelemetryMetricTests)
add_executable(IndicatorBarSamplerTests tests/indicator_bar_sampler_tests.cpp src/native/systems/system_resource_system.cpp)
target_link_libraries(IndicatorBarSamplerTests PRIVATE wallpaper_hud_options pdh)
add_test(NAME IndicatorBarSamplerTests COMMAND IndicatorBarSamplerTests)
add_executable(LaunchFixture WIN32 tests/launch_fixture.cpp)
add_dependencies(SceneTests LaunchFixture)
target_link_libraries(LaunchFixture PRIVATE wallpaper_hud_options shell32)
add_executable(LaunchTests tests/launch_tests.cpp src/native/launch.cpp src/native/launch_picker.cpp src/native/favorites.cpp)
target_link_libraries(LaunchTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 windowscodecs)
add_test(NAME LaunchTests COMMAND LaunchTests $<TARGET_FILE:LaunchFixture>)
set_tests_properties(LaunchTests PROPERTIES TIMEOUT 25)
add_executable(ProbeStateTests tests/probe_state_tests.cpp)
target_link_libraries(ProbeStateTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32)
add_dependencies(ProbeStateTests WallpaperHUDStudio)
add_test(NAME ProbeStateTests COMMAND ProbeStateTests $<TARGET_FILE:WallpaperHUDStudio>)

add_executable(AnimationTests tests/domains/animation/animation_tests.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp src/native/domains/rendering/renderer.cpp)
target_link_libraries(AnimationTests PRIVATE wallpaper_hud_options
    d3d11 dxgi d2d1 dcomp windowscodecs ole32 uuid user32 bcrypt cabinet dxguid)
add_test(NAME AnimationTests COMMAND AnimationTests)
set_tests_properties(AnimationTests PROPERTIES TIMEOUT 30)
add_executable(ParticleClipCacheTests tests/particle_clip_cache_tests.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp)
target_link_libraries(ParticleClipCacheTests PRIVATE wallpaper_hud_options
    windowscodecs ole32 uuid user32 bcrypt cabinet)
add_test(NAME ParticleClipCacheTests COMMAND ParticleClipCacheTests
    "${PROJECT_SOURCE_DIR}/.cache/hud-feature-workflow/particle-clip-cache-tests-$<CONFIG>")
set_tests_properties(ParticleClipCacheTests PROPERTIES TIMEOUT 30)
add_executable(ParticleResidencyTests tests/domains/particles/particle_residency_tests.cpp src/native/domains/rendering/renderer.cpp)
target_link_libraries(ParticleResidencyTests PRIVATE wallpaper_hud_options
    d3d11 dxgi d2d1 dcomp windowscodecs ole32 uuid user32 bcrypt cabinet dxguid)
add_test(NAME ParticleResidencyTests COMMAND ParticleResidencyTests)
set_tests_properties(ParticleResidencyTests PROPERTIES TIMEOUT 30)
add_executable(ObjectUpdateScheduleTests tests/domains/scene/object_update_schedule_tests.cpp)
target_link_libraries(ObjectUpdateScheduleTests PRIVATE wallpaper_hud_options user32)
add_test(NAME ObjectUpdateScheduleTests COMMAND ObjectUpdateScheduleTests)
add_executable(ClockManagerScheduleTests tests/domains/scene/clock_manager_schedule_tests.cpp src/native/managers/clock_manager.cpp)
target_link_libraries(ClockManagerScheduleTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME ClockManagerScheduleTests COMMAND ClockManagerScheduleTests)
add_executable(AnimationUiTests tests/animation_ui_tests.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp)
target_link_libraries(AnimationUiTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32)
add_dependencies(AnimationUiTests WallpaperHUDStudio)
add_test(NAME AnimationUiTests COMMAND AnimationUiTests $<TARGET_FILE:WallpaperHUDStudio>)
set_tests_properties(AnimationUiTests PROPERTIES TIMEOUT 35)
add_executable(SceneUiTests tests/scene_ui_tests.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp)
target_link_libraries(SceneUiTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32)
add_dependencies(SceneUiTests WallpaperHUDStudio)
add_test(NAME SceneUiTests COMMAND SceneUiTests $<TARGET_FILE:WallpaperHUDStudio>)
set_tests_properties(SceneUiTests PROPERTIES TIMEOUT 60)
add_executable(DesktopInputUiTests tests/desktop_input_ui_tests.cpp src/native/domains/persistence/probe_state.cpp
    src/native/favorites.cpp src/native/desktop_surface.cpp)
target_link_libraries(DesktopInputUiTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 gdi32 comctl32 dwmapi shcore)
add_dependencies(DesktopInputUiTests WallpaperHUDStudio)
add_test(NAME DesktopInputUiTests COMMAND DesktopInputUiTests $<TARGET_FILE:WallpaperHUDStudio>)
set_tests_properties(DesktopInputUiTests PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
add_executable(DevSessionTests tests/dev_session_tests.cpp src/native/dev_session.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp)
target_link_libraries(DevSessionTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 windowscodecs bcrypt cabinet)
add_dependencies(DevSessionTests WallpaperHUDStudio)
add_test(NAME DevSessionTests COMMAND DevSessionTests $<TARGET_FILE:WallpaperHUDStudio>)
set_tests_properties(DevSessionTests PROPERTIES TIMEOUT 35)
add_executable(EditorUiTests tests/editor_ui_tests.cpp)
target_link_libraries(EditorUiTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 gdi32 dwmapi comctl32)
add_dependencies(EditorUiTests WallpaperHUDStudio LaunchFixture)
add_test(NAME EditorUiTests COMMAND EditorUiTests $<TARGET_FILE:WallpaperHUDStudio> $<TARGET_FILE:LaunchFixture>)

add_executable(RuntimeAuditTests tests/runtime_audit_tests.cpp)
target_link_libraries(RuntimeAuditTests PRIVATE wallpaper_hud_options wallpaper_hud_text)
add_test(NAME RuntimeAuditTests COMMAND RuntimeAuditTests)
add_executable(ItemSurfacePresentationRegressionTests tests/native/item_surface_presentation_regression.cpp)
target_link_libraries(ItemSurfacePresentationRegressionTests PRIVATE wallpaper_hud_options wallpaper_hud_text)
add_test(NAME ItemSurfacePresentationRegressionTests COMMAND ItemSurfacePresentationRegressionTests)
add_executable(PaintOrderInputTests tests/domains/scene/paint_order_input_tests.cpp)
target_link_libraries(PaintOrderInputTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME PaintOrderInputTests COMMAND PaintOrderInputTests)
add_executable(MouseEmphasisDelayTests tests/domains/animation/mouse_emphasis_delay_tests.cpp)
target_link_libraries(MouseEmphasisDelayTests PRIVATE wallpaper_hud_options user32)
add_test(NAME MouseEmphasisDelayTests COMMAND MouseEmphasisDelayTests)
add_executable(EditorRenderOrderTests tests/domains/rendering/editor_render_order_tests.cpp)
target_link_libraries(EditorRenderOrderTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME EditorRenderOrderTests COMMAND EditorRenderOrderTests)
add_executable(ObjectEditorImageGalleryTests tests/object_editor_image_gallery_tests.cpp
    src/native/domains/rendering/image.cpp src/native/image_assets.cpp src/native/particle_clip_cache.cpp)
target_link_libraries(ObjectEditorImageGalleryTests PRIVATE wallpaper_hud_options wallpaper_hud_text
    windowscodecs ole32 uuid shell32 user32 bcrypt cabinet crypt32)
add_test(NAME ObjectEditorImageGalleryTests COMMAND ObjectEditorImageGalleryTests "${PROJECT_SOURCE_DIR}")
add_executable(ManagedObjectOrderTests tests/domains/editor/managed_object_order_tests.cpp)
target_link_libraries(ManagedObjectOrderTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME ManagedObjectOrderTests COMMAND ManagedObjectOrderTests)
add_executable(InputPolicyPersistenceTests tests/input_policy_persistence_tests.cpp
    src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp src/native/domains/rendering/image.cpp
    src/native/particle_clip_cache.cpp src/native/image_assets.cpp)
target_link_libraries(InputPolicyPersistenceTests PRIVATE wallpaper_hud_options
    windowscodecs ole32 uuid shell32 user32 bcrypt cabinet)
add_test(NAME InputPolicyPersistenceTests COMMAND InputPolicyPersistenceTests)
add_executable(HierarchyPointerSelectionTests tests/hierarchy_pointer_selection_tests.cpp)
target_link_libraries(HierarchyPointerSelectionTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME HierarchyPointerSelectionTests COMMAND HierarchyPointerSelectionTests)
add_executable(HudSlotDragContentTests tests/hud_slot_drag_content_tests.cpp
    src/native/domains/assets/asset_library.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp
    src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp
    ${HUD_LIBRARY_AUTHORING_INCLUDES})
target_compile_definitions(HudSlotDragContentTests PRIVATE WALLPAPER_HUD_STUDIO=1)
target_compile_options(HudSlotDragContentTests PRIVATE /bigobj)
hud_target_content(HudSlotDragContentTests AUTHORING)
target_link_libraries(HudSlotDragContentTests PRIVATE wallpaper_hud_options wallpaper_hud_text
    bcrypt shell32 ole32 uuid user32 windowscodecs cabinet)
target_link_options(HudSlotDragContentTests PRIVATE /MANIFEST:EMBED
    "/MANIFESTINPUT:${PROJECT_SOURCE_DIR}/src/native/app.manifest")
add_test(NAME HudSlotDragContentTests COMMAND "${CMAKE_COMMAND}"
    "-DHUD_SLOT_DRAG_EXE=$<TARGET_FILE:HudSlotDragContentTests>"
    "-DHUD_REPOSITORY=${PROJECT_SOURCE_DIR}"
    "-DHUD_FIXTURE_PARENT=${PROJECT_SOURCE_DIR}/out/ha-hierarchy-drag-fixtures"
    -P "${PROJECT_SOURCE_DIR}/tests/run_hud_slot_drag_content_tests.cmake")
set_tests_properties(HudSlotDragContentTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_executable(SlotGroupHoverTests tests/domains/scene/slot_group_hover_tests.cpp)
target_link_libraries(SlotGroupHoverTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME SlotGroupHoverTests COMMAND SlotGroupHoverTests)
add_executable(SlotPresentationCacheTests tests/domains/rendering/slot_presentation_cache_tests.cpp)
target_link_libraries(SlotPresentationCacheTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_test(NAME SlotPresentationCacheTests COMMAND SlotPresentationCacheTests)
if(DEFINED HUD_SLOT_GROUP_HOVER_BASELINE_HEADER)
    add_executable(SlotGroupHoverBaseline EXCLUDE_FROM_ALL tests/domains/scene/slot_group_hover_tests.cpp)
    target_compile_definitions(SlotGroupHoverBaseline PRIVATE
        HUD_SLOT_GROUP_HOVER_BASELINE_HEADER="${HUD_SLOT_GROUP_HOVER_BASELINE_HEADER}")
    target_include_directories(SlotGroupHoverBaseline PRIVATE "${PROJECT_SOURCE_DIR}/src/native/systems")
    target_link_libraries(SlotGroupHoverBaseline PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
endif()
if(DEFINED HUD_SLOT_GROUP_HOVER_POSITION_BASELINE_HEADER)
    add_executable(SlotGroupHoverPositionBaseline EXCLUDE_FROM_ALL tests/domains/scene/slot_group_hover_tests.cpp)
    target_compile_definitions(SlotGroupHoverPositionBaseline PRIVATE
        HUD_SLOT_GROUP_HOVER_BASELINE_HEADER="${HUD_SLOT_GROUP_HOVER_POSITION_BASELINE_HEADER}")
    target_include_directories(SlotGroupHoverPositionBaseline PRIVATE "${PROJECT_SOURCE_DIR}/src/native/systems")
    target_link_libraries(SlotGroupHoverPositionBaseline PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
endif()
add_executable(SlotHoverCostTests EXCLUDE_FROM_ALL tests/domains/scene/slot_hover_cost_tests.cpp)
target_link_libraries(SlotHoverCostTests PRIVATE wallpaper_hud_options wallpaper_hud_text user32)
add_executable(ItemTransferAuditTests tests/domains/scene/item_transfer_audit_tests.cpp)
target_link_libraries(ItemTransferAuditTests PRIVATE wallpaper_hud_options)
add_test(NAME ItemTransferAuditTests COMMAND ItemTransferAuditTests)
add_executable(ItemDragUiAuditTests tests/item_drag_ui_audit_tests.cpp
    src/native/domains/persistence/probe_state.cpp src/native/dev_session.cpp src/native/favorites.cpp)
target_link_libraries(ItemDragUiAuditTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32)
add_dependencies(ItemDragUiAuditTests WallpaperHUDStudio)
add_test(NAME ItemDragUiAuditTests COMMAND ItemDragUiAuditTests $<TARGET_FILE:WallpaperHUDStudio>)
set_tests_properties(ItemDragUiAuditTests PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

add_executable(RectangularInputTests tests/rectangular_input_tests.cpp)
target_link_libraries(RectangularInputTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 gdi32 windowscodecs)
add_dependencies(RectangularInputTests WallpaperHUDStudio)
add_test(NAME RectangularInputTests COMMAND RectangularInputTests $<TARGET_FILE:WallpaperHUDStudio> "${PROJECT_SOURCE_DIR}/out/verification-rectangle-input/native")

add_executable(RealGifVerification tests/real_gif_verification.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp src/native/domains/rendering/renderer.cpp)
target_link_libraries(RealGifVerification PRIVATE wallpaper_hud_options
    d3d11 dxgi d2d1 dcomp windowscodecs ole32 uuid user32 bcrypt cabinet dxguid)

# Test carriers compile the actual Probe and monitor implementation. Fixtures
# opt into bounded desktop/metric isolation; normal product targets and their
# executable entry points and supported commands are unchanged.
get_target_property(HUD_NATIVE_TEST_SOURCES WallpaperHUDStudio SOURCES)
list(REMOVE_ITEM HUD_NATIVE_TEST_SOURCES ${HUD_PROBE_SOURCE} ${HUD_DRAG_MONITOR_SOURCE})
get_target_property(HUD_NATIVE_TEST_LIBRARIES WallpaperHUDStudio LINK_LIBRARIES)
list(REMOVE_ITEM HUD_NATIVE_TEST_LIBRARIES wallpaper_hud_content wallpaper_hud_content_user)
get_target_property(HUD_NATIVE_TEST_INCLUDES WallpaperHUDStudio INCLUDE_DIRECTORIES)
get_target_property(HUD_NATIVE_TEST_LINK_OPTIONS WallpaperHUDStudio LINK_OPTIONS)
add_library(NativeProbeTestHost OBJECT tests/native_probe_host.cpp tests/native_drag_monitor_host.cpp ${HUD_NATIVE_TEST_SOURCES})
target_compile_definitions(NativeProbeTestHost PRIVATE WALLPAPER_HUD_STUDIO=1)
target_compile_definitions(NativeProbeTestHost PRIVATE HUD_NATIVE_EDIT_METRICS=1)
target_compile_options(NativeProbeTestHost PRIVATE /bigobj)
target_link_libraries(NativeProbeTestHost PUBLIC ${HUD_NATIVE_TEST_LIBRARIES})
hud_target_content(NativeProbeTestHost AUTHORING PUBLIC)
target_include_directories(NativeProbeTestHost PRIVATE ${HUD_NATIVE_TEST_INCLUDES})
add_dependencies(NativeProbeTestHost HUDBuildInfo HUDSettingsUI)
foreach(HUD_NATIVE_TEST EditorUiTests ProbeStateTests RectangularInputTests)
    target_link_libraries(${HUD_NATIVE_TEST} PRIVATE NativeProbeTestHost)
    target_link_options(${HUD_NATIVE_TEST} PRIVATE ${HUD_NATIVE_TEST_LINK_OPTIONS})
endforeach()
set_tests_properties(EditorUiTests ProbeStateTests RectangularInputTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_executable(InteractiveUserEditRuntimeTests tests/interactive_user_edit_runtime_tests.cpp)
target_link_libraries(InteractiveUserEditRuntimeTests PRIVATE wallpaper_hud_options NativeProbeTestHost)
target_link_options(InteractiveUserEditRuntimeTests PRIVATE ${HUD_NATIVE_TEST_LINK_OPTIONS})
add_test(NAME InteractiveUserEditRuntimeTests COMMAND InteractiveUserEditRuntimeTests
    "${PROJECT_SOURCE_DIR}/out/ns/interactive-user-edit-runtime-$<CONFIG>")
set_tests_properties(InteractiveUserEditRuntimeTests PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
add_executable(BatchComponentEditTests tests/batch_component_edit_tests.cpp)
target_link_libraries(BatchComponentEditTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 gdi32 dwmapi comctl32 NativeProbeTestHost)
target_link_options(BatchComponentEditTests PRIVATE ${HUD_NATIVE_TEST_LINK_OPTIONS})
add_test(NAME BatchComponentEditTests COMMAND BatchComponentEditTests)
set_tests_properties(BatchComponentEditTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)

add_executable(ObjectDeletionTests tests/object_deletion_tests.cpp)
target_compile_definitions(ObjectDeletionTests PRIVATE WALLPAPER_HUD_STUDIO=1)
hud_target_content(ObjectDeletionTests AUTHORING)
target_link_libraries(ObjectDeletionTests PRIVATE wallpaper_hud_options NativeProbeTestHost)
target_link_options(ObjectDeletionTests PRIVATE ${HUD_NATIVE_TEST_LINK_OPTIONS})
add_test(NAME ObjectDeletionTests COMMAND ObjectDeletionTests
    "${PROJECT_SOURCE_DIR}/out/ns/object-deletion/$<CONFIG>")
set_tests_properties(ObjectDeletionTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)

add_executable(EditModePrefabTests tests/domains/editor/edit_mode_prefab_tests.cpp)
add_executable(EditModeSceneTests tests/edit_mode_scene_tests.cpp)
add_executable(DetailSceneTests tests/detail_scene_tests.cpp)
target_compile_definitions(DetailSceneTests PRIVATE WALLPAPER_HUD_STUDIO=1)
hud_target_content(DetailSceneTests AUTHORING)
add_executable(EditOriginAssetTests tests/edit_origin_asset_tests.cpp)
foreach(HUD_EDIT_MODE_TEST IN ITEMS EditModePrefabTests EditModeSceneTests DetailSceneTests EditOriginAssetTests)
    target_link_libraries(${HUD_EDIT_MODE_TEST} PRIVATE wallpaper_hud_options NativeProbeTestHost)
    target_link_options(${HUD_EDIT_MODE_TEST} PRIVATE ${HUD_NATIVE_TEST_LINK_OPTIONS})
endforeach()
add_test(NAME EditModePrefabTests COMMAND EditModePrefabTests)
add_test(NAME EditModeSceneTests COMMAND EditModeSceneTests)
add_test(NAME DetailSceneTests COMMAND DetailSceneTests)
add_test(NAME EditOriginAssetTests COMMAND EditOriginAssetTests "${PROJECT_SOURCE_DIR}")
set_tests_properties(EditModeSceneTests EditOriginAssetTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)

add_executable(NativeStudioSeparationTests tests/native_studio_separation_tests.cpp)
target_link_libraries(NativeStudioSeparationTests PRIVATE wallpaper_hud_options NativeProbeTestHost)
target_link_options(NativeStudioSeparationTests PRIVATE ${HUD_NATIVE_TEST_LINK_OPTIONS})
add_test(NAME NativeStudioSeparationTests COMMAND NativeStudioSeparationTests "${PROJECT_SOURCE_DIR}/out/ns/f/native-api")
set_tests_properties(NativeStudioSeparationTests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE
    ENVIRONMENT "DMH_SETTINGS_DEV_URL=")

hud_add_library_fixture(NativeUserLibraryFixtureSetup tests/native_user_library_tests.cpp AUTHORING)
hud_add_library_fixture(NativeUserLibraryTests tests/native_user_library_tests.cpp USER)
target_compile_options(NativeUserLibraryTests PRIVATE /bigobj)
hud_add_library_fixture(NativePackEditorBindingsTests tests/native_user_library_tests.cpp AUTHORING)
target_compile_definitions(NativePackEditorBindingsTests PRIVATE WALLPAPER_HUD_STUDIO=1)
# Keep the historical fixtures available as explicit targets.
set_target_properties(NativeUserLibraryFixtureSetup NativeUserLibraryTests NativePackEditorBindingsTests
    PROPERTIES EXCLUDE_FROM_ALL TRUE)
hud_add_library_fixture(NativeAssetUpdateAllFixtureSetup tests/native_asset_update_all_tests.cpp AUTHORING
    src/native/domains/scene/scene_manager.cpp)
hud_add_library_fixture(NativeAssetUpdateAllTests tests/native_asset_update_all_tests.cpp USER
    src/native/domains/scene/scene_manager.cpp)
target_compile_options(NativeAssetUpdateAllFixtureSetup PRIVATE /bigobj)
target_compile_options(NativeAssetUpdateAllTests PRIVATE /bigobj)
hud_add_library_fixture(NativeAssetPermanentDeleteTests tests/native_asset_permanent_delete_tests.cpp AUTHORING
    src/native/domains/scene/scene_manager.cpp)
target_compile_definitions(NativeAssetPermanentDeleteTests PRIVATE WALLPAPER_HUD_STUDIO=1)
target_compile_options(NativeAssetPermanentDeleteTests PRIVATE /bigobj)
target_link_libraries(NativeAssetPermanentDeleteTests PRIVATE wallpaper_hud_text)
add_test(NAME NativeAssetPermanentDeleteTests COMMAND NativeAssetPermanentDeleteTests
    "${CMAKE_CURRENT_BINARY_DIR}/native-asset-purge-regression-$<CONFIG>")
add_test(NAME NativePackEditorBindingsTests COMMAND "${CMAKE_COMMAND}"
    "-DHUD_PACK_EDITOR_EXE=$<TARGET_FILE:NativePackEditorBindingsTests>"
    "-DHUD_FIXTURE_PARENT=${PROJECT_SOURCE_DIR}/out/ns"
    -P "${PROJECT_SOURCE_DIR}/tests/run_pack_editor_bindings_tests.cmake")
set_tests_properties(NativePackEditorBindingsTests PROPERTIES TIMEOUT 130 RUN_SERIAL TRUE DISABLED TRUE)
add_test(NAME NativeUserLibraryTests COMMAND "${CMAKE_COMMAND}"
    "-DHUD_SETUP_EXE=$<TARGET_FILE:NativeUserLibraryFixtureSetup>"
    "-DHUD_USER_EXE=$<TARGET_FILE:NativeUserLibraryTests>"
    "-DHUD_FIXTURE_PARENT=${PROJECT_SOURCE_DIR}/out/ns/f"
    -P "${PROJECT_SOURCE_DIR}/tests/run_native_user_library_tests.cmake")
set_tests_properties(NativeUserLibraryTests PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE DISABLED TRUE)

add_executable(StudioQuickPanelsTests tests/studio_quick_panels_tests.cpp)
target_link_libraries(StudioQuickPanelsTests PRIVATE wallpaper_hud_options user32 gdi32 comctl32)
add_test(NAME StudioQuickPanelsTests COMMAND StudioQuickPanelsTests)
set_tests_properties(StudioQuickPanelsTests PROPERTIES TIMEOUT 60)
add_executable(AssetScriptEditTests tests/domains/assets/asset_script_edit_tests.cpp)
target_link_libraries(AssetScriptEditTests PRIVATE wallpaper_hud_options user32)
add_test(NAME AssetScriptEditTests COMMAND AssetScriptEditTests)
set_tests_properties(AssetScriptEditTests PROPERTIES TIMEOUT 60)

add_executable(ObjectInputDefaultsTests tests/object_input_defaults_tests.cpp
    src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp src/native/domains/rendering/image.cpp src/native/particle_clip_cache.cpp src/native/image_assets.cpp)
target_compile_definitions(ObjectInputDefaultsTests PRIVATE WALLPAPER_HUD_STUDIO=1)
hud_target_content(ObjectInputDefaultsTests AUTHORING)
target_link_libraries(ObjectInputDefaultsTests PRIVATE wallpaper_hud_options
    windowscodecs ole32 uuid shell32 user32 bcrypt cabinet)
add_test(NAME ObjectInputDefaultsTests COMMAND ObjectInputDefaultsTests
    "${PROJECT_SOURCE_DIR}/out/ns/object-input-defaults-$<CONFIG>")
set_tests_properties(ObjectInputDefaultsTests PROPERTIES TIMEOUT 60)

# Existing direct state consumers explicitly retain the authoring host. A new
# state consumer without an explicit binding is a configuration error.
foreach(HUD_STATE_TARGET IN ITEMS
    Migration01StorageTests Migration01LibraryTests Migration01ServiceTests
    PlacementPersistenceTests MonitorUiTests SceneTests AnimationUiTests
    SceneUiTests DesktopInputUiTests DevSessionTests ItemDragUiAuditTests
    InputPolicyPersistenceTests ManagedObjectOrderTests)
    hud_target_content(${HUD_STATE_TARGET} AUTHORING)
endforeach()
endif()
# Native text/font resources are shared by the app and existing scene consumers.
include(cmake/audio.cmake)
include(cmake/text.cmake)
if(HUD_PUBLIC_CONTENT_FIXTURES)
    hud_add_library_fixture(NativePublicInstallTests tests/distribution/native_public_install_tests.cpp USER)
    set_property(TARGET NativePublicInstallTests PROPERTY EXCLUDE_FROM_ALL TRUE)
    target_compile_options(NativePublicInstallTests PRIVATE /bigobj)
    target_link_libraries(NativePublicInstallTests PRIVATE wallpaper_hud_text)
    hud_target_public_content_fixture(NativePublicInstallTests)
endif()
hud_validate_content_bindings()
