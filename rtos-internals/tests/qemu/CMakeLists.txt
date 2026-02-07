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
