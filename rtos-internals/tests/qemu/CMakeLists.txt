# On-target tests for tk on QEMU mps2-an386 (spec 7.2).
set(PORTABLE ${CMAKE_SOURCE_DIR}/tests/portable)
set(DEMOS ${CMAKE_SOURCE_DIR}/demos)

an386_test(tq01_regs SOURCES test_ctx.c regcheck.S
           DEFINES TK_TICK_HZ=10000u WITH_FP=0 TIMEOUT 300)       # T-QEMU-01
an386_test(tq02_fpu SOURCES test_ctx.c regcheck.S
           DEFINES TK_TICK_HZ=10000u WITH_FP=1 TIMEOUT 300)       # T-QEMU-02
an386_test(tq03_start SOURCES test_start.c)                       # T-QEMU-03
an386_test(tq04_primitives SOURCES mains.c ${PORTABLE}/primitives.c
           DEFINES RUN_PRIMITIVES=1)                              # T-QEMU-04
an386_test(tq05_basepri SOURCES test_basepri.c)                   # T-QEMU-05
an386_test(tq06_misuse SOURCES test_misuse.c)                     # T-QEMU-06
an386_test(tq07_guard SOURCES test_guard.c)                       # T-QEMU-07
an386_test(tq08_canary SOURCES test_canary.c)                     # T-QEMU-08
an386_test(tq09_inversion SOURCES mains.c ${DEMOS}/tk_inversion/inversion.c
           DEFINES RUN_INVERSION=1 TK_TICK_HZ=10000u TIMEOUT 300) # T-QEMU-09
an386_test(tq10_tickless SOURCES test_tickless.c
           DEFINES TK_TICKLESS=1 TIMEOUT 120)                     # T-QEMU-10

# T-QEMU-11: two runs of the same image under -icount produce identical logs.
add_test(NAME tq11_determinism
         COMMAND ${CMAKE_COMMAND} -DQEMU=${QEMU_ARM} -DELF=$<TARGET_FILE:tq09_inversion>
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/determinism.cmake)
set_tests_properties(tq11_determinism PROPERTIES TIMEOUT 600 LABELS "qemu"
                     PASS_REGULAR_EXPRESSION "IDENTICAL")
an386_test(tq10_ticking SOURCES test_tickless.c
           DEFINES TK_TICKLESS=0 TIMEOUT 120)                     # T-QEMU-10 control run
add_test(NAME tq10_drift
         COMMAND ${CMAKE_COMMAND} -DQEMU=${QEMU_ARM} -DTICKLESS=$<TARGET_FILE:tq10_tickless>
                 -DTICKING=$<TARGET_FILE:tq10_ticking> -P ${CMAKE_CURRENT_SOURCE_DIR}/tickless_compare.cmake)
set_tests_properties(tq10_drift PROPERTIES TIMEOUT 300 LABELS "qemu" PASS_REGULAR_EXPRESSION "WITHIN LIMIT")

# T-QEMU-12: the same benchmark program on tk and on FreeRTOS (TK-CMP-02).
# Instruction-count estimates under -icount shift=0; tq12_compare prints the
# table with both kernels' code and RAM from the map files.
an386_test(tq12_tk_bench SOURCES ${DEMOS}/bench/bench.c ${DEMOS}/tk_bench/bench_tk.c
           DEFINES TK_TICK_HZ=1000u TIMEOUT 120)
target_include_directories(tq12_tk_bench PRIVATE ${DEMOS}/bench)
an386_frt_test(tq12_frt_bench SOURCES ${DEMOS}/bench/bench.c ${DEMOS}/frt_bench/bench_frt.c
               TIMEOUT 120)
target_include_directories(tq12_frt_bench PRIVATE ${DEMOS}/bench)
find_program(RI_PY3 python3 HINTS $ENV{HOME}/embedded/.venv/bin NO_DEFAULT_PATH)
add_test(NAME tq12_compare
         COMMAND ${RI_PY3} ${CMAKE_SOURCE_DIR}/tools/bench/compare.py --qemu ${QEMU_ARM}
                 --tk $<TARGET_FILE:tq12_tk_bench> --tk-map ${CMAKE_BINARY_DIR}/tq12_tk_bench.map
                 --frt $<TARGET_FILE:tq12_frt_bench> --frt-map ${CMAKE_BINARY_DIR}/tq12_frt_bench.map
                 --out ${CMAKE_BINARY_DIR}/tq12_table.md)
set_tests_properties(tq12_compare PROPERTIES TIMEOUT 300 LABELS "qemu" PASS_REGULAR_EXPRESSION "TABLE")

# The inversion scenario on FreeRTOS (TA-INV-01), the counterpart of T-QEMU-09.
an386_frt_test(tq09_frt_inversion SOURCES ${DEMOS}/frt_inversion/inversion_frt.c
               DEFINES FRT_TICK_HZ=10000u TIMEOUT 300)
