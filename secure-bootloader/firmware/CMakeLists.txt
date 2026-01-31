# SPDX-License-Identifier: Apache-2.0
#
# Firmware images. Repo 1 (stm32-bare-metal) provides the startup code,
# vector table, clock tree, register layer and the flash, UART and GPIO
# drivers; it is consumed from its local path at a pinned commit until it
# is published (BUILD-BRIEF "consuming another repo before it is released").
include(FetchContent)
# The location defaults to the sibling checkout on the development machine.
# CI, which has no ~/embedded, checks repo 1 out into the workspace and sets
# the TSN_BM_GIT environment variable to point here; the pinned commit below
# does not change. -DTSN_BM_GIT=... on the configure line overrides either.
if(DEFINED ENV{TSN_BM_GIT})
 set(TSN_BM_GIT_DEFAULT "$ENV{TSN_BM_GIT}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../stm32-bare-metal/.git")
 # A sibling checkout, in the monorepo or in ~/embedded, is used as is.
 set(TSN_BM_GIT_DEFAULT "file://${CMAKE_CURRENT_SOURCE_DIR}/../../stm32-bare-metal")
else()
 set(TSN_BM_GIT_DEFAULT "file://$ENV{HOME}/embedded/stm32-bare-metal")
endif()
set(TSN_BM_GIT "${TSN_BM_GIT_DEFAULT}" CACHE STRING "repo 1 location")
set(TSN_BM_COMMIT "v0.9.3" CACHE STRING "pinned repo 1 commit (v0.9.3)")
set(BM_BUILD_APPS OFF CACHE BOOL "" FORCE)
set(BM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BM_RELEASE ON CACHE BOOL "" FORCE)
FetchContent_Declare(stm32_bare_metal GIT_REPOSITORY ${TSN_BM_GIT} GIT_TAG ${TSN_BM_COMMIT})
FetchContent_GetProperties(stm32_bare_metal)
if(NOT stm32_bare_metal_POPULATED)
 FetchContent_Populate(stm32_bare_metal)
 # Only the targets the images link are built (repo 1's other libraries
 # stay out of ALL).
 add_subdirectory(${stm32_bare_metal_SOURCE_DIR} ${stm32_bare_metal_BINARY_DIR} EXCLUDE_FROM_ALL)
endif()
set(TSN_BM_DIR ${stm32_bare_metal_SOURCE_DIR})
message(STATUS "repo 1 (stm32-bare-metal) at ${TSN_BM_COMMIT}: ${TSN_BM_DIR}")

set(TSN_PLATFORM ${CMAKE_SOURCE_DIR}/platform/stm32f407)
set(TSN_PYTHON "${CMAKE_SOURCE_DIR}/.venv/bin/python" CACHE FILEPATH "Python with tsnsign deps")
set(TSN_KEYS ${CMAKE_SOURCE_DIR}/keys/dev)
# 0x8000 (S0 and S1). Only for measuring an oversized build may this be raised.
set(TSN_BL_FLASH_LEN 0x8000 CACHE STRING "bootloader flash region length")

if(TSN_PROFILE STREQUAL "prod")
 set(TSN_PROD_DEF TSN_PROFILE_PROD=1)
else()
 set(TSN_PROD_DEF TSN_PROFILE_PROD=0)
endif()
# The root table comes from lib/ (tsn_root_keys): dev, or the ceremony's
# prod table once it exists (SB-KEY-03).

# ---- the bootloader ---------------------------------------------------------
set(TSN_HAL_SRC ${CMAKE_SOURCE_DIR}/hal/hal_core.c ${CMAKE_SOURCE_DIR}/hal/hal_flash.c
 ${CMAKE_SOURCE_DIR}/hal/hal_can.c ${CMAKE_SOURCE_DIR}/hal/hal_clock.c)
set(TSN_HAL_LIBS bm_gpio bm_bsp tsn_bootstate_bl tsn_transport)
set(TSN_BL_EXTRA)
if(TSN_UART_TRANSPORT)
 # ADR-04 fallback step 1: production builds may drop the UART link.
 list(APPEND TSN_HAL_SRC ${CMAKE_SOURCE_DIR}/hal/hal_uart.c)
 set(TSN_BL_EXTRA ${CMAKE_SOURCE_DIR}/lib/transport/uart_link.c)
 set(TSN_UART_DEF TSN_UART_TRANSPORT=1)
