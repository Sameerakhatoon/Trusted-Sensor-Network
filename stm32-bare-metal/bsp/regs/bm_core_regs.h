/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Cortex-M4 system registers, written from the ARMv7-M Architecture Reference
 * Manual (DDI 0403, System Control Space chapter) and PM0214.
 *
 * ADR-013 records why this repo uses its own definitions instead of
 * CMSIS-Core's core_cm4.h: the same BM_PERIPH() mechanism then works for core
 * and device registers, so host tests can fake SCB, NVIC and the MPU exactly
 * like a peripheral.
 */
#ifndef BM_CORE_REGS_H
#define BM_CORE_REGS_H

#include <stddef.h>
#include <stdint.h>

#include "bm_regs.h"

/* System control block, 0xE000ED00 */
typedef struct {
    volatile uint32_t CPUID;   /* 0x00 */
    volatile uint32_t ICSR;    /* 0x04 */
    volatile uint32_t VTOR;    /* 0x08 */
    volatile uint32_t AIRCR;   /* 0x0C */
    volatile uint32_t SCR;     /* 0x10 */
    volatile uint32_t CCR;     /* 0x14 */
    volatile uint32_t SHPR[3]; /* 0x18 */
    volatile uint32_t SHCSR;   /* 0x24 */
    volatile uint32_t CFSR;    /* 0x28 */
    volatile uint32_t HFSR;    /* 0x2C */
    volatile uint32_t DFSR;    /* 0x30 */
    volatile uint32_t MMFAR;   /* 0x34 */
    volatile uint32_t BFAR;    /* 0x38 */
    volatile uint32_t AFSR;    /* 0x3C */
    uint32_t reserved0[18];    /* 0x40 */
    volatile uint32_t CPACR;   /* 0x88 */
} bm_scb_t;
BM_REG_AT(bm_scb_t, SHCSR, 0x24);
BM_REG_AT(bm_scb_t, AFSR, 0x3C);
BM_REG_AT(bm_scb_t, CPACR, 0x88);

#define BM_SCB_ICSR_VECTACTIVE_Msk  0x1FFUL
#define BM_SCB_ICSR_PENDSTSET       BM_BIT(26)
#define BM_SCB_ICSR_PENDSVSET       BM_BIT(28)
#define BM_SCB_AIRCR_VECTKEY        (0x05FAUL << 16)
#define BM_SCB_AIRCR_PRIGROUP_Pos   8U
#define BM_SCB_AIRCR_PRIGROUP_Msk   (7UL << 8)
#define BM_SCB_AIRCR_SYSRESETREQ    BM_BIT(2)
#define BM_SCB_SCR_SLEEPONEXIT      BM_BIT(1)
#define BM_SCB_SCR_SLEEPDEEP        BM_BIT(2)
#define BM_SCB_SCR_SEVONPEND        BM_BIT(4)
#define BM_SCB_CCR_UNALIGN_TRP      BM_BIT(3)
#define BM_SCB_CCR_DIV_0_TRP        BM_BIT(4)
#define BM_SCB_SHCSR_MEMFAULTENA    BM_BIT(16)
#define BM_SCB_SHCSR_BUSFAULTENA    BM_BIT(17)
#define BM_SCB_SHCSR_USGFAULTENA    BM_BIT(18)
#define BM_SCB_CPACR_CP10_CP11_FULL (0xFUL << 20)

