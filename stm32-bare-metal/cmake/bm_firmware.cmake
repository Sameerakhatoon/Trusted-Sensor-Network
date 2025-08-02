# SPDX-License-Identifier: Apache-2.0
#
# bm_add_firmware(<name>
#     SOURCES <files...>
#     [LIBS <targets...>]
#     [FLASH_ORIGIN <addr>]        default 0x08000000
#     [FLASH_LENGTH <bytes>]       default 0x100000 (1 MB)
#     [IMAGE_HEADER_SIZE <bytes>]  default 0, must be a multiple of 512
#     [STACK_SIZE <bytes>]         default 8192, multiple of 256
#     [HEAP_SIZE <bytes>]          default 0
#     [SRAM2_LENGTH <bytes>]       default 0x3800 (the top 2 KB belongs to repo 2)
#     [LINKER_TEMPLATE <file>]     default bsp/linker/stm32f407.ld.in)
#
# Produces <name>.elf, <name>.bin, <name>.hex and <name>.map, prints the memory
# region usage (BM-BLD-02) and links the startup objects so the vector table and
# reset handler are always present.

set(BM_FIRMWARE_CMAKE_DIR ${CMAKE_CURRENT_LIST_DIR})

function(bm_add_firmware name)
  cmake_parse_arguments(FW ""
    "FLASH_ORIGIN;FLASH_LENGTH;IMAGE_HEADER_SIZE;STACK_SIZE;HEAP_SIZE;SRAM2_LENGTH;LINKER_TEMPLATE"
    "SOURCES;LIBS" ${ARGN})

  if(NOT FW_FLASH_ORIGIN)
    set(FW_FLASH_ORIGIN 0x08000000)
  endif()
  if(NOT FW_FLASH_LENGTH)
    set(FW_FLASH_LENGTH 0x100000)
  endif()
  if(NOT FW_IMAGE_HEADER_SIZE)
    set(FW_IMAGE_HEADER_SIZE 0)
  endif()
  if(NOT FW_STACK_SIZE)
    set(FW_STACK_SIZE 8192)
  endif()
  if(NOT FW_HEAP_SIZE)
    set(FW_HEAP_SIZE 0)
  endif()
  if(NOT FW_SRAM2_LENGTH)
    set(FW_SRAM2_LENGTH 0x3800)
  endif()
  if(NOT FW_LINKER_TEMPLATE)
    set(FW_LINKER_TEMPLATE ${BM_ROOT_DIR}/bsp/linker/stm32f407.ld.in)
  endif()

  math(EXPR _hdr_mod "${FW_IMAGE_HEADER_SIZE} % 512")
  if(NOT _hdr_mod EQUAL 0)
    message(FATAL_ERROR "${name}: IMAGE_HEADER_SIZE must be a multiple of 512 (VTOR alignment, BM-STA-02)")
  endif()

  set(FLASH_ORIGIN ${FW_FLASH_ORIGIN})
  set(FLASH_LENGTH ${FW_FLASH_LENGTH})
  set(IMAGE_HEADER_SIZE ${FW_IMAGE_HEADER_SIZE})
  set(STACK_SIZE ${FW_STACK_SIZE})
  set(HEAP_SIZE ${FW_HEAP_SIZE})
  set(SRAM2_LENGTH ${FW_SRAM2_LENGTH})
  set(_ld ${CMAKE_CURRENT_BINARY_DIR}/${name}.ld)
  configure_file(${FW_LINKER_TEMPLATE} ${_ld} @ONLY)

  add_executable(${name} ${FW_SOURCES} $<TARGET_OBJECTS:bm_startup>)
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${_ld})
  target_link_libraries(${name} PRIVATE ${FW_LIBS} bm_bsp)
  target_link_options(${name} PRIVATE
    -T${_ld}
    -Wl,-Map=$<TARGET_FILE_DIR:${name}>/${name}.map)

  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> $<TARGET_FILE_DIR:${name}>/${name}.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:${name}> $<TARGET_FILE_DIR:${name}>/${name}.hex
    COMMAND ${CMAKE_SIZE} -A -x $<TARGET_FILE:${name}>
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/${name}.bin ${CMAKE_CURRENT_BINARY_DIR}/${name}.hex
               ${CMAKE_CURRENT_BINARY_DIR}/${name}.map
    VERBATIM)
endfunction()
