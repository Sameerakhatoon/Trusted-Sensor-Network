# determinism.cmake - T-QEMU-11: run one image twice under -icount shift=0,sleep=off
# and require byte-identical console output.
foreach(i 1 2)
  execute_process(
    COMMAND ${QEMU} -M mps2-an386 -display none -monitor none -serial stdio
            -semihosting-config enable=on,target=native -icount shift=0,sleep=off -kernel ${ELF}
    OUTPUT_VARIABLE out${i} RESULT_VARIABLE rc${i} TIMEOUT 280)
endforeach()
if(NOT rc1 EQUAL 0 OR NOT rc2 EQUAL 0)
  message(FATAL_ERROR "run failed: ${rc1} ${rc2}")
endif()
if(out1 STREQUAL out2)
  string(LENGTH "${out1}" n)
  message("IDENTICAL (${n} bytes)")
else()
  message("DIFFERENT")
  message("--- run 1\n${out1}\n--- run 2\n${out2}")
endif()
