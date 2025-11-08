/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Flash access used by lib/bootstate. On the target it wraps repo 1's
 * flash driver (hal/hal_flash.c); in host tests flashsim implements it and
 * can cut power at any operation (SB-FI-02).
 */
#ifndef TSN_BS_FLASH_IF_H
#define TSN_BS_FLASH_IF_H

#include <stddef.h>
#include <stdint.h>

typedef struct bs_flash_if {
    /* Erase the sector that starts at addr. 0 on success. */
    int (*erase_sector)(void *ctx, uint32_t addr);
    /* Program n 32-bit words starting at addr (word aligned) as one burst.
     * Bits only go from 1 to 0. 0 on success. */
    int (*program_words)(void *ctx, uint32_t addr, const uint32_t *words, size_t n);
    /* Read n bytes. On the target this is a memcpy from mapped flash. */
    int (*read)(void *ctx, uint32_t addr, void *buf, size_t n);
    void *ctx;
} bs_flash_if_t;

#endif /* TSN_BS_FLASH_IF_H */
