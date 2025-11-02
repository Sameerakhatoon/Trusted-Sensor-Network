/* SPDX-License-Identifier: Apache-2.0 */
#include "test_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int nib(char c)
{
    if ((c >= '0') && (c <= '9')) {
        return c - '0';
    }
    if ((c >= 'a') && (c <= 'f')) {
        return c - 'a' + 10;
    }
    if ((c >= 'A') && (c <= 'F')) {
        return c - 'A' + 10;
    }
    return -1;
}

long tu_unhex(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = strlen(hex);
    if ((n % 2u) != 0u) {
        return -1;
    }
    if ((n / 2u) > cap) {
        return -1;
    }
    for (size_t i = 0u; i < n / 2u; i++) {
        int hi = nib(hex[2u * i]);
        int lo = nib(hex[2u * i + 1u]);
        if ((hi < 0) || (lo < 0)) {
            return -1;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (long)(n / 2u);
}

char *tu_read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (buf == NULL) {
        (void)fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1u, (size_t)sz, f);
    (void)fclose(f);
    buf[got] = '\0';
    if (len != NULL) {
        *len = got;
    }
    return buf;
}

static uint32_t g_seed = 1u;

void tu_srand(uint32_t seed)
{
    g_seed = (seed == 0u) ? 1u : seed;
}

uint32_t tu_rand(void)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
