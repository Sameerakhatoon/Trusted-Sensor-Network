#include "tk_test_util.h"

#include <stdio.h>

tt_task_t tt_tasks[TT_MAX];
jmp_buf tt_assert_jmp;
volatile int tt_assert_armed;
volatile int tt_assert_count;

static void tt_entry(void *arg) { (void)arg; }

void tt_reset(void)
{
    sim_reset();
    tk_init();
}

tk_tcb_t *tt_task(int i, const char *name, uint8_t prio)
{
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_task_create(&tt_tasks[i].tcb, name, tt_entry, NULL,
                                                tt_tasks[i].stack, TT_STACK_WORDS, prio));
    return &tt_tasks[i].tcb;
}

/* Strong definition overrides the kernel's weak one. */
void tk_assert_fail(const char *file, int line)
{
    tt_assert_count++;
    if (tt_assert_armed) {
        longjmp(tt_assert_jmp, 1);
    }
    char msg[160];
    (void)snprintf(msg, sizeof msg, "unexpected tk assert at %s:%d", file, line);
    TEST_FAIL_MESSAGE(msg);
}