else()
 set(TSN_UART_DEF TSN_UART_TRANSPORT=0)
endif()
add_library(tsn_hal STATIC ${TSN_HAL_SRC})
target_include_directories(tsn_hal PUBLIC ${CMAKE_SOURCE_DIR}/hal)
target_link_libraries(tsn_hal PUBLIC ${TSN_HAL_LIBS})
if(TSN_HIL_HOOKS)
 if(TSN_PROFILE STREQUAL "prod")
 message(FATAL_ERROR "TSN_HIL_HOOKS is for the dev profile only")
 endif()
 set(TSN_HIL_DEF TSN_HIL_HOOKS=1)
 list(APPEND TSN_BL_EXTRA ${CMAKE_SOURCE_DIR}/boot/hil_hooks.c)
else()
 set(TSN_HIL_DEF TSN_HIL_HOOKS=0)
endif()
target_compile_definitions(tsn_hal PUBLIC ${TSN_PROD_DEF} ${TSN_UART_DEF} ${TSN_HIL_DEF})

# ADR-13: the bootloader uses repo 1's register layer, startup code (vector
# table, Reset_Handler, fault entry) and linker template, but not repo 1's
# bm_clock, bm_flash and bm_uart, which do not fit a 30 KB immutable stage
# next to Monocypher; hal/ holds lean equivalents.
add_library(tsn_bl_startup OBJECT ${TSN_BM_DIR}/bsp/startup/startup_stm32f407.c
 ${TSN_BM_DIR}/bsp/startup/fault_entry.S)
