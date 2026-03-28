cmake_minimum_required(VERSION 3.20)

project(rtos_internals VERSION 0.1.0 LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# One build directory per target, chosen by the preset:
#   host        unit tests with the simulation port, sanitizers and coverage
#   qemu-an386  tk on QEMU mps2-an386 (Cortex-M4F)
#   qemu-rv32   tk on QEMU virt (RV32IMAC)
#   stm32f407   tk demos and the FreeRTOS product firmware for the Discovery
set(RI_TARGET "host" CACHE STRING "host | qemu-an386 | qemu-rv32 | stm32f407")
set_property(CACHE RI_TARGET PROPERTY STRINGS host qemu-an386 qemu-rv32 stm32f407)

set(RI_WARNINGS -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -Werror)

include(cmake/tk.cmake)

# One Python for the generators, the signing step and the pytest suites: the
# shared venv when it exists, otherwise python3 on the PATH (CI installs
# requirements.txt there). -DRI_PYTHON=<path> overrides both.
find_program(RI_PYTHON NAMES python3 HINTS $ENV{HOME}/embedded/.venv/bin NO_DEFAULT_PATH)
if(NOT RI_PYTHON)
  find_program(RI_PYTHON NAMES python3)
endif()

if(RI_TARGET STREQUAL "host")
  enable_testing()
  add_subdirectory(tests/host)
  if(EXISTS ${CMAKE_SOURCE_DIR}/tests/tools/CMakeLists.txt)
    add_subdirectory(tests/tools)
  endif()
elseif(RI_TARGET STREQUAL "qemu-an386")
  enable_testing()
  add_subdirectory(boards/mps2-an386)
  add_subdirectory(tests/qemu)
elseif(RI_TARGET STREQUAL "qemu-rv32")
  enable_testing()
  add_subdirectory(boards/qemu-virt-rv32)
  add_subdirectory(tests/rv)
elseif(RI_TARGET STREQUAL "stm32f407")
  enable_testing()
  add_subdirectory(boards/stm32f407-disc1)
  add_subdirectory(app)
  add_subdirectory(demos)
else()
  message(FATAL_ERROR "unknown RI_TARGET ${RI_TARGET}")
endif()
