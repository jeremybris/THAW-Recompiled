# thaw - ReXGlue Recompiled Project
#
# The SDK package provides rexglue_project and the rexglue_setup_* functions.

cmake_minimum_required(VERSION 3.25)
project(thaw LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.13.1 REQUIRED CONFIG)
endif ()
rexglue_project(thaw OUTPUT_DIR generated/default)

# Host sources. src/main.cpp stays on the executable.
set(THAW_HOST_SOURCES src/thaw_hooks.cpp src/thaw_menu.cpp src/thaw_aspect.cpp src/thaw_perf.cpp src/thaw_settings.cpp src/thaw_debug.cpp)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(thaw_common OBJECT ${THAW_HOST_SOURCES})
rexglue_setup_host_library(thaw_common)
target_link_libraries(thaw_common PRIVATE SDL3::SDL3 dbghelp psapi)

if (WIN32)
  add_executable(thaw WIN32 src/main.cpp)
else ()
  add_executable(thaw src/main.cpp)
endif ()

rexglue_setup_target(thaw)
target_link_libraries(thaw PRIVATE thaw_common)

# A map file names the recompiled function behind an address in a stack or a dump.
target_link_options(thaw PRIVATE "LINKER:/MAP")