target_link_libraries(tsn_bl_startup PUBLIC bm_regs)
target_compile_definitions(tsn_bl_startup PRIVATE BM_HOST=0 BM_RELEASE=1 BM_DEBUG_FEATURES=0)
set(FLASH_ORIGIN 0x08000000)
set(FLASH_LENGTH ${TSN_BL_FLASH_LEN})
set(IMAGE_HEADER_SIZE 0)
set(STACK_SIZE 8192)
set(HEAP_SIZE 0)
set(SRAM2_LENGTH 0x3800)
# repo 1's template reserves 1 KB of SRAM (and of flash, for its load
# image) for .ramfunc; the bootloader has no RAM functions (hal_flash.c
# busy-waits from flash), so the reservation is set to zero here.
file(READ ${TSN_BM_DIR}/bsp/linker/stm32f407.ld.in _bl_ld)
string(REPLACE "__ramfunc_size = 1024;" "__ramfunc_size = 0;" _bl_ld "${_bl_ld}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/bootloader.ld.in "${_bl_ld}")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/bootloader.ld.in ${CMAKE_CURRENT_BINARY_DIR}/bootloader.ld @ONLY)
add_executable(bootloader
 ${CMAKE_SOURCE_DIR}/boot/boot_main.c ${CMAKE_SOURCE_DIR}/boot/handoff.c
 ${CMAKE_SOURCE_DIR}/boot/protect.c ${CMAKE_SOURCE_DIR}/boot/recovery.c
 ${CMAKE_SOURCE_DIR}/boot/links.c ${CMAKE_SOURCE_DIR}/boot/mpu_cfg.c
 ${CMAKE_SOURCE_DIR}/boot/minlibc.c
 ${TSN_BL_EXTRA} $<TARGET_OBJECTS:tsn_bl_startup>)
# SB-SIZE-01: compact mem* routines replace newlib-nano's (828 bytes). The
# flag stops GCC from recognising the loops as memcpy/memset and calling them.
set_source_files_properties(${CMAKE_SOURCE_DIR}/boot/minlibc.c PROPERTIES
 COMPILE_OPTIONS "-fno-tree-loop-distribute-patterns;-fno-builtin")
set_target_properties(bootloader PROPERTIES SUFFIX ".elf"
 LINK_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/bootloader.ld;${TSN_PLATFORM}/bootloader_checks.ld")
target_link_libraries(bootloader PRIVATE tsn_hal tsn_bootcore tsn_uds tsn_image tsn_crypto tsn_root_keys
 tsn_transport tsn_monocypher bm_bsp)
target_link_options(bootloader PRIVATE -T${CMAKE_CURRENT_BINARY_DIR}/bootloader.ld
 -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/bootloader.map)
add_custom_command(TARGET bootloader POST_BUILD
 COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:bootloader> ${CMAKE_CURRENT_BINARY_DIR}/bootloader.bin
 COMMAND ${CMAKE_SIZE} $<TARGET_FILE:bootloader>
 VERBATIM)
target_include_directories(bootloader PRIVATE ${CMAKE_SOURCE_DIR}/boot)
target_compile_definitions(bootloader PRIVATE ${TSN_PROD_DEF})
if(TSN_BL_FLASH_LEN STREQUAL "0x8000")
 target_link_options(bootloader PRIVATE -L${TSN_PLATFORM} -T${TSN_PLATFORM}/bootloader_checks.ld)
endif()
tsn_first_party(bootloader)

# ---- test application images (Renode EM tests) ----------------------------------
# One build per slot and behaviour, linked by repo 1's template at the slot
# base with the 512-byte header region, signed with the dev keys by tsnsign.
add_custom_target(images ALL)
function(tsn_testapp name slot mode version counter)
 if(slot STREQUAL "A")
 set(base 0x08020000)
 set(len 0x60000)
 elseif(slot STREQUAL "B")
 set(base 0x08080000)
 set(len 0x60000)
 else()
 set(base 0x080E0000)
 set(len 0x20000)
 endif()
 bm_add_firmware(${name}
 SOURCES ${CMAKE_SOURCE_DIR}/firmware/testapp/testapp.c ${CMAKE_SOURCE_DIR}/boot/measure.c
 LIBS bm_uart bm_gpio bm_flash bm_bsp tsn_bootstate tsn_transport tsn_crypto
 FLASH_ORIGIN ${base} FLASH_LENGTH ${len} IMAGE_HEADER_SIZE 0x200
 STACK_SIZE 4096 SRAM2_LENGTH 0x3800)
 target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/boot ${CMAKE_SOURCE_DIR}/lib/layout)
 target_compile_definitions(${name} PRIVATE ${TSN_HIL_DEF} TESTAPP_SLOT='${slot}' TESTAPP_MODE_${mode}=1
 TESTAPP_VERSION="${version}")
 target_link_options(${name} PRIVATE -L${TSN_PLATFORM} -T${TSN_PLATFORM}/app_checks.ld)
 set(key dev-image-k1)
 set(tslot ${slot})
 if(slot STREQUAL "G")
 set(tslot golden)
 endif()
 add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${name}.tsn
 COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=${CMAKE_SOURCE_DIR}/tools/tsnsign
 ${TSN_PYTHON} -m tsnsign sign --key ${TSN_KEYS}/${key}.pem --cert ${TSN_KEYS}/${key}.kcrt
 --slot ${tslot} --version ${version} --counter ${counter} --trial-deadline 120
 --in $<TARGET_FILE:${name}> --out ${CMAKE_CURRENT_BINARY_DIR}/${name}.tsn
 --log ${CMAKE_CURRENT_BINARY_DIR}/signing-log.jsonl
 DEPENDS ${name} VERBATIM)
 add_custom_target(${name}_signed DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${name}.tsn)
 add_dependencies(images ${name}_signed)
endfunction()

tsn_testapp(app_v1_A A CONFIRM 1.0.0+1 5)
tsn_testapp(app_v1_B B CONFIRM 1.0.0+1 5)
tsn_testapp(app_v2_B B CONFIRM 1.1.0+2 6)
tsn_testapp(app_v2_A A CONFIRM 1.1.0+2 6)
tsn_testapp(app_hang_B B HANG 1.2.0+3 6)
tsn_testapp(app_old_B B CONFIRM 0.9.0+9 4)
tsn_testapp(app_prog_A A PROG 1.0.0+1 5)
tsn_testapp(golden G CONFIRM 1.0.0+1 1)
tsn_testapp(app_cyc_A A CYCLE 1.0.0+1 5)
tsn_testapp(app_cyc_B B CYCLE 1.0.0+1 5)
