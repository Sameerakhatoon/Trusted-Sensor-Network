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
  ${APP}/services/evlog.c ${APP}/services/crash_ext.c ${APP}/services/sensors.c
  ${APP}/services/boot_share.c ${APP}/services/boot_dids.c ${APP}/services/quiet.c)
target_include_directories(node_app PUBLIC ${APP} ${APP}/hal ${APP}/os ${APP}/services
                                           ${APP}/generated)
target_compile_options(node_app PRIVATE -Wall -Wextra -Werror -Wframe-larger-than=256
                                        -fno-math-errno -fstack-usage)
target_compile_definitions(node_app PRIVATE $<$<CONFIG:Debug>:NODE_DEBUG>)
target_link_libraries(node_app PUBLIC freertos bm_bsp bm_uart bm_flash bm_crc bm_diag bm_wdg bm_rtc bm_pwr bm_tim bm_can bm_sensors bm_i2c bm_spi bm_dma bm_exti bm_gpio bm_nvic
                                      tsn_bootstate tsn_image tsn_crypto tsn_root_keys tsn_transport)

# Debug variant: RID 0xF0F0 fault injection and the IWDG frozen under a
# debugger (TA-REL-01, FW-WDG-05). Same sources, NODE_DEBUG defined.
get_target_property(_node_src node_app SOURCES)
add_library(node_app_dbg STATIC ${_node_src})
target_include_directories(node_app_dbg PUBLIC ${APP} ${APP}/hal ${APP}/os ${APP}/services
                                               ${APP}/generated)
target_compile_options(node_app_dbg PRIVATE -Wall -Wextra -Werror -Wframe-larger-than=256
                                            -fno-math-errno)
target_compile_definitions(node_app_dbg PRIVATE NODE_DEBUG)
target_link_libraries(node_app_dbg PUBLIC freertos bm_bsp bm_uart bm_flash bm_crc bm_diag bm_wdg bm_rtc bm_pwr bm_tim bm_can bm_sensors bm_i2c bm_spi bm_dma bm_exti bm_gpio bm_nvic
                                          tsn_bootstate tsn_image tsn_crypto tsn_root_keys tsn_transport)

function(node_image slot origin)
  cmake_parse_arguments(I "" "LIB;SUFFIX" "" ${ARGN})
  if(NOT I_LIB)
    set(I_LIB node_app)
  endif()
  set(FLASH_ORIGIN ${origin})
  set(FLASH_LENGTH 0x60000)
  set(IMAGE_HEADER_SIZE 0x200)
  set(STACK_SIZE 0x800)
  set(HEAP_SIZE 0)
  set(SRAM2_LENGTH 14K)
  set(ld ${CMAKE_CURRENT_BINARY_DIR}/node_slot${slot}${I_SUFFIX}.ld)
  configure_file(${CMAKE_SOURCE_DIR}/third_party/stm32-bare-metal/bsp/linker/stm32f407.ld.in ${ld} @ONLY)
  add_executable(node_slot${slot}${I_SUFFIX} $<TARGET_OBJECTS:bm_startup>)
  target_link_libraries(node_slot${slot}${I_SUFFIX} PRIVATE -Wl,--whole-archive ${I_LIB} -Wl,--no-whole-archive
                        ${I_LIB} freertos bm_bsp bm_uart bm_flash bm_crc bm_diag bm_wdg bm_rtc bm_pwr bm_tim bm_can bm_sensors bm_i2c bm_spi bm_dma bm_exti bm_gpio bm_nvic bm_regs
                        tsn_bootstate tsn_image tsn_crypto tsn_root_keys tsn_transport m gcc)
  target_link_options(node_slot${slot}${I_SUFFIX} PRIVATE -T${ld} -Wl,-Map=node_slot${slot}${I_SUFFIX}.map
                      -Wl,--print-memory-usage -Wl,--build-id=sha1)
  set_target_properties(node_slot${slot}${I_SUFFIX} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${ld})
  add_custom_command(TARGET node_slot${slot}${I_SUFFIX} POST_BUILD
                     COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:node_slot${slot}${I_SUFFIX}> node_slot${slot}${I_SUFFIX}.bin)
endfunction()

node_image(A 0x08020000)
node_image(B 0x08080000)

# Signed images for repo 2's bootloader (docs/image-format.md section 6 of
# repo 2): tsnsign with repo 2's dev image key, so the dev bootloader built
# from the same pin accepts them (T-RENODE-03). Slot B carries the higher
# counter, as an update would.
set(TSN_DIR ${CMAKE_SOURCE_DIR}/third_party/secure-bootloader)
function(node_sign slot version counter)
  set(out ${CMAKE_CURRENT_BINARY_DIR}/node_slot${slot}.tsn)
  add_custom_command(OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=${TSN_DIR}/tools/tsnsign
            ${RI_PYTHON} -m tsnsign sign --key ${TSN_DIR}/keys/dev/dev-image-k1.pem
            --cert ${TSN_DIR}/keys/dev/dev-image-k1.kcrt --slot ${slot} --version ${version}
            --counter ${counter} --trial-deadline 120 --in $<TARGET_FILE:node_slot${slot}>
            --out ${out} --log ${CMAKE_CURRENT_BINARY_DIR}/signing-log.jsonl
    DEPENDS node_slot${slot} VERBATIM)
  add_custom_target(node_slot${slot}_signed ALL DEPENDS ${out})
endfunction()
if(RI_PYTHON)
  node_sign(A 0.2.0+1 1)
  node_sign(B 0.2.0+2 2)
endif()
node_image(A 0x08020000 LIB node_app_dbg SUFFIX _dbg)

# T-SA-03: the map-file size budget gate. Fails the build if either slot image
# is over budget (flash under 200 KB of the 384 KB slot, main SRAM under 96 KB
# of 128 KB; CCM is listed). Runs in ctest for the stm32f407 preset.
if(RI_PYTHON)
  add_test(NAME size_budget_SA03
           COMMAND ${RI_PYTHON} ${CMAKE_SOURCE_DIR}/tools/ci/size_budget.py
                   $<TARGET_FILE:node_slotA> $<TARGET_FILE:node_slotB>)
endif()
