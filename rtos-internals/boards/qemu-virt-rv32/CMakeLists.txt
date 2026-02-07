# Board library for QEMU virt riscv32 (RV32IMAC, machine mode).
add_library(board_virt STATIC crt0.S board.c libc_min.c ${CMAKE_SOURCE_DIR}/boards/common/ttest.c)
target_include_directories(board_virt PUBLIC ${CMAKE_SOURCE_DIR}/boards/common
                                             ${CMAKE_SOURCE_DIR}/kernel/tk/include
                                             ${CMAKE_SOURCE_DIR}/kernel/port/rv32)
target_compile_options(board_virt PRIVATE $<$<COMPILE_LANGUAGE:C>:${RI_WARNINGS}>)
set(VIRT_LD ${CMAKE_CURRENT_SOURCE_DIR}/virt.ld CACHE INTERNAL "")

find_program(QEMU_RV32 qemu-system-riscv32 REQUIRED)

# rv_test(<name> SOURCES ... [DEFINES ...] [TIMEOUT s])
function(rv_test name)
  cmake_parse_arguments(T "" "TIMEOUT" "SOURCES;DEFINES" ${ARGN})
  if(NOT T_TIMEOUT)
    set(T_TIMEOUT 60)
  endif()
  tk_kernel(tk_${name} PORT rv32 DEFINES TK_STACK_GUARD=0 ${T_DEFINES})
  add_executable(${name} ${T_SOURCES})
  target_link_libraries(${name} PRIVATE board_virt tk_${name} board_virt gcc)
  target_compile_options(${name} PRIVATE $<$<COMPILE_LANGUAGE:C>:${RI_WARNINGS}>)
  target_link_options(${name} PRIVATE -T${VIRT_LD} -Wl,-Map=${name}.map -Wl,--no-warn-rwx-segments)
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${VIRT_LD})
  add_test(NAME ${name}
           COMMAND ${QEMU_RV32} -M virt -bios none -display none -monitor none -serial stdio
                   -icount shift=0,sleep=off -kernel $<TARGET_FILE:${name}>)
  set_tests_properties(${name} PROPERTIES TIMEOUT ${T_TIMEOUT} LABELS "rv"
                       PASS_REGULAR_EXPRESSION "RESULT PASS"
                       FAIL_REGULAR_EXPRESSION "RESULT FAIL|tk: trap")
endfunction()
