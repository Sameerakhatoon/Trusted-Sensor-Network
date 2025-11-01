/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Internal flash erase, program and verify (section 6.18, RM0090 embedded
 * flash interface, PM0081).
 *
 * The F407 flash is one bank: while an erase or program runs, every fetch or
 * read from flash stalls, for up to 2 s for a 128 KB sector (DS8626 Table 40).
 * The busy-wait therefore runs from .ramfunc with interrupts masked, and it
 * refreshes the IWDG while it waits (BM-FLASH-07).
 *
 * Program and erase use PSIZE x32, the parallelism allowed at 2.7 to 3.6 V
 * (the Discovery board's supply). x64 needs an external VPP and is refused.
 *
 * Sector map (RM0090 flash module organisation; ownership from the shared
 * contract): 0 to 3 are 16 KB (bootloader and boot state, repo 2), 4 is 64 KB
 * (crash and log ring, this repo), 5 to 11 are 128 KB (slots A and B, golden
 * image).
 */
#ifndef BM_FLASH_H
#define BM_FLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_FLASH_SECTORS      12
#define BM_FLASH_CRASH_SECTOR 4
#define BM_FLASH_TEST_SECTOR  11

typedef enum {
    BM_FLASH_PSIZE_X8 = 0,
    BM_FLASH_PSIZE_X16 = 1,
    BM_FLASH_PSIZE_X32 = 2,
    BM_FLASH_PSIZE_X64 = 3,
} bm_flash_psize_t;

typedef struct {
    uint32_t start, end; /* [start, end) */
} bm_flash_range_t;

typedef struct {
    uint32_t erases;
    uint32_t words_programmed;
    uint32_t errors;
    uint32_t last_erase_us;
} bm_flash_stats_t;

/* Ranges the driver must never touch, in addition to the running image (the
 * bootloader passes its own sectors). The list is copied. */
bm_err_t bm_flash_init(const bm_flash_range_t *protected_ranges, size_t n) BM_MUST_CHECK;
/* Board voltage range parameter (BM-FLASH-02): only x32 is accepted on this
 * board; x64 needs VPP and returns BM_ERR_BADARG. */
bm_err_t bm_flash_set_psize(bm_flash_psize_t psize) BM_MUST_CHECK;

int bm_flash_sector_of(uint32_t addr);
uint32_t bm_flash_sector_addr(int sector);
uint32_t bm_flash_sector_size(int sector);
/* Erase timeout from the DS8626 Table 40 maximum for the sector, doubled. */
uint32_t bm_flash_erase_timeout_us(int sector);

bm_err_t bm_flash_unlock(void) BM_MUST_CHECK;
void bm_flash_lock(void);
bm_err_t bm_flash_erase_sector(int sector) BM_MUST_CHECK;
/* 4-byte aligned address and length; every target word must be erased
 * (0xFFFFFFFF) or BM_ERR_STATE; every word is read back (BM-FLASH-04). */
bm_err_t bm_flash_program(uint32_t addr, const void *data, size_t len) BM_MUST_CHECK;
bool bm_flash_is_erased(uint32_t addr, size_t len);
bm_err_t bm_flash_crc32_hw(uint32_t addr, size_t len, uint32_t *crc) BM_MUST_CHECK;
void bm_flash_get_stats(bm_flash_stats_t *out);

/* Pure: map FLASH_SR error bits to a distinct code (BM-FLASH-05). */
bm_err_t bm_flash_sr_to_err(uint32_t sr);
/* Pure: is [addr, addr + len) allowed (inside flash, outside the image and
 * the protected ranges)? */
bm_err_t bm_flash_check_range(uint32_t addr, size_t len);

/* Test hooks, absent from release builds (FI-FLASH-01, FI-FLASH-02): issue a
 * raw program of one word with chosen PSIZE and with SER optionally left set,
 * bypassing the software checks so the hardware flags fire. */
#if !defined(BM_RELEASE) || !BM_RELEASE
bm_err_t bm_flash_test_raw_program(uint32_t addr, uint32_t word, uint32_t psize, bool leave_ser);
#endif

/* Host test seam: the running image range (on the target, from the linker). */
void bm_flash_set_image_range(uint32_t start, uint32_t end);

/* Refuse new erase and program operations with BM_ERR_STATE while set
 * (BM-RST-03: the PVD handler stops new flash operations on a falling
 * supply). An operation already running completes. */
void bm_flash_set_inhibit(bool inhibit);
bool bm_flash_inhibited(void);

#endif /* BM_FLASH_H */
