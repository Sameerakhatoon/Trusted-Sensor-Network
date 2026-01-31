/*
 * tk_test_util.h - shared helpers for the host kernel tests.
 */
#ifndef TK_TEST_UTIL_H
#define TK_TEST_UTIL_H

#include <setjmp.h>
#include <string.h>

#include "sim.h"
#include "tk.h"
#include "tk_internal.h"
#include "unity.h"

#define TT_STACK_WORDS 128u
#define TT_MAX 12

typedef struct {
    tk_tcb_t tcb;
    uint32_t stack[TT_STACK_WORDS] __attribute__((aligned(32)));
} tt_task_t;

extern tt_task_t tt_tasks[TT_MAX];

/* Fresh kernel and simulator for each test. */
void tt_reset(void);
/* Create task i with the given name and priority. */
tk_tcb_t *tt_task(int i, const char *name, uint8_t prio);

/* Assertion capture: arm, run the code, check that an assert fired. */
extern jmp_buf tt_assert_jmp;
extern volatile int tt_assert_armed;
extern volatile int tt_assert_count;
#define TT_EXPECT_ASSERT(stmt)                                                                     \
    do {                                                                                           \
        int before_ = tt_assert_count;                                                             \
        tt_assert_armed = 1;                                                                       \
        if (setjmp(tt_assert_jmp) == 0) {                                                          \
            stmt;                                                                                  \
        }                                                                                          \
        tt_assert_armed = 0;                                                                       \
        TEST_ASSERT_EQUAL_INT_MESSAGE(before_ + 1, tt_assert_count, "expected an assertion");      \
    } while (0)

/* The task the test is about to act as must be the running one. */
#define TT_AS(t) TEST_ASSERT_EQUAL_STRING((t)->name, tk_current->name)

#endif
