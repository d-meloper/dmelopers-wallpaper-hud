# Shared by the app and existing native consumers of scenes, assets and renderer.
# Text codecs stay header-only; the font/GPU implementation is linked once.
add_library(wallpaper_hud_text STATIC
    "${PROJECT_SOURCE_DIR}/src/native/domains/rendering/text_runtime.cpp"
    "${PROJECT_SOURCE_DIR}/src/native/domains/rendering/text_render.cpp"
)
target_link_libraries(wallpaper_hud_text PUBLIC wallpaper_hud_options dwrite d2d1 dcomp dxguid bcrypt ole32 shell32)

if(HUD_DISTRIBUTION_BUILD)
    target_link_libraries(WallpaperHUD PRIVATE wallpaper_hud_text)
    return()
endif()

# Keep the trailing text dependency for these native consumers when sources move.
foreach(_hud_text_consumer IN ITEMS
    WallpaperHUD WallpaperHUDStudio
    SceneSnapshotPersistenceTests Migration01StorageTests Migration01LibraryTests Migration01ServiceTests
    PlacementPersistenceTests MonitorRenderTests RenderCompositionCacheTests SpongePresentationIntegrationTests
    SceneTests AnimationTests ParticleClipCacheTests ParticleResidencyTests DevSessionTests
    ObjectEditorImageGalleryTests InputPolicyPersistenceTests HudSlotDragContentTests RealGifVerification
    NativeProbeTestHost NativeUserLibraryFixtureSetup NativeUserLibraryTests NativePackEditorBindingsTests
    NativeAssetUpdateAllFixtureSetup NativeAssetUpdateAllTests ObjectInputDefaultsTests AudioComponentTests)
    target_link_libraries(${_hud_text_consumer} PRIVATE wallpaper_hud_text)
endforeach()
