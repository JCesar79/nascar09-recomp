# nascar09 - ReXGlue Recompiled Project
#
# The SDK package provides rexglue_project and the rexglue_setup_* functions.

cmake_minimum_required(VERSION 3.25)
project(nascar09 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.16.0 REQUIRED CONFIG)
endif ()
rexglue_project(nascar09 OUTPUT_DIR generated/default)

set(PLUME_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/plume EXCLUDE_FROM_ALL)

# Host sources. src/main.cpp stays on the executable.
set(NASCAR09_HOST_SOURCES
  src/nascar09_hooks.cpp
  src/io/native_inflate.cpp
  src/io/native_inflate_hooks.cpp
  src/video/native_vp6.cpp
  src/video/native_vp6_hooks.cpp
  src/audio/rwac_codecs_native.cpp
  src/threading/threading_hooks.cpp
  src/gpu/graphics_hooks.cpp
  src/gpu/native/native_driver.cpp
  src/gpu/native/native_renderer.cpp
  src/gpu/native/imgui_overlay.cpp
  src/gpu/native/d3d9_hooks.cpp
)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(nascar09_common OBJECT ${NASCAR09_HOST_SOURCES})
rexglue_setup_host_library(nascar09_common)

if (WIN32)
  add_executable(nascar09 WIN32 src/main.cpp)
else ()
  add_executable(nascar09 src/main.cpp)
endif ()

rexglue_setup_target(nascar09)
target_link_libraries(nascar09_common PRIVATE plume)
target_link_libraries(nascar09 PRIVATE nascar09_common plume)

if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/shaders/shader_cache.cpp")
  target_sources(nascar09 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/generated/shaders/shader_cache.cpp")
  target_include_directories(nascar09_common PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/generated/shaders")
  target_include_directories(nascar09 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/generated/shaders")
  target_compile_definitions(nascar09_common PRIVATE N09_HAS_SHADER_CACHE=1)
  target_compile_definitions(nascar09 PRIVATE N09_HAS_SHADER_CACHE=1)
endif ()

if (WIN32)
  target_compile_definitions(nascar09_common PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(nascar09 PRIVATE Synchronization d3d12 dxgi)
  target_link_options(nascar09 PRIVATE -Wl,/MAP)
endif ()

if (CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(nascar09_common PRIVATE -march=x86-64-v3 -fno-math-errno)
  if (TARGET nascar09_recompiled)
    target_compile_options(nascar09_recompiled PRIVATE -march=x86-64-v3 -fno-math-errno)
  endif ()
endif ()
