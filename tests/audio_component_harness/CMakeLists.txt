cmake_minimum_required(VERSION 3.25)
project(WallpaperHUDAudioComponentIsolated VERSION 0.0.1 LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "Audio component verification requires Windows/MSVC.")
endif()
get_filename_component(HUD_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(READ "${HUD_SOURCE_ROOT}/contracts/runtime.json" HUD_RUNTIME)
string(JSON HUD_AUDIO_NTDDI GET "${HUD_RUNTIME}" windows sdkNtddi)
include("${HUD_SOURCE_ROOT}/cmake/host-boundaries.cmake")
add_library(audio_component_options INTERFACE)
target_compile_features(audio_component_options INTERFACE cxx_std_20)
target_compile_options(audio_component_options INTERFACE /utf-8 /W4 /permissive- /EHsc /bigobj)
target_compile_definitions(audio_component_options INTERFACE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=${HUD_AUDIO_NTDDI}
    WALLPAPER_HUD_STUDIO=1 HUD_DISTRIBUTION_BUILD=0)
target_include_directories(audio_component_options INTERFACE
    "${HUD_SOURCE_ROOT}/src" "${HUD_SOURCE_ROOT}/src/third_party" "${CMAKE_CURRENT_BINARY_DIR}/generated")

# Only the immutable checked-in contract pin is configured. Product version,
# executable stamp, UI, installer and normal launcher scripts are not involved.
file(READ "${HUD_SOURCE_ROOT}/contracts/content/source.json" HUD_CONTENT_SCHEMA_SOURCE)
string(JSON HUD_SCHEMA_COUNT LENGTH "${HUD_CONTENT_SCHEMA_SOURCE}" files)
math(EXPR HUD_SCHEMA_LAST "${HUD_SCHEMA_COUNT}-1")
foreach(INDEX RANGE 0 ${HUD_SCHEMA_LAST})
    string(JSON RELATIVE GET "${HUD_CONTENT_SCHEMA_SOURCE}" files ${INDEX} path)
    string(JSON EXPECTED GET "${HUD_CONTENT_SCHEMA_SOURCE}" files ${INDEX} sha256)
    file(SHA256 "${HUD_SOURCE_ROOT}/contracts/content/${RELATIVE}" ACTUAL)
    if(NOT ACTUAL STREQUAL EXPECTED)
        message(FATAL_ERROR "Staged content schema differs from its source pin: ${RELATIVE}")
    endif()
endforeach()
configure_file("${HUD_SOURCE_ROOT}/src/content/schema_source.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/content_schema_source.hpp" @ONLY)
add_library(wallpaper_hud_content STATIC "${HUD_SOURCE_ROOT}/src/content/content_contract.cpp" "${HUD_SOURCE_ROOT}/src/content/public_catalog.cpp")
hud_configure_content_variant(wallpaper_hud_content AUTHORING)
target_link_libraries(wallpaper_hud_content PRIVATE audio_component_options)
target_compile_definitions(wallpaper_hud_content PRIVATE HUD_CONTENT_HOST_VERSION="0.0.1")

add_library(audio_component_logging STATIC "${HUD_SOURCE_ROOT}/src/native/logging_system.cpp")
target_link_libraries(audio_component_logging PUBLIC audio_component_options)
add_library(audio_component_text STATIC
    "${HUD_SOURCE_ROOT}/src/native/domains/rendering/text_runtime.cpp"
    "${HUD_SOURCE_ROOT}/src/native/domains/rendering/text_render.cpp")
target_link_libraries(audio_component_text PUBLIC audio_component_options audio_component_logging
    dwrite d2d1 dcomp dxguid bcrypt ole32 shell32)
hud_target_content(audio_component_text AUTHORING PUBLIC)
add_library(audio_component_assets STATIC
    "${HUD_SOURCE_ROOT}/src/native/audio_assets.cpp"
    "${HUD_SOURCE_ROOT}/src/native/domains/audio/audio_decode.cpp")
target_link_libraries(audio_component_assets PUBLIC audio_component_options ole32 mfuuid bcrypt uuid user32)

include("${HUD_SOURCE_ROOT}/cmake/particle-baker-signature.cmake")
hud_configure_particle_baker("${HUD_SOURCE_ROOT}")
add_executable(AudioComponentTests "${HUD_SOURCE_ROOT}/tests/audio_component_tests.cpp"
    "${HUD_SOURCE_ROOT}/src/native/domains/assets/asset_library.cpp"
    "${HUD_SOURCE_ROOT}/src/native/domains/persistence/probe_state.cpp"
    "${HUD_SOURCE_ROOT}/src/native/favorites.cpp"
    "${HUD_SOURCE_ROOT}/src/native/domains/rendering/image.cpp"
    "${HUD_SOURCE_ROOT}/src/native/image_assets.cpp"
    "${HUD_SOURCE_ROOT}/src/native/particle_clip_cache.cpp")
hud_target_content(AudioComponentTests AUTHORING)
target_link_libraries(AudioComponentTests PRIVATE audio_component_options audio_component_logging
    audio_component_text audio_component_assets shell32 ole32 uuid user32 bcrypt windowscodecs cabinet)
