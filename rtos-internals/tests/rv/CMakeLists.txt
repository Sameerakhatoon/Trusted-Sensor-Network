# tk on QEMU virt riscv32 (spec 7.2, T-RV-01 to T-RV-06).
set(PORTABLE ${CMAKE_SOURCE_DIR}/tests/portable)
rv_test(rv01_roundrobin SOURCES rv_tests.c DEFINES RV_TEST=1)                 # T-RV-01
rv_test(rv02_registers SOURCES rv_tests.c rvcheck.S DEFINES RV_TEST=2
        TIMEOUT 300)                                                           # T-RV-02
rv_test(rv03_traps SOURCES rv_tests.c DEFINES RV_TEST=3)                      # T-RV-03
rv_test(rv04_primitives SOURCES ${CMAKE_SOURCE_DIR}/tests/qemu/mains.c
        ${PORTABLE}/primitives.c DEFINES RUN_PRIMITIVES=1)                     # T-RV-04
rv_test(rv05_mtimecmp_wrap SOURCES rv_tests.c DEFINES RV_TEST=5)              # T-RV-05
rv_test(rv06_tickless SOURCES rv_tests.c DEFINES RV_TEST=6 TK_TICKLESS=1)     # T-RV-06
