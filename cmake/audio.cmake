# Shared native mechanism: no per-object engine and no import-table dependency
# on Media Foundation/XAudio DLLs. Missing optional media affects audio only.
add_library(wallpaper_hud_audio STATIC
    "${PROJECT_SOURCE_DIR}/src/native/domains/audio/audio_decode.cpp"
    "${PROJECT_SOURCE_DIR}/src/native/audio_assets.cpp"
    "${PROJECT_SOURCE_DIR}/src/native/domains/audio/audio_system.cpp")
target_compile_features(wallpaper_hud_audio PRIVATE cxx_std_20)
target_compile_options(wallpaper_hud_audio PRIVATE /utf-8 /W4 /permissive- /EHsc)
target_compile_definitions(wallpaper_hud_audio PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=${HUD_WINDOWS_NTDDI})
target_include_directories(wallpaper_hud_audio PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/third_party")
target_link_libraries(wallpaper_hud_audio PUBLIC ole32 mfuuid bcrypt uuid user32)
# Existing state/library consumers may now import or retain managed audio.
# This target intentionally does not depend on wallpaper_hud_options itself.
target_link_libraries(wallpaper_hud_options INTERFACE wallpaper_hud_audio)

if(HUD_DISTRIBUTION_BUILD)
    return()
endif()

add_executable(AudioSystemTests tests/audio_system_tests.cpp)
target_link_libraries(AudioSystemTests PRIVATE wallpaper_hud_options)
add_test(NAME AudioSystemTests COMMAND AudioSystemTests)
set_tests_properties(AudioSystemTests PROPERTIES TIMEOUT 60)
add_test(NAME AudioNativeOutputTests COMMAND AudioSystemTests --native "${PROJECT_SOURCE_DIR}/out/audio-verification/native-$<CONFIG>")
set_tests_properties(AudioNativeOutputTests PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)

add_executable(AudioDecodeTests tests/audio_decode_tests.cpp)
target_link_libraries(AudioDecodeTests PRIVATE wallpaper_hud_options)
add_test(NAME AudioDecodeTests COMMAND AudioDecodeTests "${PROJECT_SOURCE_DIR}/out/audio-verification/decode-$<CONFIG>")
set_tests_properties(AudioDecodeTests PROPERTIES TIMEOUT 60)

add_executable(AudioComponentTests tests/audio_component_tests.cpp
    src/native/domains/assets/asset_library.cpp src/native/domains/persistence/probe_state.cpp src/native/favorites.cpp
    ${HUD_LIBRARY_AUTHORING_INCLUDES})
target_link_libraries(AudioComponentTests PRIVATE wallpaper_hud_options shell32 ole32 uuid user32 bcrypt)
hud_target_content(AudioComponentTests AUTHORING)
add_test(NAME AudioComponentTests COMMAND AudioComponentTests "${PROJECT_SOURCE_DIR}/out/audio-verification/component-$<CONFIG>")
set_tests_properties(AudioComponentTests PROPERTIES TIMEOUT 120)

# The installed codec fixture generator is verification tooling only. Product
# builds do not require Python/FFmpeg; the native WAV tests above remain usable.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT HUD_AUDIO_FFMPEG_EXECUTABLE)
    find_program(HUD_AUDIO_FFMPEG_EXECUTABLE NAMES ffmpeg)
endif()
if(Python3_Interpreter_FOUND AND HUD_AUDIO_FFMPEG_EXECUTABLE)
    set(_hud_audio_fixtures "${PROJECT_SOURCE_DIR}/out/audio-verification/codec-fixtures")
    add_test(NAME AudioCodecFixtures COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/audio_fixture_generator.py" "${_hud_audio_fixtures}")
    set_tests_properties(AudioCodecFixtures PROPERTIES FIXTURES_SETUP AudioCodecFixtures TIMEOUT 60)
    add_test(NAME AudioNativeFormatTests COMMAND AudioDecodeTests
        "${PROJECT_SOURCE_DIR}/out/audio-verification/formats-$<CONFIG>" "${_hud_audio_fixtures}")
    set_tests_properties(AudioNativeFormatTests PROPERTIES FIXTURES_REQUIRED AudioCodecFixtures TIMEOUT 60)
    unset(_hud_audio_fixtures)
endif()
