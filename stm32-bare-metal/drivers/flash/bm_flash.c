/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_flash.h"

#include <string.h>

#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_crc.h"
#include "bm_mpu.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

#define MAX_PROTECTED      4U
#define PROGRAM_TIMEOUT_US 1000U /* DS8626 Table 40: 100 us max per word */

static bm_flash_range_t s_prot[MAX_PROTECTED];
static size_t s_nprot;
static uint32_t s_psize = (uint32_t)BM_FLASH_PSIZE_X32;
static bm_flash_stats_t s_stats;

#if defined(BM_HOST) && BM_HOST
static uint32_t s_image_start;
static uint32_t s_image_end;
/* Host: flash contents live in a buffer so read-back and erased checks work. */
uint8_t g_bm_fake_flash[BM_FLASH_SIZE];
#define FLASH_PTR(addr) (&g_bm_fake_flash[(addr) - BM_FLASH_BASE_ADDR])
#else
extern uint32_t __vectors_start;
extern uint32_t __image_end;
static uint32_t s_image_start;
static uint32_t s_image_end;
#define FLASH_PTR(addr) ((volatile uint8_t *)(uintptr_t)(addr))
#endif

void bm_flash_set_image_range(uint32_t start, uint32_t end)
{
    s_image_start = start;
    s_image_end = end;
}

int bm_flash_sector_of(uint32_t addr)
{
    if ((addr < BM_FLASH_BASE_ADDR) || (addr >= (BM_FLASH_BASE_ADDR + BM_FLASH_SIZE))) {
        return -1;
    }
    const uint32_t off = addr - BM_FLASH_BASE_ADDR;
    if (off < 0x10000UL) {
        return (int)(off / 0x4000UL);
    }
    if (off < 0x20000UL) {
        return 4;
    }
    return 5 + (int)((off - 0x20000UL) / 0x20000UL);
}

uint32_t bm_flash_sector_size(int sector)
{
    if ((sector < 0) || (sector >= BM_FLASH_SECTORS)) {
        return 0U;
    }
    if (sector < 4) {
        return 0x4000UL;
    }
    return (sector == 4) ? 0x10000UL : 0x20000UL;
}

uint32_t bm_flash_sector_addr(int sector)
{
    if ((sector < 0) || (sector >= BM_FLASH_SECTORS)) {
        return 0U;
    }
    if (sector < 4) {
        return BM_FLASH_BASE_ADDR + ((uint32_t)sector * 0x4000UL);
    }
    if (sector == 4) {
        return BM_FLASH_BASE_ADDR + 0x10000UL;
    }
    return BM_FLASH_BASE_ADDR + 0x20000UL + ((uint32_t)(sector - 5) * 0x20000UL);
}

uint32_t bm_flash_erase_timeout_us(int sector)
{
    /* x32 maximums: 500 ms (16 KB), 1.1 s (64 KB), 2 s (128 KB); doubled so
     * an aged part still fits (05-emulator-first-plan.md rule 5). */
    const uint32_t size = bm_flash_sector_size(sector);
    if (size == 0x4000UL) {
        return 1000000UL;
    }
    return (size == 0x10000UL) ? 2200000UL : 4000000UL;
}

bm_err_t bm_flash_init(const bm_flash_range_t *protected_ranges, size_t n)
{
    if ((n > MAX_PROTECTED) || ((protected_ranges == NULL) && (n > 0U))) {
        return BM_ERR_BADARG;
    }
    for (size_t i = 0U; i < n; i++) {
        s_prot[i] = protected_ranges[i];
    }
    s_nprot = n;
#if !(defined(BM_HOST) && BM_HOST)
    s_image_start = (uint32_t)(uintptr_t)&__vectors_start;
    s_image_end = (uint32_t)(uintptr_t)&__image_end;
#endif
    return BM_OK;
}

bm_err_t bm_flash_set_psize(bm_flash_psize_t psize)
{
    /* Only x32 is valid for this board's 2.7 to 3.6 V supply (RM0090
     * program/erase parallelism table); x64 needs an external VPP. */
    if (psize != BM_FLASH_PSIZE_X32) {
        return BM_ERR_BADARG;
    }
    s_psize = (uint32_t)psize;
    return BM_OK;
}

