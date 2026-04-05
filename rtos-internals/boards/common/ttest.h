/*
 * ttest.h - a minimal on-target test harness. A test prints its checks and
 * ends with "RESULT PASS <name>" or "RESULT FAIL <name> ..." and exits through
 * the board (semihosting on QEMU mps2, the test device on QEMU virt), so
 * ctest can use both the exit code and the output.
 */
#ifndef TTEST_H
#define TTEST_H

#include "board.h"
#include "tk.h"

extern const char *ttest_name;
extern volatile uint32_t ttest_failures;
/* Set before a call that must trip a kernel assertion; the handler then
 * counts it and returns instead of failing the test. */
extern volatile uint32_t ttest_expect_assert;
extern volatile uint32_t ttest_asserts_seen;

static inline void ttest_putc(char c) { board_putc(c); }

#define T_PRINT(...) tk_print(ttest_putc, __VA_ARGS__)

#define T_BEGIN(name)                                                                              \
    do {                                                                                           \
        ttest_name = (name);                                                                       \
        T_PRINT("TEST %s\n", ttest_name);                                                          \
    } while (0)

#define T_CHECK(c)                                                                                 \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            ttest_failures++;                                                                      \
            T_PRINT("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #c);                           \
        }                                                                                          \
    } while (0)

#define T_EQ(a, b)                                                                                 \
    do {                                                                                           \
        uint32_t a_ = (uint32_t)(a), b_ = (uint32_t)(b);                                           \
        if (a_ != b_) {                                                                            \
            ttest_failures++;                                                                      \
            T_PRINT("CHECK FAILED %s:%d: %s == %s (%x != %x)\n", __FILE__, __LINE__, #a, #b, a_,   \
                    b_);                                                                           \
        }                                                                                          \
    } while (0)

/* Print the verdict and stop the machine. */
void ttest_end(void) __attribute__((noreturn));

#endif
