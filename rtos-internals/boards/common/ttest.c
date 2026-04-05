#include "ttest.h"

const char *ttest_name = "unnamed";
volatile uint32_t ttest_failures;

void board_puts(const char *s)
{
    while (*s != '\0') {
        board_putc(*s++);
    }
}

void ttest_end(void)
{
    if (ttest_failures == 0u) {
        T_PRINT("RESULT PASS %s\n", ttest_name);
        board_exit(0);
    }
    T_PRINT("RESULT FAIL %s (%u failed checks)\n", ttest_name, ttest_failures);
    board_exit(1);
}

/* Kernel diagnostics go to the board console; a kernel assert ends the test. */
void tk_board_putc(char c) { board_putc(c); }

volatile uint32_t ttest_expect_assert;
volatile uint32_t ttest_asserts_seen;

void tk_assert_fail(const char *file, int line)
{
    if (ttest_expect_assert > 0u) {
        ttest_expect_assert--;
        ttest_asserts_seen++;
        T_PRINT("expected assert at %s:%d\n", file, line);
        return;
    }
    T_PRINT("RESULT FAIL %s: tk assert %s:%d\n", ttest_name, file, line);
    board_exit(3);
}