bm_err_t bm_flash_sr_to_err(uint32_t sr)
{
    if ((sr & BM_FLASH_SR_PGSERR) != 0U) {
        return BM_FLASH_ERR_PGS;
    }
    if ((sr & BM_FLASH_SR_PGPERR) != 0U) {
        return BM_FLASH_ERR_PGP;
    }
    if ((sr & BM_FLASH_SR_PGAERR) != 0U) {
        return BM_FLASH_ERR_PGA;
    }
    if ((sr & BM_FLASH_SR_WRPERR) != 0U) {
        return BM_FLASH_ERR_WRP;
    }
    if ((sr & BM_FLASH_SR_OPERR) != 0U) {
        return BM_FLASH_ERR_OP;
    }
    return BM_OK;
}

static bool overlaps(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1)
{
    return (a0 < b1) && (b0 < a1);
}

bm_err_t bm_flash_check_range(uint32_t addr, size_t len)
{
    const uint32_t end = addr + (uint32_t)len;
    if ((len == 0U) || (addr < BM_FLASH_BASE_ADDR) || (end > (BM_FLASH_BASE_ADDR + BM_FLASH_SIZE)) || (end < addr)) {
        return BM_ERR_BADADDR;
    }
    if ((s_image_end > s_image_start) && overlaps(addr, end, s_image_start, s_image_end)) {
        return BM_ERR_BADADDR;
    }
    for (size_t i = 0U; i < s_nprot; i++) {
        if (overlaps(addr, end, s_prot[i].start, s_prot[i].end)) {
            return BM_ERR_BADADDR;
        }
    }
    return BM_OK;
}

bm_err_t bm_flash_unlock(void)
{
    if ((BM_RD(BM_FLASHIF->CR) & BM_FLASH_CR_LOCK) == 0U) {
        return BM_OK;
    }
    BM_WR(BM_FLASHIF->KEYR, BM_FLASH_KEY1);
    BM_WR(BM_FLASHIF->KEYR, BM_FLASH_KEY2);
    return ((BM_RD(BM_FLASHIF->CR) & BM_FLASH_CR_LOCK) == 0U) ? BM_OK : BM_ERR_HW;
}

void bm_flash_lock(void)
{
    BM_SET(BM_FLASHIF->CR, BM_FLASH_CR_LOCK);
}

/* Wait for BSY = 0 without touching flash: this function and everything it
 * calls run from SRAM (BM-FLASH-07). It refreshes the IWDG, harmless when
 * the watchdog has not been started. Returns 0 or the timeout marker. */
__attribute__((section(".ramfunc"), noinline)) static uint32_t wait_not_busy_ram(uint32_t timeout_cycles)
{
    const volatile uint32_t *sr = &BM_FLASHIF->SR;
    const volatile uint32_t *cyc = &BM_DWT->CYCCNT;
    volatile uint32_t *kr = &BM_IWDG->KR;
    const uint32_t start = bm_reg_read(cyc);
    uint32_t spins = 0U;
    while ((bm_reg_read(sr) & BM_FLASH_SR_BSY) != 0U) {
        if ((++spins & 0x3FFU) == 0U) {
            bm_reg_write(kr, BM_IWDG_KEY_REFRESH);
        }
        if ((uint32_t)(bm_reg_read(cyc) - start) > timeout_cycles) {
            return 1U;
        }
    }
    return 0U;
}

static uint32_t us_to_cycles(uint32_t us)
{
    const uint32_t per_us = g_bm_hclk_hz / 1000000UL;
    return us * ((per_us == 0U) ? 1U : per_us);
}

static void reset_caches(void)
{
    /* RM0090 ART accelerator: a cache may only be reset while disabled
     * (BM-FLASH-08). Data and instruction caches both, since a written
     * sector may hold code. */
    const uint32_t acr = BM_RD(BM_FLASHIF->ACR);
    BM_CLR(BM_FLASHIF->ACR, BM_FLASH_ACR_DCEN | BM_FLASH_ACR_ICEN);
    BM_SET(BM_FLASHIF->ACR, BM_FLASH_ACR_DCRST | BM_FLASH_ACR_ICRST);
    BM_CLR(BM_FLASHIF->ACR, BM_FLASH_ACR_DCRST | BM_FLASH_ACR_ICRST);
    BM_SET(BM_FLASHIF->ACR, acr & (BM_FLASH_ACR_DCEN | BM_FLASH_ACR_ICEN));
}

