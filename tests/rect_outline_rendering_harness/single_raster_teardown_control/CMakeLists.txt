cmake_minimum_required(VERSION 3.25)
project(WallpaperHUDRectSingleRasterTeardownControl LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT DEFINED HUD_RECT_SOURCE)
    message(FATAL_ERROR "Explicit frozen current native source and Windows/MSVC required")
endif()
file(TO_CMAKE_PATH "${HUD_RECT_SOURCE}" HUD_RECT_SOURCE)
set(CMAKE_OBJECT_PATH_MAX 220)
# One fresh target; all current native ABI consumers compile together. No old
# support binary, product target, profile or BuildInfo is imported or written.
add_executable(RectOutlineSingleRasterTeardownControl
    ../single_raster_teardown_control.cpp
    "${HUD_RECT_SOURCE}/src/native/domains/rendering/renderer.cpp"
    "${HUD_RECT_SOURCE}/src/native/logging_system.cpp"
    "${HUD_RECT_SOURCE}/src/native/domains/rendering/text_runtime.cpp"
    "${HUD_RECT_SOURCE}/src/native/domains/rendering/text_render.cpp")
target_compile_features(RectOutlineSingleRasterTeardownControl PRIVATE cxx_std_20)
target_compile_options(RectOutlineSingleRasterTeardownControl PRIVATE /utf-8 /W4 /permissive- /EHsc /showIncludes)
target_compile_definitions(RectOutlineSingleRasterTeardownControl PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000A HUD_DISTRIBUTION_BUILD=0)
target_include_directories(RectOutlineSingleRasterTeardownControl PRIVATE "${HUD_RECT_SOURCE}/src"
    "${HUD_RECT_SOURCE}/src/third_party" "${HUD_RECT_SOURCE}/src/native")
target_link_libraries(RectOutlineSingleRasterTeardownControl PRIVATE windowsapp dwmapi dwrite d2d1 dcomp dxguid
    bcrypt ole32 shell32 d3d11 dxgi windowscodecs uuid user32)
