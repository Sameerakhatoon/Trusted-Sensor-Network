/* SPDX-License-Identifier: Apache-2.0 */
#include "test_support.h"

#include <string.h>

#include "bm_regs.h"

bm_test_hw_t g_test_hw;

#define RCC_CR   (BM_RCC_BASE + 0x00U)
#define RCC_CFGR (BM_RCC_BASE + 0x08U)
#define FLASH_SR (BM_FLASHIF_BASE + 0x0CU)
#define FLASH_CR (BM_FLASHIF_BASE + 0x10U)

static bool is_dma_cr(uint32_t addr)
{
    const bool d1 = (addr >= BM_DMA1_BASE + 0x10U) && (addr < BM_DMA1_BASE + 0xD0U);
    const bool d2 = (addr >= BM_DMA2_BASE + 0x10U) && (addr < BM_DMA2_BASE + 0xD0U);
    const uint32_t base = d1 ? BM_DMA1_BASE : BM_DMA2_BASE;
    return (d1 || d2) && (((addr - base - 0x10U) % 0x18U) == 0U);
}

void bm_test_basic_write_hook(uint32_t addr, uint32_t value)
{
    if (addr == RCC_CR) {
        uint32_t v = value;
        v = (v & BM_RCC_CR_HSION) ? (v | BM_RCC_CR_HSIRDY) : (v & ~BM_RCC_CR_HSIRDY);
        v = ((v & BM_RCC_CR_HSEON) && !g_test_hw.hse_dead) ? (v | BM_RCC_CR_HSERDY) : (v & ~BM_RCC_CR_HSERDY);
        v = ((v & BM_RCC_CR_PLLON) && !g_test_hw.pll_dead) ? (v | BM_RCC_CR_PLLRDY) : (v & ~BM_RCC_CR_PLLRDY);
        bm_fake_put(RCC_CR, v);
    } else if (addr == RCC_CFGR) {
        const uint32_t sw = value & BM_RCC_CFGR_SW_Msk;
        bm_fake_put(RCC_CFGR, (value & ~BM_RCC_CFGR_SWS_Msk) | (sw << BM_RCC_CFGR_SWS_Pos));
    } else if (is_dma_cr(addr)) {
        if (g_test_hw.dma_drop_mode) {
            bm_fake_put(addr, value & ~(BM_DMA_SCR_CIRC | BM_DMA_SCR_HTIE));
        }
    } else if (addr == FLASH_CR) {
        /* STRT or a PG write starts an operation: raise the configured error
         * flags. BSY is never left set (the fake completes at once). */
        if ((value & BM_FLASH_CR_STRT) != 0U) {
            bm_fake_put(FLASH_SR, bm_fake_get(FLASH_SR) | g_test_hw.flash_sr_on_op | BM_FLASH_SR_EOP);
        }
    } else if (addr == FLASH_SR) {
        /* rc_w1: writing 1 clears the bit */
        bm_fake_put(FLASH_SR, 0U);
    } else if (addr == BM_FLASHIF_BASE + 0x04U) { /* KEYR */
        static uint32_t last;
        if ((last == BM_FLASH_KEY1) && (value == BM_FLASH_KEY2)) {
            bm_fake_put(FLASH_CR, bm_fake_get(FLASH_CR) & ~BM_FLASH_CR_LOCK);
        }
        last = value;
    } else {
        /* plain memory */
    }
}

void bm_test_reset(void)
{
    bm_fake_reset();
    memset(&g_test_hw, 0, sizeof g_test_hw);
    bm_fake_set_write_hook(bm_test_basic_write_hook);
}
