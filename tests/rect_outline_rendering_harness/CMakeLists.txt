cmake_minimum_required(VERSION 3.25)
project(WallpaperHUDRectOutlineVerification LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT DEFINED HUD_RECT_SOURCE)
    message(FATAL_ERROR "An explicitly captured Windows/MSVC source root is required")
endif()
file(TO_CMAKE_PATH "${HUD_RECT_SOURCE}" HUD_RECT_SOURCE)
set(CMAKE_OBJECT_PATH_MAX 220)
add_library(rect_fixture_options INTERFACE)
target_compile_features(rect_fixture_options INTERFACE cxx_std_20)
target_compile_options(rect_fixture_options INTERFACE /utf-8 /W4 /permissive- /EHsc /showIncludes)
target_compile_definitions(rect_fixture_options INTERFACE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000A HUD_DISTRIBUTION_BUILD=0)
target_include_directories(rect_fixture_options INTERFACE "${HUD_RECT_SOURCE}/src"
    "${HUD_RECT_SOURCE}/src/third_party" "${HUD_RECT_SOURCE}/src/native")
add_executable(RectOutlineRasterTests "${CMAKE_CURRENT_LIST_DIR}/../rect_outline_raster_tests.cpp")
target_link_libraries(RectOutlineRasterTests PRIVATE rect_fixture_options)
if(DEFINED HUD_RECT_EXCERPT_DIR)
    file(TO_CMAKE_PATH "${HUD_RECT_EXCERPT_DIR}" HUD_RECT_EXCERPT_DIR)
    add_executable(RectOutlineHeldGeometry held_geometry.cpp)
    target_include_directories(RectOutlineHeldGeometry PRIVATE "${HUD_RECT_EXCERPT_DIR}")
    target_link_libraries(RectOutlineHeldGeometry PRIVATE rect_fixture_options)
endif()
option(HUD_RECT_NATIVE_STAGED "Compile the explicitly captured staged native renderer" OFF)
if(HUD_RECT_NATIVE_STAGED)
    add_library(rect_fixture_support STATIC
        "${HUD_RECT_SOURCE}/src/native/logging_system.cpp"
        "${HUD_RECT_SOURCE}/src/native/domains/rendering/text_runtime.cpp"
        "${HUD_RECT_SOURCE}/src/native/domains/rendering/text_render.cpp")
    target_link_libraries(rect_fixture_support PUBLIC rect_fixture_options dwrite d2d1 dcomp dxguid bcrypt ole32 shell32)
    add_executable(RectOutlineNativeGate native.cpp "${HUD_RECT_SOURCE}/src/native/domains/rendering/renderer.cpp")
    target_link_libraries(RectOutlineNativeGate PRIVATE rect_fixture_options rect_fixture_support
        windowsapp dwmapi d3d11 dxgi d2d1 dcomp windowscodecs ole32 uuid user32 dxguid)
    add_executable(RectOutlineLifetimeGate lifetime.cpp "${HUD_RECT_SOURCE}/src/native/domains/rendering/renderer.cpp")
    target_link_libraries(RectOutlineLifetimeGate PRIVATE rect_fixture_options rect_fixture_support
        dwmapi d3d11 dxgi d2d1 dcomp windowscodecs ole32 uuid user32 dxguid)
    add_executable(RectOutlineBackingControl backing_control.cpp "${HUD_RECT_SOURCE}/src/native/domains/rendering/renderer.cpp")
    target_link_libraries(RectOutlineBackingControl PRIVATE rect_fixture_options rect_fixture_support
        windowsapp dwmapi d3d11 dxgi d2d1 dcomp windowscodecs ole32 uuid user32 dxguid)
endif()
# No application, BuildInfo, profile or UI target is part of this project.
