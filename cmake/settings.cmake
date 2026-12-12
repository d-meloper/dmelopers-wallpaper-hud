# SDK stays in ignored build dependencies; both app variants use the settings host.
set(HUD_WEBVIEW2_VERSION "1.0.4258.31")
set(HUD_WEBVIEW2_ROOT "${PROJECT_SOURCE_DIR}/out/dependencies/webview2")
if(NOT EXISTS "${HUD_WEBVIEW2_ROOT}/build/native/include/WebView2.h")
    set(HUD_WEBVIEW2_ARCHIVE "${PROJECT_SOURCE_DIR}/out/dependencies/webview2.zip")
    file(MAKE_DIRECTORY "${PROJECT_SOURCE_DIR}/out/dependencies")
    file(DOWNLOAD
        "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${HUD_WEBVIEW2_VERSION}/microsoft.web.webview2.${HUD_WEBVIEW2_VERSION}.nupkg"
        "${HUD_WEBVIEW2_ARCHIVE}"
        EXPECTED_HASH SHA256=56f7f4b8bf9aee4b8efefbbdd4f67d5f74ebd1b100ed0806da71bf76af481aa9
        TLS_VERIFY ON)
    file(ARCHIVE_EXTRACT INPUT "${HUD_WEBVIEW2_ARCHIVE}" DESTINATION "${HUD_WEBVIEW2_ROOT}")
endif()
if(HUD_DISTRIBUTION_BUILD)
    set(HUD_WEBVIEW2_LOADER "${HUD_WEBVIEW2_ROOT}/build/native/x64/WebView2LoaderStatic.lib")
    file(SHA256 "${HUD_WEBVIEW2_LOADER}" HUD_WEBVIEW2_LOADER_SHA256)
    if(NOT HUD_WEBVIEW2_LOADER_SHA256 STREQUAL
        "e66284970876a616c82e7dcda75a17fd46d04827f9de81d4299b8862d34d25d6")
        message(FATAL_ERROR "The x64 WebView2 static loader does not match the pinned SDK.")
    endif()
    set(HUD_RELEASE_WEBVIEW2_VERSION "${HUD_WEBVIEW2_VERSION}" CACHE INTERNAL "Formal USER WebView2 SDK version")
    set(HUD_RELEASE_WEBVIEW2_LOADER_SHA256 "${HUD_WEBVIEW2_LOADER_SHA256}" CACHE INTERNAL "Formal USER WebView2 loader hash")
else()
    set(HUD_WEBVIEW2_LOADER WebView2LoaderStatic)
endif()
if(NOT HUD_NPM)
    find_program(HUD_NPM npm.cmd REQUIRED)
endif()
# Bundled CMake can fail while normalizing a cached find_program result in a Unicode checkout.
if(NOT HUD_SETTINGS_POWERSHELL)
    find_program(HUD_SETTINGS_POWERSHELL powershell.exe REQUIRED)
endif()
set(HUD_SETTINGS_UI_ROOT "${PROJECT_SOURCE_DIR}/ui")
set(HUD_SETTINGS_UI_SCRIPT "${PROJECT_SOURCE_DIR}/tools/settings-ui-build.ps1")
set(HUD_SETTINGS_UI_COMMAND "${HUD_SETTINGS_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
    -File "${HUD_SETTINGS_UI_SCRIPT}" -HudUiProjectRoot "${PROJECT_SOURCE_DIR}" -HudUiNpmCommand "${HUD_NPM}")
set(HUD_SETTINGS_INSTALL_RECEIPT "${HUD_SETTINGS_UI_ROOT}/node_modules/.wallpaper-hud-ci")
set(HUD_SETTINGS_BUNDLE_RECEIPT "${PROJECT_SOURCE_DIR}/out/settings-ui/bundle-complete")
set(HUD_SETTINGS_HTML "${HUD_SETTINGS_UI_ROOT}/dist/index.html")

# Check the installed tree and its toolchain even when source dates are unchanged.
# A valid installation leaves the receipt date untouched.
add_custom_target(HUDSettingsDependencies
    COMMAND ${HUD_SETTINGS_UI_COMMAND} -HudUiMode Prepare
    BYPRODUCTS "${HUD_SETTINGS_INSTALL_RECEIPT}"
    COMMENT "Checking DMeloper's Wallpaper HUD settings UI dependencies" VERBATIM)

