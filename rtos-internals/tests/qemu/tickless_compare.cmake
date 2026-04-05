# tickless_compare.cmake - TK-TIM-05 in emulation: after 1000 kernel ticks,
# the tickless build and the ticking control build must read the same time
# on the independent reference timer within 1 tick per 1000.
foreach(v TICKLESS TICKING)
  execute_process(
    COMMAND ${QEMU} -M mps2-an386 -display none -monitor none -serial stdio
            -semihosting-config enable=on,target=native -icount shift=0,sleep=off -kernel ${${v}}
    OUTPUT_VARIABLE out RESULT_VARIABLE rc TIMEOUT 110)
  string(REGEX MATCH "REFERENCE ([0-9]+)" m "${out}")
  if(NOT m)
    message(FATAL_ERROR "${v}: no REFERENCE line (rc ${rc})\n${out}")
  endif()
  set(ref_${v} ${CMAKE_MATCH_1})
endforeach()
math(EXPR d "${ref_TICKLESS} - ${ref_TICKING}")
if(d LESS 0)
  math(EXPR d "0 - ${d}")
endif()
message("reference: tickless ${ref_TICKLESS}, ticking ${ref_TICKING}, difference ${d}")
if(d LESS_EQUAL 2)
  message("WITHIN LIMIT")
endif()
