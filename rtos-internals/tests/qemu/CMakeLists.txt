# On-target tests for tk on QEMU mps2-an386 (spec 7.2).
an386_test(tq01_regs SOURCES test_ctx.c regcheck.S
           DEFINES TK_TICK_HZ=10000u WITH_FP=0 TIMEOUT 300)       # T-QEMU-01
an386_test(tq02_fpu SOURCES test_ctx.c regcheck.S
           DEFINES TK_TICK_HZ=10000u WITH_FP=1 TIMEOUT 300)       # T-QEMU-02
an386_test(tq03_start SOURCES test_start.c)                       # T-QEMU-03
