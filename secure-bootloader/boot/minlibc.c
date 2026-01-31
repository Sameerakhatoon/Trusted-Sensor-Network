/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Compact memcpy, memmove, memset and memcmp for the bootloader image only
 * (SB-SIZE-01). newlib-nano's versions are unrolled for speed and take 828
 * bytes together; these byte loops take a fraction of that. Nothing on the
 * boot path copies much: SHA-256 hashes flash in place and Monocypher works
 * on 32 and 64-byte values, so the loops cost microseconds, not milliseconds.
 *
 * Built with -fno-tree-loop-distribute-patterns (firmware/CMakeLists.txt) so
 * the compiler cannot turn these loops back into calls to themselves. Pointer
 * order in memmove is compared as integers, not as pointers to different
 * objects. memcmp is not constant-time and must not compare secrets; the
 * bootloader holds none (it verifies public signatures over public images).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n > 0u) {
        *d = *s;
        d++;
        s++;
        n--;
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if ((uintptr_t)d <= (uintptr_t)s) {
        while (n > 0u) {
            *d = *s;
            d++;
            s++;
            n--;
        }
    } else {
        while (n > 0u) {
            n--;
            d[n] = s[n];
        }
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    while (n > 0u) {
        *d = (unsigned char)c;
        d++;
        n--;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = (const unsigned char *)a;
    const unsigned char *q = (const unsigned char *)b;
    while (n > 0u) {
        if (*p != *q) {
            return (int)*p - (int)*q;
        }
        p++;
        q++;
        n--;
    }
    return 0;
}
