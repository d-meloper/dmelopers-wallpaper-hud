# Use the native authoring compiler in the build tree. The app links only the
# resulting resources and never needs a Studio executable or profile.
add_executable(HudBuiltinAssetCompiler EXCLUDE_FROM_ALL
    tools/builtin-asset-compiler.cpp
    src/native/domains/assets/asset_library.cpp
    src/native/domains/persistence/probe_state.cpp
    src/native/domains/rendering/image.cpp
    src/native/favorites.cpp
    src/native/image_assets.cpp
    src/native/particle_clip_cache.cpp
    src/native/runtime_lock.cpp
)
target_compile_definitions(HudBuiltinAssetCompiler PRIVATE HUD_BUILTIN_ASSET_COMPILER=1)
target_compile_options(HudBuiltinAssetCompiler PRIVATE /bigobj)
target_link_libraries(HudBuiltinAssetCompiler PRIVATE wallpaper_hud_options wallpaper_hud_text
    windowscodecs ole32 uuid shell32 user32 bcrypt cabinet)
target_link_options(HudBuiltinAssetCompiler PRIVATE
    /MANIFEST:EMBED "/MANIFESTINPUT:${PROJECT_SOURCE_DIR}/src/native/app.manifest")
hud_target_content(HudBuiltinAssetCompiler AUTHORING)

set(HUD_BUILTIN_ASSET_SOURCE "${PROJECT_SOURCE_DIR}/content/assets/builtin-assets/revisions/r1.dev.40")
set(HUD_BUILTIN_ASSET_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/builtin-assets")
set(HUD_BUILTIN_ASSET_PACKAGE "${HUD_BUILTIN_ASSET_DIRECTORY}/builtin.hudasset")
set(HUD_BUILTIN_ASSET_PIN "${HUD_BUILTIN_ASSET_DIRECTORY}/pin.json")
file(GLOB_RECURSE HUD_BUILTIN_ASSET_INPUTS LIST_DIRECTORIES false CONFIGURE_DEPENDS "${HUD_BUILTIN_ASSET_SOURCE}/*")
set(HUD_BUILTIN_ASSET_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/builtin-asset-sources.txt")
file(GENERATE OUTPUT "${HUD_BUILTIN_ASSET_SOURCE_LIST}" CONTENT "${HUD_BUILTIN_ASSET_INPUTS}\n")
add_custom_command(OUTPUT "${HUD_BUILTIN_ASSET_PACKAGE}" "${HUD_BUILTIN_ASSET_PIN}"
    COMMAND HudBuiltinAssetCompiler "${HUD_BUILTIN_ASSET_SOURCE}" "${HUD_BUILTIN_ASSET_PACKAGE}" "${HUD_BUILTIN_ASSET_PIN}"
    DEPENDS HudBuiltinAssetCompiler "${HUD_BUILTIN_ASSET_SOURCE_LIST}" ${HUD_BUILTIN_ASSET_INPUTS}
    COMMENT "Preparing the application-owned asset package" VERBATIM)
add_custom_target(HUDBuiltinAsset DEPENDS "${HUD_BUILTIN_ASSET_PACKAGE}" "${HUD_BUILTIN_ASSET_PIN}")
