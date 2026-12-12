cmake_minimum_required(VERSION 3.25)
project(WallpaperHUDAudioIsolated LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "Audio verification uses the supported Windows/MSVC host.")
endif()
get_filename_component(HUD_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(READ "${HUD_SOURCE_ROOT}/contracts/runtime.json" HUD_AUDIO_RUNTIME)
string(JSON HUD_AUDIO_NTDDI GET "${HUD_AUDIO_RUNTIME}" windows sdkNtddi)
add_library(audio_test_options INTERFACE)
target_compile_features(audio_test_options INTERFACE cxx_std_20)
target_compile_options(audio_test_options INTERFACE /utf-8 /W4 /permissive- /EHsc /bigobj)
target_compile_definitions(audio_test_options INTERFACE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=${HUD_AUDIO_NTDDI}
    WALLPAPER_HUD_STUDIO=1 HUD_DISTRIBUTION_BUILD=0)
target_include_directories(audio_test_options INTERFACE "${HUD_SOURCE_ROOT}/src" "${HUD_SOURCE_ROOT}/src/third_party")
add_library(wallpaper_hud_audio_isolated STATIC
    "${HUD_SOURCE_ROOT}/src/native/domains/audio/audio_decode.cpp"
    "${HUD_SOURCE_ROOT}/src/native/audio_assets.cpp"
    "${HUD_SOURCE_ROOT}/src/native/domains/audio/audio_system.cpp")
target_link_libraries(wallpaper_hud_audio_isolated PUBLIC audio_test_options ole32 mfuuid bcrypt uuid user32)
add_executable(AudioDecodeTests "${HUD_SOURCE_ROOT}/tests/audio_decode_tests.cpp")
target_link_libraries(AudioDecodeTests PRIVATE wallpaper_hud_audio_isolated)
if(EXISTS "${HUD_SOURCE_ROOT}/tests/audio_system_tests.cpp")
    add_executable(AudioSystemTests "${HUD_SOURCE_ROOT}/tests/audio_system_tests.cpp")
    target_link_libraries(AudioSystemTests PRIVATE wallpaper_hud_audio_isolated)
endif()
