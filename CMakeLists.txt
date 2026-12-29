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
  src/gpu/shader_precompile.cpp
  src/input/input_hooks.cpp
  src/profile/profile_hooks.cpp
  src/ai/ai_hooks.cpp
)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(nascar09_common OBJECT ${NASCAR09_HOST_SOURCES})
rexglue_setup_host_library(nascar09_common)

if (WIN32)
  add_executable(nascar09 WIN32
    src/main.cpp
    src/gpu/native/n09_native_module.cpp
    src/gpu/native/n09_pm4_processor.cpp
    src/gpu/native/n09_d3d12_driver.cpp
    src/gpu/native/n09_shader_translator.cpp
    src/resources/nascar09.rc
  )
else ()
  add_executable(nascar09 src/main.cpp)
endif ()

rexglue_setup_target(nascar09)
target_link_libraries(nascar09 PRIVATE nascar09_common)

if (EXISTS "${CMAKE_SOURCE_DIR}/data/shaders")
  add_custom_command(TARGET nascar09 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      "${CMAKE_SOURCE_DIR}/data/shaders"
      "$<TARGET_FILE_DIR:nascar09>/shaders"
    COMMENT "Copying shader precompile manifests to output directory"
  )
endif ()

# Standalone NASCAR 09 Setup & Settings Launcher (Win32 + Direct2D + SDL3)
if (WIN32)
  get_filename_component(_N09_SDK_ROOT "${rexglue_DIR}/../../.." ABSOLUTE)
  add_executable(nascar09_launcher WIN32
    src/launcher/launcher_config.cpp
    src/launcher/launcher_widgets.cpp
    src/launcher/launcher_main.cpp
    src/resources/nascar09_launcher.rc
  )
  target_include_directories(nascar09_launcher PRIVATE
    src/launcher
    "${_N09_SDK_ROOT}/include"
  )
  target_compile_definitions(nascar09_launcher PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  target_compile_options(nascar09_launcher PRIVATE -O2)
  target_link_libraries(nascar09_launcher PRIVATE
    d2d1 dwrite windowscodecs dxgi ole32 shell32 comdlg32 dwmapi uuid
    "$<$<CONFIG:Debug>:${_N09_SDK_ROOT}/lib/SDL3d.lib>"
    "$<$<CONFIG:RelWithDebInfo>:${_N09_SDK_ROOT}/lib/SDL3rd.lib>"
    "$<$<NOT:$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>>:${_N09_SDK_ROOT}/lib/SDL3.lib>"
  )
endif ()

# Standalone Phase 2A Xenos shader translator offline verifier (DXC SM 6.0 + FXC SM 5.1)
if (WIN32)
  add_executable(n09_shader_verify
    tools/n09_shader_verify.cpp
    src/gpu/native/n09_shader_translator.cpp
  )
  target_include_directories(n09_shader_verify PRIVATE
    src
    "${_N09_SDK_ROOT}/include"
  )
  target_compile_definitions(n09_shader_verify PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  target_compile_options(n09_shader_verify PRIVATE -O2)
  target_link_libraries(n09_shader_verify PRIVATE d3dcompiler)
endif ()

if (WIN32)
  target_compile_definitions(nascar09_common PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(nascar09 PRIVATE Synchronization windowscodecs ole32 dxgi d3d12 d3dcompiler)
  target_link_options(nascar09 PRIVATE -Wl,/MAP)
endif ()

if (CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(nascar09_common PRIVATE -march=x86-64-v3 -fno-math-errno)
  if (TARGET nascar09_recompiled)
    target_compile_options(nascar09_recompiled PRIVATE -march=x86-64-v3 -fno-math-errno)
  endif ()
endif ()