/* CFSR = MMFSR (bits 0-7) | BFSR (8-15) | UFSR (16-31) */
#define BM_CFSR_IACCVIOL    BM_BIT(0)
#define BM_CFSR_DACCVIOL    BM_BIT(1)
#define BM_CFSR_MUNSTKERR   BM_BIT(3)
#define BM_CFSR_MSTKERR     BM_BIT(4)
#define BM_CFSR_MLSPERR     BM_BIT(5)
#define BM_CFSR_MMARVALID   BM_BIT(7)
#define BM_CFSR_IBUSERR     BM_BIT(8)
#define BM_CFSR_PRECISERR   BM_BIT(9)
#define BM_CFSR_IMPRECISERR BM_BIT(10)
#define BM_CFSR_UNSTKERR    BM_BIT(11)
#define BM_CFSR_STKERR      BM_BIT(12)
#define BM_CFSR_LSPERR      BM_BIT(13)
#define BM_CFSR_BFARVALID   BM_BIT(15)
#define BM_CFSR_UNDEFINSTR  BM_BIT(16)
#define BM_CFSR_INVSTATE    BM_BIT(17)
#define BM_CFSR_INVPC       BM_BIT(18)
#define BM_CFSR_NOCP        BM_BIT(19)
#define BM_CFSR_UNALIGNED   BM_BIT(24)
#define BM_CFSR_DIVBYZERO   BM_BIT(25)
#define BM_HFSR_VECTTBL     BM_BIT(1)
#define BM_HFSR_FORCED      BM_BIT(30)
#define BM_HFSR_DEBUGEVT    BM_BIT(31)

#define BM_SCB ((bm_scb_t *)BM_PERIPH(bm_scb_t, 0xE000ED00UL))

/* Auxiliary control register, 0xE000E008 */
typedef struct {
    volatile uint32_t ACTLR;
} bm_actlr_t;
#define BM_ACTLR_DISDEFWBUF BM_BIT(1)
#define BM_ACTLR            ((bm_actlr_t *)BM_PERIPH(bm_actlr_t, 0xE000E008UL))

/* SysTick, 0xE000E010 */
typedef struct {
    volatile uint32_t CTRL;  /* 0x00 */
    volatile uint32_t LOAD;  /* 0x04 */
    volatile uint32_t VAL;   /* 0x08 */
    volatile uint32_t CALIB; /* 0x0C */
} bm_systick_t;
#define BM_SYSTICK_CTRL_ENABLE    BM_BIT(0)
#define BM_SYSTICK_CTRL_TICKINT   BM_BIT(1)
#define BM_SYSTICK_CTRL_CLKSOURCE BM_BIT(2)
#define BM_SYSTICK_CTRL_COUNTFLAG BM_BIT(16)
#define BM_SYSTICK                ((bm_systick_t *)BM_PERIPH(bm_systick_t, 0xE000E010UL))

/* NVIC, 0xE000E100 */
typedef struct {
    volatile uint32_t ISER[8]; /* 0x000 */
    uint32_t reserved0[24];
    volatile uint32_t ICER[8]; /* 0x080 */
    uint32_t reserved1[24];
    volatile uint32_t ISPR[8]; /* 0x100 */
    uint32_t reserved2[24];
    volatile uint32_t ICPR[8]; /* 0x180 */
    uint32_t reserved3[24];
    volatile uint32_t IABR[8]; /* 0x200 */
    uint32_t reserved4[56];
    volatile uint32_t IPR[60]; /* 0x300: 240 priority bytes, accessed as words */
} bm_nvic_regs_t;
BM_REG_AT(bm_nvic_regs_t, ICER, 0x080);
BM_REG_AT(bm_nvic_regs_t, ISPR, 0x100);
BM_REG_AT(bm_nvic_regs_t, ICPR, 0x180);
BM_REG_AT(bm_nvic_regs_t, IABR, 0x200);
BM_REG_AT(bm_nvic_regs_t, IPR, 0x300);
#define BM_NVIC ((bm_nvic_regs_t *)BM_PERIPH(bm_nvic_regs_t, 0xE000E100UL))

