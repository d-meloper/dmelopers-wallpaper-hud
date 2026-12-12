include_guard(GLOBAL)

# Signed catalog and package transport. Match the CRT of the consuming host.
function(hud_configure_release_transport)
    if(TARGET wallpaper_hud_release_transport)
        return()
    endif()
    if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
        (CMAKE_CXX_COMPILER_ARCHITECTURE_ID AND NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64"))
        message(FATAL_ERROR "DMeloper's Wallpaper HUD release transport requires Windows x64 and MSVC.")
    endif()

    string(REGEX REPLACE "[/\\\\]cmake$" "" hud_source_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(verify_source "${hud_source_root}/src/content/minisign")
    set(verify_output "${CMAKE_CURRENT_BINARY_DIR}/release-transport-rust")
    set(verify_lib "${verify_output}/x86_64-pc-windows-msvc/release/hud_minisign.lib")
    set(HUD_RELEASE_CARGO cargo.exe CACHE STRING "Cargo executable for the release signature verifier")
    set(verify_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/build-release-verifier.cmake")
    add_custom_command(OUTPUT "${verify_lib}"
        COMMAND "${CMAKE_COMMAND}" "-DHUD_RELEASE_CARGO=${HUD_RELEASE_CARGO}"
            "-DHUD_RELEASE_SOURCE_ROOT=${hud_source_root}" "-DHUD_VERIFY_OUTPUT=${verify_output}"
            "-DHUD_VERIFY_STATIC_CRT=${HUD_DISTRIBUTION_BUILD}"
            -P "${verify_script}"
        DEPENDS "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" "${verify_script}"
            "${verify_source}/Cargo.toml" "${verify_source}/Cargo.lock" "${verify_source}/src/lib.rs"
        COMMENT "Building pinned Minisign verifier" VERBATIM)
    add_custom_target(wallpaper_hud_minisign_build DEPENDS "${verify_lib}")

    foreach(transport_target IN ITEMS wallpaper_hud_release_transport wallpaper_hud_release_transport_fixture)
        add_library(${transport_target} STATIC EXCLUDE_FROM_ALL "${hud_source_root}/src/content/release_transport.cpp")
        add_dependencies(${transport_target} wallpaper_hud_minisign_build)
        target_compile_features(${transport_target} PUBLIC cxx_std_20)
        target_compile_options(${transport_target} PRIVATE /utf-8 /W4 /permissive- /EHsc)
        target_compile_definitions(${transport_target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
            WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_include_directories(${transport_target} PUBLIC "${hud_source_root}/src")
        target_link_libraries(${transport_target} PRIVATE "${verify_lib}" winhttp bcrypt ntdll userenv ws2_32 dbghelp)
    endforeach()
    target_compile_definitions(wallpaper_hud_release_transport_fixture PUBLIC HUD_PUBLIC_CONTENT_TESTING=1)
endfunction()