static bm_err_t finish(bm_err_t err)
{
    const uint32_t sr = BM_RD(BM_FLASHIF->SR);
    if ((sr & BM_FLASH_SR_ERRORS) != 0U) {
        BM_WR(BM_FLASHIF->SR, sr & BM_FLASH_SR_ERRORS); /* write 1 to clear */
        if (err == BM_OK) {
            err = bm_flash_sr_to_err(sr);
        }
    }
    if ((sr & BM_FLASH_SR_EOP) != 0U) {
        BM_WR(BM_FLASHIF->SR, BM_FLASH_SR_EOP);
    }
    BM_CLR(BM_FLASHIF->CR, BM_FLASH_CR_PG | BM_FLASH_CR_SER | BM_FLASH_CR_SNB_Msk);
    bm_flash_lock();
    reset_caches();
    if (err != BM_OK) {
        s_stats.errors++;
    }
    return err;
}

static volatile bool s_inhibit;

void bm_flash_set_inhibit(bool inhibit)
{
    s_inhibit = inhibit;
}

bool bm_flash_inhibited(void)
{
    return s_inhibit;
}

static bm_err_t prepare(void)
{
    if (s_inhibit) {
        return BM_ERR_STATE;
    }
    if ((BM_RD(BM_FLASHIF->SR) & BM_FLASH_SR_BSY) != 0U) {
        return BM_ERR_BUSY;
    }
    const bm_err_t err = bm_flash_unlock();
    if (err != BM_OK) {
        return err;
    }
    /* Clear stale error flags left by an earlier operation (BM-FLASH-03). */
    BM_WR(BM_FLASHIF->SR, BM_FLASH_SR_ERRORS | BM_FLASH_SR_EOP);
    return BM_OK;
}

bm_err_t bm_flash_erase_sector(int sector)
{
    const uint32_t base = bm_flash_sector_addr(sector);
    if ((base == 0U) || (bm_flash_check_range(base, bm_flash_sector_size(sector)) != BM_OK)) {
        return BM_ERR_BADADDR;
    }
    bm_err_t err = prepare();
    if (err != BM_OK) {
        return err;
    }
    BM_MOD(BM_FLASHIF->CR, BM_FLASH_CR_PSIZE_Msk | BM_FLASH_CR_SNB_Msk | BM_FLASH_CR_PG,
           BM_FIELD(s_psize, BM_FLASH_CR_PSIZE_Pos) | BM_FIELD((uint32_t)sector, BM_FLASH_CR_SNB_Pos) |
               BM_FLASH_CR_SER);
    const uint32_t prim = bm_crit_enter_all();
    const uint32_t t0 = bm_dwt_cycles();
    BM_SET(BM_FLASHIF->CR, BM_FLASH_CR_STRT);
    const uint32_t timed_out = wait_not_busy_ram(us_to_cycles(bm_flash_erase_timeout_us(sector)));
    const uint32_t t1 = bm_dwt_cycles();
    bm_crit_exit_all(prim);
    s_stats.last_erase_us = (t1 - t0) / ((g_bm_hclk_hz / 1000000UL) == 0U ? 1U : (g_bm_hclk_hz / 1000000UL));
    s_stats.erases++;
#if defined(BM_HOST) && BM_HOST
    (void)memset(FLASH_PTR(base), 0xFF, bm_flash_sector_size(sector));
#endif
    err = finish((timed_out != 0U) ? BM_ERR_TIMEOUT : BM_OK);
    return err;
}

