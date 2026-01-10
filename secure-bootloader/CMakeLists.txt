# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.25)

project(secure_bootloader VERSION 0.2.2 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(TSN_PROFILE "dev" CACHE STRING "Build profile: dev or prod")
set_property(CACHE TSN_PROFILE PROPERTY STRINGS dev prod)
option(TSN_UART_TRANSPORT "Build the COBS UART UDS link" ON)
option(TSN_HIL_HOOKS "Bench hooks for test/hil (fw-hil preset only; never a shipped image)" OFF)
option(TSN_SECURITY_ACCESS "Require UDS SecurityAccess for erase and download" OFF)
option(TSN_SANITIZE "Host: build with ASan and UBSan" OFF)
option(TSN_COVERAGE "Host: build with gcov instrumentation" OFF)
option(TSN_FUZZ "Host: build libFuzzer targets (clang)" OFF)
set(TSN_BS_RECORDS_PER_SECTOR "255" CACHE STRING "Records per metadata sector (EM-05 uses 4)")

if(NOT TSN_PROFILE MATCHES "^(dev|prod)$")
  message(FATAL_ERROR "TSN_PROFILE must be dev or prod")
endif()

include(cmake/warnings.cmake)

if(CMAKE_CROSSCOMPILING)
  # CI-08 reproducible builds: the GNU build ID that repo 1's linker script
  # keeps in flash is a hash over the whole ELF, debug information included,
  # so the source and build directories must not appear in it. Without the
  # maps, two clean builds in different directories differed in exactly the
  # 20 build-ID bytes after the vector table.
  add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}=. -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)
endif()

add_subdirectory(lib)
add_subdirectory(boot)

if(CMAKE_CROSSCOMPILING)
  enable_language(ASM)
  add_subdirectory(firmware)
else()
  enable_testing()
  add_subdirectory(test)
endif()
