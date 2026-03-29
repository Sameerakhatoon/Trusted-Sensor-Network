/*
 * trace.h - FreeRTOS trace macros driving the trace pins and the per-job
 * accounting (spec 6.26 and 6.30). With TRACE_ENABLE 0 they compile to
 * nothing (FW-OS-07). The task number set with vTaskSetTaskNumber() is the
 * 3-bit trace ID written to PE8..PE10 in one BSRR write (TA-TRC-01).
 */
#ifndef TRACE_H
#define TRACE_H

#ifndef TRACE_ENABLE
#define TRACE_ENABLE 1
#endif

#if TRACE_ENABLE && !defined(__ASSEMBLER__)
#include <stdint.h>

void trace_switched_in(uint32_t task_number);
void trace_switched_out(uint32_t task_number);
void trace_tick(void);

#define traceTASK_SWITCHED_IN()              trace_switched_in(pxCurrentTCB->uxTaskNumber)
#define traceTASK_SWITCHED_OUT()             trace_switched_out(pxCurrentTCB->uxTaskNumber)
#define traceTASK_INCREMENT_TICK(xTickCount) trace_tick()
#endif

#endif
