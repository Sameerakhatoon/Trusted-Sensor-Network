# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.25)

project(stm32_bare_metal VERSION 0.1.0 LANGUAGES C)

set(BM_ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR} CACHE INTERNAL "stm32-bare-metal source root")

if(CMAKE_CROSSCOMPILING)
  set(BM_HOST OFF)
  enable_language(ASM)
else()
  set(BM_HOST ON)
endif()

option(BM_RELEASE "Release image: strip test-automation commands (ADR-012)" OFF)
set(BM_TIMEBASE "SYSTICK" CACHE STRING "Time base backend: SYSTICK or TIM2 (ADR-011)")
set_property(CACHE BM_TIMEBASE PROPERTY STRINGS SYSTICK TIM2)
option(BM_BUILD_TESTS "Build host unit tests" ${PROJECT_IS_TOP_LEVEL})
option(BM_BUILD_APPS "Build the demo and test firmware images" ${PROJECT_IS_TOP_LEVEL})
option(BM_DEBUG_FEATURES "Debug build options: UNALIGN_TRP, DISDEFWBUF, frozen watchdogs" ON)
option(BM_SPI_SLOW "SPI at /64 for logic-analyzer captures" OFF)
set(BM_LOG_LEVEL "2" CACHE STRING "Compile-time log level: 0 error, 1 warn, 2 info, 3 debug")

# Version from git describe at configure time (6.1); a dirty tree gets -dirty.
find_package(Git QUIET)
set(BM_VERSION "v${PROJECT_VERSION}-unknown")
set(BM_SOURCE_DATE_EPOCH "0")
if(GIT_FOUND AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/.git)
  execute_process(COMMAND ${GIT_EXECUTABLE} describe --tags --always --dirty
                  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                  OUTPUT_VARIABLE _desc OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _rc)
  if(_rc EQUAL 0 AND _desc)
    set(BM_VERSION ${_desc})
  endif()
  execute_process(COMMAND ${GIT_EXECUTABLE} log -1 --format=%ct
                  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                  OUTPUT_VARIABLE _sde OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _rc2)
  if(_rc2 EQUAL 0 AND _sde)
    set(BM_SOURCE_DATE_EPOCH ${_sde})
  endif()
endif()
set(ENV{SOURCE_DATE_EPOCH} ${BM_SOURCE_DATE_EPOCH})
message(STATUS "stm32-bare-metal ${BM_VERSION} (host=${BM_HOST}, release=${BM_RELEASE}, timebase=${BM_TIMEBASE})")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Warnings as errors (BM-BLD-07) and path stripping for reproducible builds
# and build IDs (BM-BLD-04): source and build directories both map to fixed
# names in debug information and __FILE__.
set(BM_WARNINGS -Wall -Wextra -Werror -Wshadow -Wdouble-promotion -Wundef -Wcast-align -Wdate-time)
add_compile_options(
  "$<$<COMPILE_LANGUAGE:C>:${BM_WARNINGS}>"
  -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
  -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/bm_targets.cmake)

if(NOT BM_HOST)
  include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/bm_firmware.cmake)
  if(BM_BUILD_APPS)
    add_subdirectory(apps)
  endif()
endif()

if(BM_HOST AND BM_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/host)
endif()
