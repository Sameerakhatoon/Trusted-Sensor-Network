# Product firmware on FreeRTOS for the STM32F407G-DISC1 (Part B).
# Two links per release, one per slot (shared contract): node_slotA.elf at
# 0x08020000 and node_slotB.elf at 0x08080000, each behind repo 2's 512-byte
# image header.

set(APP ${CMAKE_CURRENT_SOURCE_DIR})
set(FRT ${CMAKE_SOURCE_DIR}/third_party/FreeRTOS-Kernel)

# ---- repo 1: board support, drivers, crash records (pinned submodule) -------
set(BM_TIMEBASE "TIM2" CACHE STRING "" FORCE) # SysTick belongs to FreeRTOS (repo 1 ADR-011)
add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/stm32-bare-metal ${CMAKE_BINARY_DIR}/repo1 EXCLUDE_FROM_ALL)

# ---- repo 2: lib/ only (bootstate, image, crypto) ---------------------------
set(TSN_BS_RECORDS_PER_SECTOR "255" CACHE STRING "")
if(NOT COMMAND tsn_first_party)
  function(tsn_first_party target)
  endfunction()
endif()
add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/secure-bootloader/lib ${CMAKE_BINARY_DIR}/repo2 EXCLUDE_FROM_ALL)

# ---- FreeRTOS V11.1.0, unmodified ------------------------------------------
add_library(freertos STATIC
  ${FRT}/tasks.c ${FRT}/queue.c ${FRT}/list.c ${FRT}/timers.c ${FRT}/event_groups.c
  ${FRT}/portable/GCC/ARM_CM4F/port.c)
target_include_directories(freertos PUBLIC ${FRT}/include ${FRT}/portable/GCC/ARM_CM4F
                                           ${APP}/os ${APP}/generated)

# ---- the firmware ------------------------------------------------------------
add_library(node_app STATIC
  ${APP}/main.c ${APP}/tasks.c ${APP}/boot_glue.c ${APP}/os/os_hooks.c ${APP}/hal/node_hal.c
  ${APP}/services/can_frames.c ${APP}/services/isotp.c ${APP}/services/uds.c
  ${APP}/services/upd.c ${APP}/services/upd_uds.c ${APP}/services/supervise.c
  ${APP}/services/evlog.c ${APP}/services/crash_ext.c ${APP}/services/sensors.c)
target_include_directories(node_app PUBLIC ${APP} ${APP}/hal ${APP}/os ${APP}/services
                                           ${APP}/generated)
target_compile_options(node_app PRIVATE -Wall -Wextra -Werror -Wframe-larger-than=256
                                        -fno-math-errno -fstack-usage)
target_compile_definitions(node_app PRIVATE $<$<CONFIG:Debug>:NODE_DEBUG>)
target_link_libraries(node_app PUBLIC freertos bm_bsp bm_uart bm_flash bm_crc
                                      tsn_bootstate tsn_image tsn_crypto)

function(node_image slot origin)
  set(FLASH_ORIGIN ${origin})
  set(FLASH_LENGTH 0x60000)
  set(IMAGE_HEADER_SIZE 0x200)
  set(STACK_SIZE 0x800)
  set(HEAP_SIZE 0)
  set(SRAM2_LENGTH 14K)
  set(ld ${CMAKE_CURRENT_BINARY_DIR}/node_slot${slot}.ld)
  configure_file(${CMAKE_SOURCE_DIR}/third_party/stm32-bare-metal/bsp/linker/stm32f407.ld.in ${ld} @ONLY)
  add_executable(node_slot${slot} $<TARGET_OBJECTS:bm_startup>)
  target_link_libraries(node_slot${slot} PRIVATE -Wl,--whole-archive node_app -Wl,--no-whole-archive
                        node_app freertos bm_bsp bm_uart bm_flash bm_crc bm_regs
                        tsn_bootstate tsn_image tsn_crypto m gcc)
  target_link_options(node_slot${slot} PRIVATE -T${ld} -Wl,-Map=node_slot${slot}.map
                      -Wl,--print-memory-usage -Wl,--build-id=sha1)
  set_target_properties(node_slot${slot} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${ld})
  add_custom_command(TARGET node_slot${slot} POST_BUILD
                     COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:node_slot${slot}> node_slot${slot}.bin)
endfunction()

node_image(A 0x08020000)
node_image(B 0x08080000)
