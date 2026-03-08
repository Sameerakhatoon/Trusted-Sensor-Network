# Board library for the tk demos on the STM32F407G-DISC1 (the product
# firmware under app/ uses repo 1's board support instead).
add_library(board_stm32_tk STATIC startup.c board.c ${CMAKE_SOURCE_DIR}/boards/common/ttest.c)
target_include_directories(board_stm32_tk PUBLIC ${CMAKE_SOURCE_DIR}/boards/common
                                                 ${CMAKE_SOURCE_DIR}/kernel/tk/include
                                                 ${CMAKE_SOURCE_DIR}/kernel/port/cm4f)
target_compile_options(board_stm32_tk PRIVATE ${RI_WARNINGS})
set(STM32_TK_LD ${CMAKE_CURRENT_SOURCE_DIR}/stm32f407_tk.ld CACHE INTERNAL "")

# stm32_tk_image(<name> SOURCES ... [DEFINES ...]) -> <name>.elf and .bin
function(stm32_tk_image name)
  cmake_parse_arguments(T "" "" "SOURCES;DEFINES" ${ARGN})
  tk_kernel(tk_${name} PORT cm4f DEFINES ${T_DEFINES})
  add_executable(${name} ${T_SOURCES})
  target_link_libraries(${name} PRIVATE board_stm32_tk tk_${name} board_stm32_tk gcc)
  target_compile_options(${name} PRIVATE ${RI_WARNINGS})
  target_link_options(${name} PRIVATE -T${STM32_TK_LD} -Wl,-Map=${name}.map)
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${STM32_TK_LD})
  add_custom_command(TARGET ${name} POST_BUILD
                     COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> ${name}.bin)
endfunction()

# stm32_frt_image(<name> SOURCES ... [DEFINES ...]): a FreeRTOS V11.1.0 demo
# (frt_bench, frt_inversion) on the same board layer, with tk's formatter
# alone and demos/frt_common/FreeRTOSConfig.h at 168 MHz.
function(stm32_frt_image name)
  cmake_parse_arguments(T "" "" "SOURCES;DEFINES" ${ARGN})
  set(FRT ${CMAKE_SOURCE_DIR}/third_party/FreeRTOS-Kernel)
  add_library(frt_${name} STATIC ${FRT}/tasks.c ${FRT}/queue.c ${FRT}/list.c
              ${FRT}/portable/GCC/ARM_CM4F/port.c)
  target_include_directories(frt_${name} PUBLIC ${FRT}/include ${FRT}/portable/GCC/ARM_CM4F
                                                ${CMAKE_SOURCE_DIR}/demos/frt_common)
  target_compile_definitions(frt_${name} PUBLIC FRT_CPU_HZ=168000000u ${T_DEFINES})
  add_executable(${name} ${T_SOURCES} ${CMAKE_SOURCE_DIR}/demos/frt_common/frt_hooks.c
                 ${CMAKE_SOURCE_DIR}/kernel/tk/print.c)
  target_link_libraries(${name} PRIVATE board_stm32_tk frt_${name} board_stm32_tk gcc)
  target_compile_options(${name} PRIVATE ${RI_WARNINGS})
  target_link_options(${name} PRIVATE -T${STM32_TK_LD} -Wl,-Map=${name}.map)
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${STM32_TK_LD})
  add_custom_command(TARGET ${name} POST_BUILD
                     COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> ${name}.bin)
endfunction()
