/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Flash erase and program for the bootloader (RM0090 s3.6), lean local code
 * over repo 1's register layer (ADR-13). In the application, repo 1's
 * bm_flash driver does the same job with RAM-resident busy-waits; the
 * bootloader needs none of that, because nothing has to keep running while
 * the single flash bank is busy: the CPU simply stalls on the next fetch
 * until BSY clears (RM0090 s3.6), and the IWDG is kicked before each erase
 * (SB-WDG-01; one 128 KB erase, up to 2 s, is below the 2.7 s worst-case
 * timeout).
 *
 * Parallelism x32 for the main array (VDD 2.7 to 3.6 V with BOR level 3,
 * spec s6.5.6 item 5), x8 for OTP bytes. Every programmed word is read back.
 * TP_FLASHOP (PE7) is high from just before STRT or the first write until
 * BSY clears (SB-FI-01).
 */
#include <string.h>

#include "bm_regs.h"
#include "hal.h"
#include "tsn_layout.h"

#define KEY1         0x45670123u
#define KEY2         0xCDEF89ABu
#define SR_EOP       (1u << 0)
#define SR_ERRS      0xF2u /* OPERR WRPERR PGAERR PGPERR PGSERR */
#define SR_BSY       (1u << 16)
#define CR_PG        (1u << 0)
#define CR_SER       (1u << 1)
#define CR_SNB_POS   3u
#define CR_PSIZE_X32 (2u << 8)
#define CR_STRT      (1u << 16)
#define CR_LOCK      (1u << 31)

static uint32_t g_ops;

#if defined(TSN_HIL_HOOKS) && (TSN_HIL_HOOKS != 0)
/* fw-hil: breakpoint targets for the FI-03 gdb sweep (called right after an
 * operation starts) and a BSY mirror on PE11 for LA-03. */
void hal_flash_erase_started(void) __attribute__((noinline, used));
void hal_flash_prog_started(void) __attribute__((noinline, used));
void hal_flash_erase_started(void)
{
    hal_tp(TP_AUX, true);
    __asm volatile("" ::: "memory");
}
void hal_flash_prog_started(void)
{
    hal_tp(TP_AUX, true);
    __asm volatile("" ::: "memory");
}
#define OP_STARTED(fn)   fn()
#define BSY_MIRROR_OFF() hal_tp(TP_AUX, false)
#else
#define OP_STARTED(fn)   ((void)0)
#define BSY_MIRROR_OFF() ((void)0)
#endif

static void unlock(void)
{
    if ((BM_RD(BM_FLASHIF->CR) & CR_LOCK) != 0u) {
        BM_WR(BM_FLASHIF->KEYR, KEY1);
        BM_WR(BM_FLASHIF->KEYR, KEY2);
    }
    while ((BM_RD(BM_FLASHIF->SR) & SR_BSY) != 0u) {
    }
}

static int wait_done(void)
{
    while ((BM_RD(BM_FLASHIF->SR) & SR_BSY) != 0u) {
    }
    BSY_MIRROR_OFF();
    hal_tp(TP_FLASHOP, false);
    uint32_t sr = BM_RD(BM_FLASHIF->SR);
    BM_WR(BM_FLASHIF->SR, SR_ERRS | SR_EOP); /* write 1 to clear */
    BM_WR(BM_FLASHIF->CR, CR_LOCK);
    g_ops++;
    return ((sr & SR_ERRS) == 0u) ? 0 : -1;
}

/* Sector number for a sector base address, or -1 (RM0090 s3.3 table 5). */
static int sector_of(uint32_t addr)
{
    int s = -1;
    if ((addr >= TSN_FLASH_BASE) && (addr < (TSN_FLASH_BASE + 0x10000u))) {
        s = ((addr & 0x3FFFu) == 0u) ? (int)((addr - TSN_FLASH_BASE) >> 14) : -1;
    } else if (addr == 0x08010000u) {
        s = 4;
    } else if ((addr > 0x08010000u) && (addr < (TSN_FLASH_BASE + TSN_FLASH_SIZE)) &&
               ((addr & 0x1FFFFu) == 0u)) {
        s = (int)(4u + ((addr - TSN_FLASH_BASE) >> 17));
    } else {
        s = -1;
    }
    return s;
}

static int f_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    int s = sector_of(addr);
    if ((s < 2) || (s > 11)) {
        return -1; /* never S0 or S1: the bootloader itself */
    }
    uint32_t cr = CR_PSIZE_X32 | CR_SER | ((uint32_t)s << CR_SNB_POS);
    hal_iwdg_kick();
    unlock();
    BM_WR(BM_FLASHIF->CR, cr);
    hal_tp(TP_FLASHOP, true);
    BM_WR(BM_FLASHIF->CR, cr | CR_STRT);
    OP_STARTED(hal_flash_erase_started);
    return wait_done();
}

static int f_program(void *ctx, uint32_t addr, const uint32_t *words, size_t n)
{
    (void)ctx;
    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)addr;
    if (((addr & 3u) != 0u) || (addr < (TSN_BL_BASE + TSN_BL_SIZE)) ||
        ((addr + (n * 4u)) > (TSN_FLASH_BASE + TSN_FLASH_SIZE))) {
        return -1;
    }
    unlock();
    BM_WR(BM_FLASHIF->CR, CR_PSIZE_X32 | CR_PG);
    hal_tp(TP_FLASHOP, true);
    for (size_t i = 0u; i < n; i++) {
        dst[i] = words[i];
        if (i == 0u) {
            OP_STARTED(hal_flash_prog_started);
        }
        while ((BM_RD(BM_FLASHIF->SR) & SR_BSY) != 0u) {
        }
    }
    int rc = wait_done();
    for (size_t i = 0u; (rc == 0) && (i < n); i++) {
        if (dst[i] != words[i]) {
            rc = -1; /* read-back */
        }
    }
    return rc;
}

static int f_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    (void)memcpy(buf, (const void *)(uintptr_t)addr, n);
    return 0;
}

static int otp_program(void *ctx, uint32_t addr, uint8_t value)
{
    (void)ctx;
    if ((addr < TSN_OTP_BASE) || (addr >= (TSN_OTP_LOCK_BASE + 16u))) {
        return -1;
    }
    unlock();
    BM_WR(BM_FLASHIF->CR, CR_PG); /* PSIZE x8 */
    hal_tp(TP_FLASHOP, true);
    *(volatile uint8_t *)(uintptr_t)addr = value;
    return wait_done(); /* WRPERR on a locked OTP block */
}

static const bs_flash_if_t k_flash = {f_erase, f_program, f_read, NULL};
static const otp_if_t k_otp = {f_read, otp_program, NULL};

const bs_flash_if_t *hal_flash_if(void)
{
    return &k_flash;
}

const otp_if_t *hal_otp_if(void)
{
    return &k_otp;
}

uint32_t hal_flash_ops(void);
uint32_t hal_flash_ops(void)
{
    return g_ops;
}
