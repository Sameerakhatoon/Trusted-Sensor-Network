# Board library for QEMU mps2-an386 (Cortex-M4F).
add_library(board_an386 STATIC startup.c board.c ${CMAKE_SOURCE_DIR}/boards/common/ttest.c)
target_include_directories(board_an386 PUBLIC ${CMAKE_SOURCE_DIR}/boards/common
                                              ${CMAKE_SOURCE_DIR}/kernel/tk/include
                                              ${CMAKE_SOURCE_DIR}/kernel/port/cm4f)
target_compile_options(board_an386 PRIVATE ${RI_WARNINGS})
set(AN386_LD ${CMAKE_CURRENT_SOURCE_DIR}/an386.ld CACHE INTERNAL "")

find_program(QEMU_ARM qemu-system-arm REQUIRED)

# an386_test(<name> SOURCES ... [DEFINES ...] [TIMEOUT s])
# Builds the kernel with the test's TK_* defines and registers a ctest that
# runs the image in QEMU with -icount shift=0,sleep=off for determinism (spec 7.2).
function(an386_test name)
  cmake_parse_arguments(T "" "TIMEOUT" "SOURCES;DEFINES" ${ARGN})
  if(NOT T_TIMEOUT)
    set(T_TIMEOUT 60)
  endif()
  tk_kernel(tk_${name} PORT cm4f DEFINES ${T_DEFINES})
  add_executable(${name} ${T_SOURCES})
  target_link_libraries(${name} PRIVATE board_an386 tk_${name} board_an386 gcc)
  target_compile_options(${name} PRIVATE ${RI_WARNINGS})
  target_link_options(${name} PRIVATE -T${AN386_LD} -Wl,-Map=${name}.map)
  set_target_properties(${name} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${AN386_LD})
  add_test(NAME ${name}
           COMMAND ${QEMU_ARM} -M mps2-an386 -display none -monitor none -serial stdio
                   -semihosting-config enable=on,target=native -icount shift=0,sleep=off
                   -kernel $<TARGET_FILE:${name}>)
  set_tests_properties(${name} PROPERTIES TIMEOUT ${T_TIMEOUT} LABELS "qemu"
                       PASS_REGULAR_EXPRESSION "RESULT PASS"
                       FAIL_REGULAR_EXPRESSION "RESULT FAIL|HARDFAULT")
endfunction()
