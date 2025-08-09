/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_nvic.h"

#include "bm_core_regs.h"
#include "bm_cpu.h"

uint32_t bm_nvic_aircr_value(uint32_t current_aircr)
{
    /* Writes to AIRCR are ignored unless VECTKEY 0x05FA is in the top half. */
    return BM_SCB_AIRCR_VECTKEY | (current_aircr & 0x0000F8FFUL & ~BM_SCB_AIRCR_SYSRESETREQ) |
           BM_FIELD(BM_NVIC_PRIGROUP, BM_SCB_AIRCR_PRIGROUP_Pos);
}

static void set_level(int irq, uint8_t level)
{
    const uint32_t byte = bm_nvic_level_to_byte(level);
    if (irq < 0) {
        /* System handler n (4 to 15) at SHPR byte n - 4. */
        const uint32_t n = (uint32_t)(irq + 16);
        const uint32_t idx = (n - 4U) / 4U;
        const uint32_t shift = ((n - 4U) % 4U) * 8U;
        BM_MOD(BM_SCB->SHPR[idx], 0xFFUL << shift, byte << shift);
    } else {
        const uint32_t n = (uint32_t)irq;
        BM_MOD(BM_NVIC->IPR[n / 4U], 0xFFUL << ((n % 4U) * 8U), byte << ((n % 4U) * 8U));
    }
}

void bm_nvic_init(void)
{
    BM_WR(BM_SCB->AIRCR, bm_nvic_aircr_value(BM_RD(BM_SCB->AIRCR)));
    set_level(BM_IRQ_MEMMANAGE, BM_PRIO_FAULTS);
    set_level(BM_IRQ_BUSFAULT, BM_PRIO_FAULTS);
    set_level(BM_IRQ_USAGEFAULT, BM_PRIO_FAULTS);
    set_level(BM_IRQ_PENDSV, BM_PRIO_LOWEST);
    set_level(BM_IRQ_SYSTICK, BM_PRIO_SYSTICK);
    BM_SET(BM_SCB->SHCSR, BM_SCB_SHCSR_MEMFAULTENA | BM_SCB_SHCSR_BUSFAULTENA | BM_SCB_SHCSR_USGFAULTENA);
    bm_dsb();
    bm_isb();
}

bm_err_t bm_nvic_enable(int irq, uint8_t level)
{
    if ((level > BM_PRIO_LOWEST) || (irq >= (int)BM_IRQ_COUNT) || (irq < -12)) {
        return BM_ERR_BADARG;
    }
    set_level(irq, level);
    if (irq >= 0) {
        const uint32_t n = (uint32_t)irq;
        BM_WR(BM_NVIC->ICPR[n / 32U], BM_BIT(n % 32U));
        BM_WR(BM_NVIC->ISER[n / 32U], BM_BIT(n % 32U));
    }
    return BM_OK;
}

bm_err_t bm_nvic_enable_rtos(int irq, uint8_t level)
{
    if (level < BM_PRIO_RTOS_MIN) {
        return BM_ERR_BADARG;
    }
    return bm_nvic_enable(irq, level);
}

void bm_nvic_disable(int irq)
{
    if ((irq >= 0) && (irq < (int)BM_IRQ_COUNT)) {
        const uint32_t n = (uint32_t)irq;
        BM_WR(BM_NVIC->ICER[n / 32U], BM_BIT(n % 32U));
        bm_dsb();
        bm_isb();
    }
}

void bm_nvic_set_pending(int irq)
{
    if ((irq >= 0) && (irq < (int)BM_IRQ_COUNT)) {
        const uint32_t n = (uint32_t)irq;
        BM_WR(BM_NVIC->ISPR[n / 32U], BM_BIT(n % 32U));
    }
}

void bm_nvic_clear_pending(int irq)
{
    if ((irq >= 0) && (irq < (int)BM_IRQ_COUNT)) {
        const uint32_t n = (uint32_t)irq;
        BM_WR(BM_NVIC->ICPR[n / 32U], BM_BIT(n % 32U));
    }
}

bool bm_nvic_is_enabled(int irq)
{
    if ((irq < 0) || (irq >= (int)BM_IRQ_COUNT)) {
        return false;
    }
    const uint32_t n = (uint32_t)irq;
    return (BM_RD(BM_NVIC->ISER[n / 32U]) & BM_BIT(n % 32U)) != 0U;
}

uint8_t bm_nvic_get_level(int irq)
{
    uint32_t word;
    uint32_t shift;
    if (irq < 0) {
        const uint32_t n = (uint32_t)(irq + 16);
        word = BM_RD(BM_SCB->SHPR[(n - 4U) / 4U]);
        shift = ((n - 4U) % 4U) * 8U;
    } else {
        const uint32_t n = (uint32_t)irq;
        word = BM_RD(BM_NVIC->IPR[n / 4U]);
        shift = (n % 4U) * 8U;
    }
    return (uint8_t)(((word >> shift) & 0xFFU) >> (8U - BM_PRIO_BITS));
}

uint32_t bm_crit_enter(void)
{
    const uint32_t prev = bm_get_basepri();
    const uint32_t mask = bm_nvic_level_to_byte(BM_PRIO_RTOS_MIN);
    /* Never lower an existing mask: a smaller nonzero BASEPRI masks more. */
    if ((prev == 0U) || (prev > mask)) {
        bm_set_basepri(mask);
        bm_isb();
    }
    return prev;
}

void bm_crit_exit(uint32_t prev)
{
    bm_set_basepri(prev);
    bm_isb();
}

uint32_t bm_crit_enter_all(void)
{
    const uint32_t prev = bm_get_primask();
    bm_irq_disable();
    return prev;
}

void bm_crit_exit_all(uint32_t prev)
{
    if ((prev & 1U) == 0U) {
        bm_irq_enable();
    }
}
