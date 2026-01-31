/*
 * tk_config.h - build-time configuration of the tk teaching kernel.
 *
 * Every value can be overridden on the compiler command line (-DTK_...=n).
 * The defaults match section 6 of the repo 3 specification.
 */
#ifndef TK_CONFIG_H
#define TK_CONFIG_H

/* Kernel tick rate in Hz (TK-TIM-01): 100, 1000 or 10000 builds. */
#ifndef TK_TICK_HZ
#define TK_TICK_HZ 1000u
#endif

/* Round robin slice among equal priorities, in ticks (TK-SCH-04). */
#ifndef TK_SLICE_TICKS
#define TK_SLICE_TICKS 1u
#endif

/* Number of priority levels (TK-SCH-01). Fixed by the 32-bit ready map. */
#define TK_PRIO_LEVELS 32u
#define TK_PRIO_IDLE   0u
#define TK_PRIO_MAX    31u

/* Maximum number of tasks the registry tracks (TK-SCH-07 asks for 16). */
#ifndef TK_MAX_TASKS
#define TK_MAX_TASKS 24u
#endif

/* Longest priority inheritance chain walked before TK_ERR_DEADLOCK (TK-MTX-03). */
#ifndef TK_PI_MAX_DEPTH
#define TK_PI_MAX_DEPTH 8u
#endif

/* Largest queue item copied by value inside a critical section (6.7). */
#ifndef TK_QUEUE_MAX_ITEM
#define TK_QUEUE_MAX_ITEM 32u
#endif

/* Tickless idle (TK-TIM-04). 0 = idle runs WFI with the tick running. */
#ifndef TK_TICKLESS
#define TK_TICKLESS 0
#endif

/* Do not bother suppressing the tick for idle periods shorter than this. */
#ifndef TK_TICKLESS_MIN_TICKS
#define TK_TICKLESS_MIN_TICKS 2u
#endif

/* Deferred event-flag service (TK-EVT-04): depth of the ISR request ring. */
#ifndef TK_EVT_DEFER_DEPTH
#define TK_EVT_DEFER_DEPTH 8u
#endif

/* Priority of the kernel service task that runs deferred event-flag sets. */
#ifndef TK_SVC_PRIO
#define TK_SVC_PRIO 31u
#endif

/* Stack protection layers (6.9). */
#ifndef TK_STACK_CANARY
#define TK_STACK_CANARY 1
#endif
#ifndef TK_STACK_GUARD
#define TK_STACK_GUARD 1
#endif

/* Words at the bottom of every stack: 8 canary words, then 8 guard words. */
#define TK_CANARY_WORDS 8u
#define TK_GUARD_WORDS  8u
#define TK_STACK_PAINT  0xA5A5A5A5u

/*
 * BASEPRI value used by kernel critical sections (ADR-003): priorities 0 to 4
 * are never masked, 5 to 15 are kernel-aware. Raw shifted value for a core
 * that implements the top 4 priority bits.
 */
#ifndef TK_BASEPRI_MAX
#define TK_BASEPRI_MAX 0x50u
#endif
#define TK_PRIO_LOWEST_HW 0xF0u

/* Assertions are active in every build (section 9, "Assertions"). */
#ifndef TK_ASSERT_ENABLE
#define TK_ASSERT_ENABLE 1
#endif

#endif /* TK_CONFIG_H */
