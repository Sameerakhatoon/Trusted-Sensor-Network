/*
 * print.c - tk_print, the kernel's small formatter (%s %c %d %u %x, width
 * and zero padding, ll). Kept apart from the statistics so a program that
 * only needs the formatter (the FreeRTOS benchmarks on the same boards)
 * links it without the scheduler.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tk.h"

static void out_str(tk_putc_t out, const char *s, int width)
{
    int n = 0;
    for (const char *p = s; *p != '\0'; p++) {
        n++;
    }
    for (; n < width; n++) {
        out(' ');
    }
    while (*s != '\0') {
        out(*s++);
    }
}

static void out_num(tk_putc_t out, uint64_t v, uint32_t base, bool neg, int width, char pad)
{
    char buf[24];
    int i = 0;
    do {
        uint32_t d = (uint32_t)(v % base);
        buf[i++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
        v /= base;
    } while (v != 0u && i < 22);
    if (neg) {
        buf[i++] = '-';
    }
    for (int n = i; n < width; n++) {
        out(pad);
    }
    while (i > 0) {
        out(buf[--i]);
    }
}

void tk_print(tk_putc_t out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (const char *f = fmt; *f != '\0'; f++) {
        if (*f != '%') {
            out(*f);
            continue;
        }
        f++;
        char pad = ' ';
        int width = 0;
        int longs = 0;
        if (*f == '0') {
            pad = '0';
            f++;
        }
        while (*f >= '0' && *f <= '9') {
            width = width * 10 + (*f - '0');
            f++;
        }
        while (*f == 'l') {
            longs++;
            f++;
        }
        if (*f == '\0') {
            break; /* a lone % at the end prints nothing */
        }
        switch (*f) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            out_str(out, s != NULL ? s : "(null)", width);
            break;
        }
        case 'c':
            out((char)va_arg(ap, int));
            break;
        case 'd': {
            int64_t v = longs >= 2 ? va_arg(ap, long long) : (int64_t)va_arg(ap, int);
            out_num(out, (uint64_t)(v < 0 ? -v : v), 10u, v < 0, width, pad);
            break;
        }
        case 'u':
        case 'x': {
            uint64_t v = longs >= 2 ? va_arg(ap, unsigned long long)
                                    : (uint64_t)va_arg(ap, unsigned int);
            out_num(out, v, *f == 'u' ? 10u : 16u, false, width, pad);
            break;
        }
        case '%':
            out('%');
            break;
        default:
            out('?');
            break;
        }
        if (*f == '\0') {
            break;
        }
    }
    va_end(ap);
}