/* MPU, 0xE000ED90 (PMSAv7) */
typedef struct {
    volatile uint32_t TYPE; /* 0x00 */
    volatile uint32_t CTRL; /* 0x04 */
    volatile uint32_t RNR;  /* 0x08 */
    volatile uint32_t RBAR; /* 0x0C */
    volatile uint32_t RASR; /* 0x10 */
} bm_mpu_regs_t;
#define BM_MPU_CTRL_ENABLE     BM_BIT(0)
#define BM_MPU_CTRL_HFNMIENA   BM_BIT(1)
#define BM_MPU_CTRL_PRIVDEFENA BM_BIT(2)
#define BM_MPU_RBAR_VALID      BM_BIT(4)
#define BM_MPU_RASR_ENABLE     BM_BIT(0)
#define BM_MPU_RASR_SIZE_Pos   1U
#define BM_MPU_RASR_SRD_Pos    8U
#define BM_MPU_RASR_B          BM_BIT(16)
#define BM_MPU_RASR_C          BM_BIT(17)
#define BM_MPU_RASR_S          BM_BIT(18)
#define BM_MPU_RASR_TEX_Pos    19U
#define BM_MPU_RASR_AP_Pos     24U
#define BM_MPU_RASR_XN         BM_BIT(28)
#define BM_MPU                 ((bm_mpu_regs_t *)BM_PERIPH(bm_mpu_regs_t, 0xE000ED90UL))

/* Debug: DHCSR and DEMCR, 0xE000EDF0 */
typedef struct {
    volatile uint32_t DHCSR; /* 0x00 */
    volatile uint32_t DCRSR; /* 0x04 */
    volatile uint32_t DCRDR; /* 0x08 */
    volatile uint32_t DEMCR; /* 0x0C */
} bm_coredebug_t;
#define BM_DHCSR_C_DEBUGEN BM_BIT(0)
#define BM_DEMCR_TRCENA    BM_BIT(24)
#define BM_COREDEBUG       ((bm_coredebug_t *)BM_PERIPH(bm_coredebug_t, 0xE000EDF0UL))

/* DWT, 0xE0001000 */
typedef struct {
    volatile uint32_t CTRL;   /* 0x00 */
    volatile uint32_t CYCCNT; /* 0x04 */
} bm_dwt_regs_t;
#define BM_DWT_CTRL_CYCCNTENA BM_BIT(0)
#define BM_DWT                ((bm_dwt_regs_t *)BM_PERIPH(bm_dwt_regs_t, 0xE0001000UL))

/* FPU context control, 0xE000EF34 */
typedef struct {
    volatile uint32_t FPCCR; /* 0x00 */
    volatile uint32_t FPCAR; /* 0x04 */
} bm_fpu_regs_t;
#define BM_FPCCR_LSPACT BM_BIT(0)
#define BM_FPCCR_LSPEN  BM_BIT(30)
#define BM_FPCCR_ASPEN  BM_BIT(31)
#define BM_FPU          ((bm_fpu_regs_t *)BM_PERIPH(bm_fpu_regs_t, 0xE000EF34UL))

/* ITM, 0xE0000000 (stimulus ports, TER, TCR, LAR) */
typedef struct {
    volatile uint32_t PORT[32]; /* 0x000 */
    uint32_t reserved0[864];
    volatile uint32_t TER; /* 0xE00 */
    uint32_t reserved1[15];
    volatile uint32_t TPR; /* 0xE40 */
    uint32_t reserved2[15];
    volatile uint32_t TCR; /* 0xE80 */
} bm_itm_regs_t;
BM_REG_AT(bm_itm_regs_t, TER, 0xE00);
BM_REG_AT(bm_itm_regs_t, TCR, 0xE80);
#define BM_ITM_TCR_ITMENA BM_BIT(0)
#define BM_ITM            ((bm_itm_regs_t *)BM_PERIPH(bm_itm_regs_t, 0xE0000000UL))

/* Exception numbers used with ICSR.VECTACTIVE */
#define BM_EXC_NMI        2U
#define BM_EXC_HARDFAULT  3U
#define BM_EXC_MEMMANAGE  4U
#define BM_EXC_BUSFAULT   5U
#define BM_EXC_USAGEFAULT 6U
#define BM_EXC_IRQ0       16U

#endif /* BM_CORE_REGS_H */
