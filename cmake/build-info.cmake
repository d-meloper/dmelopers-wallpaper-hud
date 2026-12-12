# Stamp the executable's native and UI inputs, including uncommitted patches.
# Preserve the header when the inputs have not changed.
set(HUD_BUILD_INFO_HEADER "${PROJECT_BINARY_DIR}/generated/hud_build_info.hpp")
if(HUD_DISTRIBUTION_BUILD)
    file(SHA256 "${PROJECT_BINARY_DIR}/generated/hud_app_update_policy.hpp" HUD_APP_UPDATE_POLICY_SHA256)
    string(SHA256 HUD_BUILD_RELEASE_POLICY_SHA256 "${HUD_APP_UPDATE_POLICY_SHA256}|${HUD_PUBLIC_CONTENT_KEY}")
endif()
add_custom_target(HUDBuildInfo
    COMMAND "${CMAKE_COMMAND}"
        "-DHUD_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        "-DHUD_BUILD_INFO_HEADER=${HUD_BUILD_INFO_HEADER}"
        "-DHUD_PRODUCT_VERSION=${PROJECT_VERSION}"
        "-DHUD_BUILD_CONFIGURATION=$<CONFIG>"
        "-DHUD_BUILD_COMPILER=${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
        "-DHUD_BUILD_MSVC_RUNTIME=${CMAKE_MSVC_RUNTIME_LIBRARY}"
        "-DHUD_BUILD_RELEASE_POLICY_SHA256=${HUD_BUILD_RELEASE_POLICY_SHA256}"
        "-DHUD_DISTRIBUTION_BUILD=${HUD_DISTRIBUTION_BUILD}"
        -P "${PROJECT_SOURCE_DIR}/cmake/write-build-info.cmake"
    BYPRODUCTS "${HUD_BUILD_INFO_HEADER}"
    COMMENT "Preparing DMeloper's Wallpaper HUD build identity" VERBATIM)
foreach(HUD_APP_TARGET IN LISTS HUD_APP_TARGETS)
    add_dependencies(${HUD_APP_TARGET} HUDBuildInfo)
endforeach()