bm_err_t bm_flash_program(uint32_t addr, const void *data, size_t len)
{
    if ((data == NULL) || ((addr & 3U) != 0U) || ((len & 3U) != 0U)) {
        return BM_ERR_BADARG;
    }
    bm_err_t err = bm_flash_check_range(addr, len);
    if (err != BM_OK) {
        return err;
    }
    const uint8_t *src = (const uint8_t *)data;
    for (size_t i = 0U; i < len; i += 4U) {
        uint32_t cur;
        (void)memcpy(&cur, (const void *)(uintptr_t)FLASH_PTR(addr + (uint32_t)i), 4U);
        if (cur != 0xFFFFFFFFUL) {
            return BM_ERR_STATE; /* programming only clears bits */
        }
    }
    err = prepare();
    if (err != BM_OK) {
        return err;
    }
    BM_MOD(BM_FLASHIF->CR, BM_FLASH_CR_PSIZE_Msk | BM_FLASH_CR_SER | BM_FLASH_CR_SNB_Msk,
           BM_FIELD(s_psize, BM_FLASH_CR_PSIZE_Pos) | BM_FLASH_CR_PG);
    bm_mpu_flash_writable(true); /* MPU region 0 is read-only otherwise */
    for (size_t i = 0U; (i < len) && (err == BM_OK); i += 4U) {
        uint32_t word;
        (void)memcpy(&word, &src[i], 4U);
        const uint32_t a = addr + (uint32_t)i;
        const uint32_t prim = bm_crit_enter_all();
#if defined(BM_HOST) && BM_HOST
        (void)memcpy(FLASH_PTR(a), &word, 4U);
#else
        *(volatile uint32_t *)(uintptr_t)a = word;
#endif
        const uint32_t timed_out = wait_not_busy_ram(us_to_cycles(PROGRAM_TIMEOUT_US));
        bm_crit_exit_all(prim);
        if (timed_out != 0U) {
            err = BM_ERR_TIMEOUT;
            break;
        }
        const bm_err_t ferr = bm_flash_sr_to_err(BM_RD(BM_FLASHIF->SR));
        if (ferr != BM_OK) {
            err = ferr;
            break;
        }
        uint32_t back;
        (void)memcpy(&back, (const void *)(uintptr_t)FLASH_PTR(a), 4U);
        if (back != word) {
            err = BM_ERR_HW;
            break;
        }
        s_stats.words_programmed++;
    }
    bm_mpu_flash_writable(false);
    return finish(err);
}

bool bm_flash_is_erased(uint32_t addr, size_t len)
{
    if ((addr < BM_FLASH_BASE_ADDR) || ((addr + len) > (BM_FLASH_BASE_ADDR + BM_FLASH_SIZE))) {
        return false;
    }
    for (size_t i = 0U; i < len; i++) {
        if (FLASH_PTR(addr + (uint32_t)i)[0] != 0xFFU) {
            return false;
        }
    }
    return true;
}

bm_err_t bm_flash_crc32_hw(uint32_t addr, size_t len, uint32_t *crc)
{
    if (((addr & 3U) != 0U) || ((len & 3U) != 0U) || (addr < BM_FLASH_BASE_ADDR) ||
        ((addr + len) > (BM_FLASH_BASE_ADDR + BM_FLASH_SIZE))) {
        return BM_ERR_BADARG;
    }
    return bm_crc_hw((const uint32_t *)(const void *)(uintptr_t)FLASH_PTR(addr), len / 4U, crc);
}

void bm_flash_get_stats(bm_flash_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

#if !defined(BM_RELEASE) || !BM_RELEASE
bm_err_t bm_flash_test_raw_program(uint32_t addr, uint32_t word, uint32_t psize, bool leave_ser)
{
    /* Deliberately wrong sequences for fault injection: the hardware raises
     * PGSERR (PG with SER set), PGAERR (misaligned) or PGPERR (PSIZE). */
    if (bm_flash_sector_of(addr) != BM_FLASH_TEST_SECTOR) {
        return BM_ERR_BADADDR;
    }
    bm_err_t err = prepare();
    if (err != BM_OK) {
        return err;
    }
    uint32_t cr = BM_FIELD(psize & 3U, BM_FLASH_CR_PSIZE_Pos) | BM_FLASH_CR_PG;
    if (leave_ser) {
        cr |= BM_FLASH_CR_SER | BM_FIELD(BM_FLASH_TEST_SECTOR, BM_FLASH_CR_SNB_Pos);
    }
    BM_WR(BM_FLASHIF->CR, cr);
    bm_mpu_flash_writable(true);
    const uint32_t prim = bm_crit_enter_all();
#if defined(BM_HOST) && BM_HOST
    (void)word;
#else
    *(volatile uint32_t *)(uintptr_t)addr = word;
#endif
    const uint32_t timed_out = wait_not_busy_ram(us_to_cycles(PROGRAM_TIMEOUT_US));
    bm_crit_exit_all(prim);
    bm_mpu_flash_writable(false);
    return finish((timed_out != 0U) ? BM_ERR_TIMEOUT : BM_OK);
}
#endif
