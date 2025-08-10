/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_fmt.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} out_t;

static void put(out_t *o, char c)
{
    if ((o->len + 1U) < o->cap) {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void put_num(out_t *o, uint32_t v, uint32_t base, bool upper, bool neg, uint32_t width, char pad)
{
    char tmp[12];
    uint32_t n = 0U;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v != 0U);
    uint32_t total = n + (neg ? 1U : 0U);
    if (neg && (pad == '0')) {
        put(o, '-');
    }
    while (total < width) {
        put(o, pad);
        total++;
    }
    if (neg && (pad != '0')) {
        put(o, '-');
    }
    while (n > 0U) {
        put(o, tmp[--n]);
    }
}

size_t bm_vfmt(char *buf, size_t cap, const char *fmt, va_list ap)
{
    out_t o = {buf, cap, 0U};
    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            put(&o, *p);
            continue;
        }
        p++;
        char pad = ' ';
        uint32_t width = 0U;
        if (*p == '0') {
            pad = '0';
            p++;
        }
        while ((*p >= '0') && (*p <= '9')) {
            width = (width * 10U) + (uint32_t)(*p - '0');
            p++;
        }
        if (*p == 'l') {
            p++;
        }
        switch (*p) {
        case 'd':
        case 'i': {
            const int32_t v = va_arg(ap, int32_t);
            const uint32_t mag = (v < 0) ? (uint32_t)(-(v + 1)) + 1U : (uint32_t)v;
            put_num(&o, mag, 10U, false, v < 0, width, pad);
            break;
        }
        case 'u':
            put_num(&o, va_arg(ap, uint32_t), 10U, false, false, width, pad);
            break;
        case 'x':
            put_num(&o, va_arg(ap, uint32_t), 16U, false, false, width, pad);
            break;
        case 'X':
            put_num(&o, va_arg(ap, uint32_t), 16U, true, false, width, pad);
            break;
        case 'c':
            put(&o, (char)va_arg(ap, int));
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) {
                s = "(null)";
            }
            while (*s != '\0') {
                put(&o, *s++);
            }
            break;
        }
        case '%':
            put(&o, '%');
            break;
        case '\0':
            p--;
            break;
        default:
            put(&o, '%');
            put(&o, *p);
            break;
        }
    }
    if (cap > 0U) {
        buf[(o.len < cap) ? o.len : (cap - 1U)] = '\0';
    }
    return o.len;
}

size_t bm_fmt(char *buf, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const size_t n = bm_vfmt(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}
