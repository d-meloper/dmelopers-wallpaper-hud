# Runtime requirements are independent of the SDK used to build the program.
set(HUD_RUNTIME_CONTRACT "${CMAKE_CURRENT_SOURCE_DIR}/contracts/runtime.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HUD_RUNTIME_CONTRACT}")
file(READ "${HUD_RUNTIME_CONTRACT}" HUD_RUNTIME_JSON)
string(JSON HUD_MIN_WINDOWS_BUILD GET "${HUD_RUNTIME_JSON}" windows minimumBuild)
string(JSON HUD_WINDOWS_NTDDI GET "${HUD_RUNTIME_JSON}" windows sdkNtddi)
string(JSON HUD_MIN_WEBVIEW2_VERSION GET "${HUD_RUNTIME_JSON}" webView2 minimumVersion)
string(JSON HUD_USER_RELEASE_CRT GET "${HUD_RUNTIME_JSON}" formalUser msvcRuntimeLibrary)
string(JSON HUD_USER_RELEASE_REDISTRIBUTABLE GET "${HUD_RUNTIME_JSON}" formalUser requiresVisualCppRedistributable)
if(NOT HUD_USER_RELEASE_CRT STREQUAL "MultiThreaded" OR HUD_USER_RELEASE_REDISTRIBUTABLE)
    message(FATAL_ERROR "The formal USER runtime contract requires static MSVC CRT without a redistributable.")
endif()

function(hud_apply_runtime_contract)
    target_compile_definitions(wallpaper_hud_options INTERFACE NTDDI_VERSION=${HUD_WINDOWS_NTDDI})
    configure_file("${PROJECT_SOURCE_DIR}/src/native/runtime_values.hpp.in"
        "${PROJECT_BINARY_DIR}/generated/runtime_values.hpp" @ONLY)
    target_include_directories(wallpaper_hud_options INTERFACE "${PROJECT_BINARY_DIR}/generated")
    hud_generate_studio_bootstrap_contract(
        "${PROJECT_SOURCE_DIR}/contracts/studio-bootstrap.json"
        "${PROJECT_SOURCE_DIR}/cmake/studio_bootstrap_contract.hpp.in"
        "${PROJECT_BINARY_DIR}/generated/studio_bootstrap_contract.hpp")
endfunction()