file(GLOB_RECURSE HUD_UI_SOURCE LIST_DIRECTORIES false CONFIGURE_DEPENDS "${HUD_SETTINGS_UI_ROOT}/src/*")
set(HUD_SETTINGS_UI_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/settings-ui-sources.txt")
# Track removed and renamed inputs as well as timestamps of surviving inputs.
file(GENERATE OUTPUT "${HUD_SETTINGS_UI_SOURCE_LIST}" CONTENT "${HUD_UI_SOURCE}\n")
add_custom_command(OUTPUT "${HUD_SETTINGS_HTML}" "${HUD_SETTINGS_BUNDLE_RECEIPT}"
    COMMAND ${HUD_SETTINGS_UI_COMMAND} -HudUiMode Bundle
    DEPENDS HUDSettingsDependencies "${HUD_SETTINGS_INSTALL_RECEIPT}"
        "${HUD_SETTINGS_UI_SCRIPT}" "${HUD_SETTINGS_UI_SOURCE_LIST}" ${HUD_UI_SOURCE}
        "${HUD_SETTINGS_UI_ROOT}/index.html" "${HUD_SETTINGS_UI_ROOT}/vite.config.ts"
        "${HUD_SETTINGS_UI_ROOT}/uno.config.ts" "${HUD_SETTINGS_UI_ROOT}/tsconfig.json"
        "${HUD_SETTINGS_UI_ROOT}/NOTICES.md" "${HUD_RUNTIME_CONTRACT}"
        "${PROJECT_SOURCE_DIR}/icon.png"
        "${PROJECT_SOURCE_DIR}/src/content/minisign/LICENSE.minisign-verify"
    COMMENT "Bundling DMeloper's Wallpaper HUD settings UI" VERBATIM)
add_custom_target(HUDSettingsUI DEPENDS "${HUD_SETTINGS_HTML}" "${HUD_SETTINGS_BUNDLE_RECEIPT}")
foreach(HUD_APP_TARGET IN LISTS HUD_APP_TARGETS)
    set(HUD_WINDOWS_PRODUCT_NAME "DMeloper's Wallpaper HUD")
    set(HUD_WINDOWS_FILE_DESCRIPTION "${HUD_WINDOWS_PRODUCT_NAME}")
    if(HUD_APP_TARGET STREQUAL "WallpaperHUDStudio")
        string(APPEND HUD_WINDOWS_FILE_DESCRIPTION " Studio")
    endif()
    set(HUD_WINDOWS_RESOURCES "${CMAKE_CURRENT_BINARY_DIR}/${HUD_APP_TARGET}.rc")
    configure_file("${PROJECT_SOURCE_DIR}/cmake/settings.rc.in" "${HUD_WINDOWS_RESOURCES}" @ONLY)
    set_source_files_properties("${HUD_WINDOWS_RESOURCES}" PROPERTIES OBJECT_DEPENDS
        "${HUD_SETTINGS_HTML};${HUD_BUILTIN_ASSET_PACKAGE};${HUD_BUILTIN_ASSET_PIN};${PROJECT_SOURCE_DIR}/src/native/app.ico;${PROJECT_SOURCE_DIR}/src/native/tray/tray.ico")
    target_sources(${HUD_APP_TARGET} PRIVATE
        src/native/domains/assets/asset_library.cpp src/native/domains/assets/library_service.cpp src/native/domains/settings/settings_system.cpp
        "${HUD_WINDOWS_RESOURCES}")
    target_include_directories(${HUD_APP_TARGET} PRIVATE "${PROJECT_SOURCE_DIR}/src/third_party" "${HUD_WEBVIEW2_ROOT}/build/native/include")
    if(NOT HUD_DISTRIBUTION_BUILD)
        target_link_options(${HUD_APP_TARGET} PRIVATE "/LIBPATH:${HUD_WEBVIEW2_ROOT}/build/native/x64")
    endif()
    target_link_libraries(${HUD_APP_TARGET} PRIVATE "${HUD_WEBVIEW2_LOADER}" shlwapi advapi32 version)
    target_compile_definitions(${HUD_APP_TARGET} PRIVATE HUD_BUILTIN_ASSET_EMBEDDED=1)
    add_dependencies(${HUD_APP_TARGET} HUDSettingsUI HUDBuiltinAsset)
endforeach()
