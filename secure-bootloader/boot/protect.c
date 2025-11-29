/* SPDX-License-Identifier: Apache-2.0 */
#include "protect.h"

void optbytes_decode(uint32_t optcr, optbytes_t *out)
{
    out->optlock = (optcr & 1u) != 0u;
    out->bor_lev = (uint8_t)((optcr >> 2) & 3u);
    out->wdg_sw = ((optcr >> 5) & 1u) != 0u;
    out->rdp_byte = (uint8_t)(optcr >> 8);
    out->nwrp = (uint16_t)((optcr >> 16) & 0x0FFFu);
    if (out->rdp_byte == RDP_LEVEL0_BYTE) {
        out->rdp_level = 0u;
    } else if (out->rdp_byte == RDP_LEVEL2_BYTE) {
        out->rdp_level = 2u;
    } else {
        out->rdp_level = 1u; /* any other value (RM0090 s3.7.3) */
    }
}

static bool wrp_ok(const optbytes_t *o)
{
    return (o->nwrp & WRP_PROD_MASK) == 0u; /* 0 means protected (RM0090 s3.9.9) */
}

bool optbytes_match(const optbytes_t *o, bool production)
{
    bool ok = false;
    if (production) {
        ok = (o->rdp_level >= 1u) && wrp_ok(o) && (o->bor_lev == BOR_LEVEL3) && !o->wdg_sw;
    } else {
        ok = (o->rdp_level == 0u);
    }
    return ok;
}

uint8_t optbytes_flags(const optbytes_t *o, bool production)
{
    uint8_t f = 0u;
    if (production) {
        f |= 0x02u;
    }
    if (o->rdp_level >= 1u) {
        f |= 0x04u;
    }
    if (wrp_ok(o)) {
        f |= 0x08u;
    }
    if (!optbytes_match(o, production)) {
        f |= 0x10u;
    }
    return f;
}

void optbytes_canonical(const optbytes_t *o, uint8_t out[4])
{
    out[0] = o->rdp_byte;
    out[1] = (uint8_t)(o->nwrp & 0xFFu);
    out[2] = (uint8_t)(o->nwrp >> 8);
    out[3] = (uint8_t)((o->bor_lev << 1) | (o->wdg_sw ? 1u : 0u));
}

uint32_t optbytes_provision_value(uint32_t current)
{
    uint32_t v = current;
    v &= ~((0x0FFFu << 16) | (0xFFu << 8) | (3u << 2) | (1u << 5) | 3u);
    v |= (0x0FFFu & ~WRP_PROD_MASK) << 16; /* nWRP0, nWRP1, nWRP11 = 0 */
    v |= (uint32_t)RDP_PROVISION_BYTE << 8;
    v |= (uint32_t)BOR_LEVEL3 << 2;        /* WDG_SW = 0: hardware IWDG */
    return v;
}

#if defined(__arm__)
#define FLASH_OPTKEYR (*(volatile uint32_t *)0x40023C08u)
#define FLASH_OPTCR (*(volatile uint32_t *)0x40023C14u)
#define SCB_CCR (*(volatile uint32_t *)0xE000ED14u)
#define SCB_CFSR (*(volatile uint32_t *)0xE000ED28u)
#define CCR_BFHFNMIGN (1u << 8)
#define CFSR_BFSR_MASK 0x0000FF00u

int protect_lock_until_reset(void)
{
    uint32_t ccr = SCB_CCR;
    FLASH_OPTCR |= 1u;                   /* 1. OPTLOCK */
    SCB_CCR = ccr | CCR_BFHFNMIGN;       /* 2. ignore data bus faults at priority -1 */
    __asm volatile("dsb\n isb\n cpsid f" ::: "memory"); /* 3. FAULTMASK */
    FLASH_OPTKEYR = 0u;                  /* 4. a wrong key pair: locked until reset */
    FLASH_OPTKEYR = 0u;
    __asm volatile("dsb" ::: "memory");
    __asm volatile("cpsie f\n isb" ::: "memory"); /* 5. */
    SCB_CCR = ccr;
    SCB_CFSR = CFSR_BFSR_MASK;           /* clear any bus fault status (write 1) */
    return ((FLASH_OPTCR & 1u) != 0u) ? 0 : -1; /* 6. OPTLOCK must read 1 */
}
#endif
