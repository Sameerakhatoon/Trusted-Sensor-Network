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
