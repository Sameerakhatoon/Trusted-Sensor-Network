/* bench_tk.c - bench_os.h on tk. */
#include <stdbool.h>
#include <stdint.h>

#include "bench_os.h"
#include "tk.h"

const char bos_kernel[] = "tk";

#define SW 384u
static tk_tcb_t tcb[BOS_MAX_TASKS];
static uint32_t stack[BOS_MAX_TASKS][SW] __attribute__((aligned(32)));
static void (*fns[BOS_MAX_TASKS])(void);
static unsigned ntasks;
static tk_sem_t sems[BOS_SEM_COUNT];

static void tramp(void *arg) { fns[(uintptr_t)arg](); }

void bos_init(void)
{
    tk_init();
    for (unsigned i = 0; i < BOS_SEM_COUNT; i++) {
        tk_sem_init(&sems[i], 0, 1);
    }
}

void bos_task(const char *name, void (*fn)(void), unsigned prio)
{
    fns[ntasks] = fn;
    (void)tk_task_create(&tcb[ntasks], name, tramp, (void *)(uintptr_t)ntasks, stack[ntasks], SW,
                         (uint8_t)(prio * 2u));
    ntasks++;
}

void bos_start(void)
{
    tk_start();
    for (;;) {
    }
}

void bos_yield(void) { tk_yield(); }
void bos_take(unsigned s) { (void)tk_sem_take(&sems[s], TK_FOREVER); }
void bos_give(unsigned s) { (void)tk_sem_give(&sems[s]); }

void bos_give_from_isr(unsigned s)
{
    bool woken = false;
    (void)tk_sem_give_from_isr(&sems[s], &woken);
    tk_yield_from_isr(woken);
}
