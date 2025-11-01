/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Tiny integer-only formatter for the human console (ADR-010).
 * Supports %d %i %u %x %X %c %s %% with an optional 0 flag and width
 * (for example %08x), and the l length modifier (ignored: int is 32 bits).
 * No floats, no allocation, always NUL-terminated.
 */
#ifndef BM_FMT_H
#define BM_FMT_H

#include <stdarg.h>
#include <stddef.h>

size_t bm_vfmt(char *buf, size_t cap, const char *fmt, va_list ap);
size_t bm_fmt(char *buf, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif /* BM_FMT_H */
