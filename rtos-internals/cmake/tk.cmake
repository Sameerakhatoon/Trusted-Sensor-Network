# tk.cmake - build the tk kernel for one executable.
#
# tk_kernel(<lib> PORT <sim|cm4f|rv32> [DEFINES ...] [OPTIONS ...])
# creates a static library with the portable core and one port, compiled with
# the given TK_* defines, so a demo or test can choose its own tick rate,
# tickless mode or stack protection without touching the sources.

set(TK_ROOT ${CMAKE_SOURCE_DIR}/kernel)
set(TK_CORE_SOURCES
  ${TK_ROOT}/tk/sched.c
  ${TK_ROOT}/tk/time.c
  ${TK_ROOT}/tk/sem.c
  ${TK_ROOT}/tk/mutex.c
  ${TK_ROOT}/tk/queue.c
  ${TK_ROOT}/tk/evt.c
  ${TK_ROOT}/tk/stack.c
  ${TK_ROOT}/tk/stats.c
  ${TK_ROOT}/tk/print.c)

function(tk_kernel lib)
  cmake_parse_arguments(TK "" "PORT" "DEFINES;OPTIONS;LINK" ${ARGN})
  if(TK_PORT STREQUAL "sim")
    set(port_src ${TK_ROOT}/port/sim/port_sim.c)
  elseif(TK_PORT STREQUAL "cm4f")
    set(port_src ${TK_ROOT}/port/cm4f/port.c ${TK_ROOT}/port/cm4f/switch.S)
  elseif(TK_PORT STREQUAL "rv32")
    set(port_src ${TK_ROOT}/port/rv32/port.c ${TK_ROOT}/port/rv32/trap.S)
  else()
    message(FATAL_ERROR "tk_kernel: unknown port ${TK_PORT}")
  endif()
  add_library(${lib} STATIC ${TK_CORE_SOURCES} ${port_src})
  target_include_directories(${lib} PUBLIC ${TK_ROOT}/tk/include ${TK_ROOT}/port/${TK_PORT}
                                    PRIVATE ${TK_ROOT}/tk)
  target_compile_definitions(${lib} PUBLIC ${TK_DEFINES})
  target_compile_options(${lib} PRIVATE $<$<COMPILE_LANGUAGE:C>:${RI_WARNINGS}> ${TK_OPTIONS})
  if(TK_LINK)
    target_link_libraries(${lib} PUBLIC ${TK_LINK})
  endif()
endfunction()
