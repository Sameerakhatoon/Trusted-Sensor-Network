# SPDX-License-Identifier: Apache-2.0
#
# Library targets (section 5.4). Repos 2 and 3 link per-driver targets such as
# bm::flash or bm::can so the bootloader takes only what it needs. The same
# sources build for the host (BM_HOST=1) against the register fakes in
# tests/host/fake, which is how the host unit tests reach driver code.

set(_r ${BM_ROOT_DIR})

# Host builds: ASan and UBSan by default (BM-STD-05, preset host). The
# coverage preset (host-cov) turns them off, because the sanitizers add
# branches that are not in the source and would distort branch coverage.
option(BM_HOST_SANITIZE "Build host tests with ASan and UBSan" ON)
if(BM_HOST)
  if(BM_HOST_SANITIZE)
    set(BM_SANITIZE_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  else()
    set(BM_SANITIZE_FLAGS "")
  endif()
  add_compile_options(-g -O1 ${BM_SANITIZE_FLAGS} --coverage)
  add_link_options(${BM_SANITIZE_FLAGS} --coverage)
  add_compile_definitions(BM_HOST=1)
else()
  add_compile_definitions(BM_HOST=0)
endif()

if(BM_TIMEBASE STREQUAL "TIM2")
  add_compile_definitions(BM_TIMEBASE_TIM2=1)
else()
  add_compile_definitions(BM_TIMEBASE_TIM2=0)
endif()
if(BM_RELEASE)
  add_compile_definitions(BM_RELEASE=1)
else()
  add_compile_definitions(BM_RELEASE=0)
endif()
if(BM_DEBUG_FEATURES AND NOT BM_RELEASE)
  add_compile_definitions(BM_DEBUG_FEATURES=1)
else()
  add_compile_definitions(BM_DEBUG_FEATURES=0)
endif()
if(BM_SPI_SLOW)
  add_compile_definitions(BM_SPI_SLOW=1)
else()
  add_compile_definitions(BM_SPI_SLOW=0)
endif()
add_compile_definitions(BM_LOG_LEVEL=${BM_LOG_LEVEL})

# Register layer, core helpers and board description: every target uses them.
add_library(bm_regs INTERFACE)
target_include_directories(bm_regs INTERFACE
  ${_r}/bsp/regs ${_r}/bsp/core ${_r}/bsp/board ${_r}/bsp/clock)
add_library(bm::regs ALIAS bm_regs)

set(BM_BSP_SOURCES ${_r}/bsp/core/bm_sys.c ${_r}/bsp/core/bm_err.c ${_r}/bsp/core/bm_ring.c
  ${_r}/bsp/core/bm_sbrk.c ${_r}/bsp/board/mb997.c)
if(BM_HOST)
  # On the host the clock module is an ordinary library member, and the
  # register and CPU fakes stand in for the hardware.
  add_library(bm_bsp STATIC ${BM_BSP_SOURCES} ${_r}/bsp/clock/bm_clock.c
    ${_r}/tests/host/fake/regs_fake.c ${_r}/tests/host/fake/cpu_fake.c)
  target_include_directories(bm_bsp PUBLIC ${_r}/tests/host/fake)
else()
  add_library(bm_bsp STATIC ${BM_BSP_SOURCES})
  # The startup objects always link whole: vector table, reset handler, fault
  # entry and the clock tree that Reset_Handler calls.
  add_library(bm_startup OBJECT
    ${_r}/bsp/startup/startup_stm32f407.c
    ${_r}/bsp/startup/fault_entry.S
    ${_r}/bsp/clock/bm_clock.c)
  target_link_libraries(bm_startup PUBLIC bm_regs)
endif()
target_link_libraries(bm_bsp PUBLIC bm_regs)
add_library(bm::bsp ALIAS bm_bsp)

# bm_lib(<name> SOURCES ... [DEPS ...]) -> static library bm_<name>, alias bm::<name>
function(bm_lib name)
  cmake_parse_arguments(L "" "DIR" "SOURCES;DEPS" ${ARGN})
  add_library(bm_${name} STATIC ${L_SOURCES})
  target_include_directories(bm_${name} PUBLIC ${L_DIR})
  target_link_libraries(bm_${name} PUBLIC bm_bsp ${L_DEPS})
  add_library(bm::${name} ALIAS bm_${name})
endfunction()

# Drivers (section 6). Each knows one peripheral and nothing about the board.
bm_lib(nvic   DIR ${_r}/drivers/nvic  SOURCES ${_r}/drivers/nvic/bm_nvic.c)
bm_lib(gpio   DIR ${_r}/drivers/gpio  SOURCES ${_r}/drivers/gpio/bm_gpio.c)
bm_lib(exti   DIR ${_r}/drivers/exti  SOURCES ${_r}/drivers/exti/bm_exti.c DEPS bm_nvic)
foreach(_d dma crc mpu uart spi i2c can tim adc flash wdg rtc pwr)
  if(EXISTS ${_r}/drivers/${_d}/bm_${_d}.c)
    file(GLOB _src ${_r}/drivers/${_d}/*.c)
    if(NOT BM_HOST)
      file(GLOB _asm ${_r}/drivers/${_d}/*.S)
      list(APPEND _src ${_asm})
    endif()
    set(_deps bm_nvic)
    if(_d STREQUAL "uart" OR _d STREQUAL "spi" OR _d STREQUAL "adc")
      list(APPEND _deps bm_dma)
    endif()
    if(_d STREQUAL "i2c" OR _d STREQUAL "spi")
      list(APPEND _deps bm_gpio)
    endif()
    if(_d STREQUAL "pwr")
      list(APPEND _deps bm_exti)
    endif()
    if(_d STREQUAL "flash")
      list(APPEND _deps bm_crc bm_mpu)
    endif()
    bm_lib(${_d} DIR ${_r}/drivers/${_d} SOURCES ${_src} DEPS ${_deps})
  endif()
endforeach()

# Drivers may use the shared low-level drivers (same layer).
foreach(_d uart spi i2c can tim adc flash wdg rtc pwr)
  if(TARGET bm_${_d})
    foreach(_low bm_nvic bm_gpio bm_dma bm_exti bm_tim bm_crc bm_mpu)
      if(TARGET ${_low} AND NOT _low STREQUAL bm_${_d})
        target_link_libraries(bm_${_d} PUBLIC ${_low})
      endif()
    endforeach()
  endif()
endforeach()

# Services: hardware-independent logic built on the drivers.
foreach(_s ring proto log diag sensors supervise time)
  if(EXISTS ${_r}/services/${_s})
    file(GLOB _src ${_r}/services/${_s}/*.c)
    if(_src)
      bm_lib(${_s} DIR ${_r}/services/${_s} SOURCES ${_src})
    endif()
  endif()
endforeach()

macro(bm_link_if tgt)
  foreach(_dep ${ARGN})
    if(TARGET ${_dep})
      target_link_libraries(${tgt} PUBLIC ${_dep})
    endif()
  endforeach()
endmacro()

if(TARGET bm_time)
  bm_link_if(bm_time bm_gpio bm_nvic bm_tim)
endif()
if(TARGET bm_proto)
  bm_link_if(bm_proto bm_nvic)
endif()
if(TARGET bm_log)
  bm_link_if(bm_log bm_proto bm_nvic)
endif()
if(TARGET bm_diag)
  bm_link_if(bm_diag bm_uart bm_flash bm_proto bm_log bm_mpu bm_nvic bm_time bm_wdg)
endif()
if(TARGET bm_sensors)
  bm_link_if(bm_sensors bm_spi bm_i2c bm_exti bm_gpio bm_time)
endif()
if(TARGET bm_supervise)
  bm_link_if(bm_supervise bm_wdg)
  bm_link_if(bm_supervise bm_tim)
  bm_link_if(bm_supervise bm_rtc)
  bm_link_if(bm_supervise bm_pwr)
  bm_link_if(bm_supervise bm_flash)
  bm_link_if(bm_supervise bm_log)
endif()

# Convenience groups.
add_library(bm_drivers INTERFACE)
add_library(bm_services INTERFACE)
foreach(_d nvic gpio exti dma uart spi i2c can tim adc flash wdg rtc pwr mpu crc)
  if(TARGET bm_${_d})
    target_link_libraries(bm_drivers INTERFACE bm_${_d})
  endif()
endforeach()
foreach(_s ring proto log diag sensors supervise time)
  if(TARGET bm_${_s})
    target_link_libraries(bm_services INTERFACE bm_${_s})
  endif()
endforeach()
add_library(bm::drivers ALIAS bm_drivers)
add_library(bm::services ALIAS bm_services)
