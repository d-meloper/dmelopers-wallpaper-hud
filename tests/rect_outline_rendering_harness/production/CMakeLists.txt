cmake_minimum_required(VERSION 3.25)
project(WallpaperHUDRectProductionChecks LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT DEFINED HUD_RECT_SOURCE)
    message(FATAL_ERROR "Explicit frozen source and Windows/MSVC required")
endif()
file(TO_CMAKE_PATH "${HUD_RECT_SOURCE}" HUD_RECT_SOURCE)
set(CMAKE_OBJECT_PATH_MAX 220)
function(rect_production_target target fixture source_root)
    add_executable(${target} "${fixture}"
        "${source_root}/src/native/domains/rendering/renderer.cpp"
        "${source_root}/src/native/logging_system.cpp"
        "${source_root}/src/native/domains/rendering/text_runtime.cpp"
        "${source_root}/src/native/domains/rendering/text_render.cpp")
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive- /EHsc /showIncludes /Zi)
    target_link_options(${target} PRIVATE /DEBUG)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
        WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000A HUD_DISTRIBUTION_BUILD=0)
    target_include_directories(${target} PRIVATE "${source_root}/src"
        "${source_root}/src/third_party" "${source_root}/src/native")
    target_link_libraries(${target} PRIVATE windowsapp dwmapi dwrite d2d1 dcomp dxguid
        bcrypt ole32 shell32 d3d11 dxgi windowscodecs uuid user32)
endfunction()
rect_production_target(RectOutlineProductionNative ../production_native.cpp "${HUD_RECT_SOURCE}")
rect_production_target(RectOutlineProductionLifecycle ../production_lifecycle.cpp "${HUD_RECT_SOURCE}")
rect_production_target(RectOutlineProductionLarge ../production_large.cpp "${HUD_RECT_SOURCE}")
rect_production_target(RectOutlineProductionExisting ../production_existing.cpp "${HUD_RECT_SOURCE}")
