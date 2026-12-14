# RumbleRosesReX - ReXGlue Recompiled Project
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(rumble_roses_xx LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(generated/rexglue.cmake)

# Sources
set(RUMBLEROSESXX_SOURCES
    src/main.cpp
    src/rumble_roses_xx_flags.cpp
    src/title_hooks.cpp
)

if(WIN32)
    add_executable(rumble_roses_xx WIN32 ${RUMBLEROSESXX_SOURCES})
else()
    add_executable(rumble_roses_xx ${RUMBLEROSESXX_SOURCES})
endif()

rexglue_setup_target(rumble_roses_xx GPU_PLUGINS xenos)

# Native renderer (cmake/native_renderer.cmake): compiled in, picked at run time with
# rrxx_renderer (default native since RR-NR-12, emulated = fallback). build-game-v010-native.bat sets it (kept in the CMake cache).
option(RRXX_NATIVE_RENDERER "Compile in the native renderer scaffolding (RR-NR-4)" OFF)
option(RRXX_DIRECT_D3D12 "Test renderer-owned D3D12 temporal processing" OFF)
if(RRXX_DIRECT_D3D12 AND NOT (WIN32 AND RRXX_NATIVE_RENDERER AND RRXX_NATIVE_HOOKS AND RRXX_GRAPHICS AND RRXX_GRAPHICS_TEST_MODES))
    message(FATAL_ERROR "RRXX_DIRECT_D3D12 requires Windows, native renderer, native hooks, graphics and graphics test modes")
endif()
if(RRXX_NATIVE_RENDERER)
    include(cmake/native_renderer.cmake)
    rrxx_add_native_renderer(rumble_roses_xx)
endif()
