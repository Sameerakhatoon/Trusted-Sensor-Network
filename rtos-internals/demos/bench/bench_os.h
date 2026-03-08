/*
 * bench_os.h - the few kernel services the shared benchmark uses
 * (TK-CMP-02), one adapter per kernel: demos/tk_bench/bench_tk.c and
 * demos/frt_bench/bench_frt.c. Priorities 1 (lowest) to 3 (highest) are
 * mapped onto each kernel's own scale; semaphores are binary, created empty.
 */
#ifndef BENCH_OS_H
#define BENCH_OS_H

#include <stdint.h>

enum { BOS_SEM_WAKE = 0, BOS_SEM_DONE, BOS_SEM_PARK, BOS_SEM_COUNT };
#define BOS_MAX_TASKS 4

void bos_init(void);
void bos_task(const char *name, void (*fn)(void), unsigned prio);
void bos_start(void) __attribute__((noreturn));
void bos_yield(void);
void bos_take(unsigned sem);
void bos_give(unsigned sem);
void bos_give_from_isr(unsigned sem); /* with the switch request */
extern const char bos_kernel[];

#endif /* BENCH_OS_H */
