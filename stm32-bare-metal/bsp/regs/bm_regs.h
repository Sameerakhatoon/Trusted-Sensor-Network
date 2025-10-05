/* SPDX-License-Identifier: Apache-2.0 */
/*
 * STM32F407 peripheral registers, hand-written from RM0090 (ADR-003).
 *
 * Each struct mirrors one peripheral's register map in the RM0090 chapter
 * named in its comment. Every register offset is checked at compile time with
 * BM_REG_AT(), and tools/svdcheck.py cross-checks offsets and reset values
 * against ST's SVD file (test data only, BLD-SVD-01). Reset values used by that
 * check are written as "reset 0x..." comments on the register lines.
 *
 * Only the peripherals and bits this repo uses are named. Bit positions are
 * given as BM_<PERIPH>_<REG>_<BIT> constants (position or mask, suffix _Pos
 * for positions, no suffix for masks).
 */
#ifndef BM_REGS_H
#define BM_REGS_H

#include <stddef.h>
#include <stdint.h>

#include "bm_reg.h"

#define BM_REG_AT(type, field, offset) _Static_assert(offsetof(type, field) == (offset), #type "." #field " offset")

/* ------------------------------------------------------------------------ */
/* Memory map (RM0090 memory map section, Table 1)                           */
/* ------------------------------------------------------------------------ */
#define BM_FLASH_BASE_ADDR   0x08000000UL
#define BM_FLASH_SIZE        0x00100000UL
#define BM_CCM_BASE_ADDR     0x10000000UL
#define BM_CCM_SIZE          0x00010000UL
#define BM_SRAM1_BASE_ADDR   0x20000000UL
#define BM_SRAM1_SIZE        0x0001C000UL
#define BM_SRAM2_BASE_ADDR   0x2001C000UL
#define BM_SRAM2_SIZE        0x00004000UL
#define BM_BKPSRAM_BASE_ADDR 0x40024000UL
#define BM_BKPSRAM_SIZE      0x00001000UL
#define BM_SYSMEM_BASE_ADDR  0x1FFF0000UL
#define BM_OTP_BASE_ADDR     0x1FFF7800UL

#define BM_TIM2_BASE       0x40000000UL
#define BM_TIM3_BASE       0x40000400UL
#define BM_TIM4_BASE       0x40000800UL
#define BM_TIM5_BASE       0x40000C00UL
#define BM_TIM14_BASE      0x40002000UL
#define BM_RTC_BASE        0x40002800UL
#define BM_WWDG_BASE       0x40002C00UL
#define BM_IWDG_BASE       0x40003000UL
#define BM_USART2_BASE     0x40004400UL
#define BM_I2C1_BASE       0x40005400UL
#define BM_CAN1_BASE       0x40006400UL
#define BM_PWR_BASE        0x40007000UL
#define BM_TIM8_BASE       0x40010400UL
#define BM_ADC1_BASE       0x40012000UL
#define BM_ADC_COMMON_BASE 0x40012300UL
#define BM_SPI1_BASE       0x40013000UL
#define BM_SYSCFG_BASE     0x40013800UL
#define BM_EXTI_BASE       0x40013C00UL
#define BM_GPIOA_BASE      0x40020000UL
#define BM_GPIO_STRIDE     0x400UL
#define BM_CRC_BASE        0x40023000UL
#define BM_RCC_BASE        0x40023800UL
#define BM_FLASHIF_BASE    0x40023C00UL
#define BM_DMA1_BASE       0x40026000UL
#define BM_DMA2_BASE       0x40026400UL
#define BM_DBGMCU_BASE     0xE0042000UL

/* ------------------------------------------------------------------------ */
/* RCC: reset and clock control (RM0090 RCC chapter, register map)          */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t CR;         /* 0x00 reset 0x00000083 */
    volatile uint32_t PLLCFGR;    /* 0x04 reset 0x24003010 */
    volatile uint32_t CFGR;       /* 0x08 reset 0x00000000 */
    volatile uint32_t CIR;        /* 0x0C reset 0x00000000 */
    volatile uint32_t AHB1RSTR;   /* 0x10 */
    volatile uint32_t AHB2RSTR;   /* 0x14 */
    volatile uint32_t AHB3RSTR;   /* 0x18 */
    uint32_t reserved0;           /* 0x1C */
    volatile uint32_t APB1RSTR;   /* 0x20 */
    volatile uint32_t APB2RSTR;   /* 0x24 */
    uint32_t reserved1[2];        /* 0x28 */
    volatile uint32_t AHB1ENR;    /* 0x30 reset 0x00100000 */
    volatile uint32_t AHB2ENR;    /* 0x34 */
    volatile uint32_t AHB3ENR;    /* 0x38 */
    uint32_t reserved2;           /* 0x3C */
    volatile uint32_t APB1ENR;    /* 0x40 */
    volatile uint32_t APB2ENR;    /* 0x44 */
    uint32_t reserved3[2];        /* 0x48 */
    volatile uint32_t AHB1LPENR;  /* 0x50 */
    volatile uint32_t AHB2LPENR;  /* 0x54 */
    volatile uint32_t AHB3LPENR;  /* 0x58 */
    uint32_t reserved4;           /* 0x5C */
    volatile uint32_t APB1LPENR;  /* 0x60 */
    volatile uint32_t APB2LPENR;  /* 0x64 */
    uint32_t reserved5[2];        /* 0x68 */
    volatile uint32_t BDCR;       /* 0x70 */
    volatile uint32_t CSR;        /* 0x74 reset 0x0E000000 */
    uint32_t reserved6[2];        /* 0x78 */
    volatile uint32_t SSCGR;      /* 0x80 */
    volatile uint32_t PLLI2SCFGR; /* 0x84 */
} bm_rcc_t;
BM_REG_AT(bm_rcc_t, PLLCFGR, 0x04);
BM_REG_AT(bm_rcc_t, AHB1RSTR, 0x10);
BM_REG_AT(bm_rcc_t, APB1RSTR, 0x20);
BM_REG_AT(bm_rcc_t, AHB1ENR, 0x30);
BM_REG_AT(bm_rcc_t, APB1ENR, 0x40);
BM_REG_AT(bm_rcc_t, APB2ENR, 0x44);
BM_REG_AT(bm_rcc_t, BDCR, 0x70);
BM_REG_AT(bm_rcc_t, CSR, 0x74);
BM_REG_AT(bm_rcc_t, PLLI2SCFGR, 0x84);

#define BM_RCC_CR_HSION  BM_BIT(0)
#define BM_RCC_CR_HSIRDY BM_BIT(1)
#define BM_RCC_CR_HSEON  BM_BIT(16)
#define BM_RCC_CR_HSERDY BM_BIT(17)
#define BM_RCC_CR_HSEBYP BM_BIT(18)
#define BM_RCC_CR_CSSON  BM_BIT(19)
#define BM_RCC_CR_PLLON  BM_BIT(24)
#define BM_RCC_CR_PLLRDY BM_BIT(25)

#define BM_RCC_PLLCFGR_PLLM_Pos   0U
#define BM_RCC_PLLCFGR_PLLN_Pos   6U
#define BM_RCC_PLLCFGR_PLLP_Pos   16U
#define BM_RCC_PLLCFGR_PLLSRC_HSE BM_BIT(22)
#define BM_RCC_PLLCFGR_PLLQ_Pos   24U

#define BM_RCC_CFGR_SW_Pos      0U
#define BM_RCC_CFGR_SW_Msk      (3UL << 0)
#define BM_RCC_CFGR_SWS_Pos     2U
#define BM_RCC_CFGR_SWS_Msk     (3UL << 2)
#define BM_RCC_CFGR_SW_HSI      0U
#define BM_RCC_CFGR_SW_HSE      1U
#define BM_RCC_CFGR_SW_PLL      2U
#define BM_RCC_CFGR_HPRE_Pos    4U
#define BM_RCC_CFGR_HPRE_Msk    (0xFUL << 4)
#define BM_RCC_CFGR_PPRE1_Pos   10U
#define BM_RCC_CFGR_PPRE1_Msk   (7UL << 10)
#define BM_RCC_CFGR_PPRE2_Pos   13U
#define BM_RCC_CFGR_PPRE2_Msk   (7UL << 13)
#define BM_RCC_CFGR_MCO1_Pos    21U
#define BM_RCC_CFGR_MCO1_Msk    (3UL << 21)
#define BM_RCC_CFGR_MCO1PRE_Pos 24U
#define BM_RCC_CFGR_MCO1PRE_Msk (7UL << 24)

#define BM_RCC_CIR_CSSF BM_BIT(7)
#define BM_RCC_CIR_CSSC BM_BIT(23)

#define BM_RCC_AHB1ENR_GPIOAEN_Pos  0U
#define BM_RCC_AHB1ENR_CRCEN        BM_BIT(12)
#define BM_RCC_AHB1ENR_BKPSRAMEN    BM_BIT(18)
#define BM_RCC_AHB1ENR_CCMDATARAMEN BM_BIT(20)
#define BM_RCC_AHB1ENR_DMA1EN       BM_BIT(21)
#define BM_RCC_AHB1ENR_DMA2EN       BM_BIT(22)

#define BM_RCC_APB1ENR_TIM2EN   BM_BIT(0)
#define BM_RCC_APB1ENR_TIM3EN   BM_BIT(1)
#define BM_RCC_APB1ENR_TIM4EN   BM_BIT(2)
#define BM_RCC_APB1ENR_TIM5EN   BM_BIT(3)
#define BM_RCC_APB1ENR_TIM14EN  BM_BIT(8)
#define BM_RCC_APB1ENR_WWDGEN   BM_BIT(11)
#define BM_RCC_APB1ENR_USART2EN BM_BIT(17)
#define BM_RCC_APB1ENR_I2C1EN   BM_BIT(21)
#define BM_RCC_APB1ENR_CAN1EN   BM_BIT(25)
#define BM_RCC_APB1ENR_PWREN    BM_BIT(28)

#define BM_RCC_APB1RSTR_I2C1RST BM_BIT(21)
#define BM_RCC_APB1RSTR_CAN1RST BM_BIT(25)

#define BM_RCC_APB2ENR_TIM8EN   BM_BIT(1)
#define BM_RCC_APB2ENR_ADC1EN   BM_BIT(8)
#define BM_RCC_APB2ENR_SPI1EN   BM_BIT(12)
#define BM_RCC_APB2ENR_SYSCFGEN BM_BIT(14)

#define BM_RCC_BDCR_LSEON      BM_BIT(0)
#define BM_RCC_BDCR_LSERDY     BM_BIT(1)
#define BM_RCC_BDCR_RTCSEL_Pos 8U
#define BM_RCC_BDCR_RTCSEL_Msk (3UL << 8)
#define BM_RCC_BDCR_RTCSEL_LSE 1U
#define BM_RCC_BDCR_RTCSEL_LSI 2U
#define BM_RCC_BDCR_RTCEN      BM_BIT(15)
#define BM_RCC_BDCR_BDRST      BM_BIT(16)

#define BM_RCC_CSR_LSION    BM_BIT(0)
#define BM_RCC_CSR_LSIRDY   BM_BIT(1)
#define BM_RCC_CSR_RMVF     BM_BIT(24)
#define BM_RCC_CSR_BORRSTF  BM_BIT(25)
#define BM_RCC_CSR_PINRSTF  BM_BIT(26)
#define BM_RCC_CSR_PORRSTF  BM_BIT(27)
#define BM_RCC_CSR_SFTRSTF  BM_BIT(28)
#define BM_RCC_CSR_IWDGRSTF BM_BIT(29)
#define BM_RCC_CSR_WWDGRSTF BM_BIT(30)
#define BM_RCC_CSR_LPWRRSTF BM_BIT(31)

#define BM_RCC ((bm_rcc_t *)BM_PERIPH(bm_rcc_t, BM_RCC_BASE))

/* ------------------------------------------------------------------------ */
/* FLASH interface (RM0090 embedded flash memory interface chapter)         */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t ACR;     /* 0x00 reset 0x00000000 */
    volatile uint32_t KEYR;    /* 0x04 */
    volatile uint32_t OPTKEYR; /* 0x08 */
    volatile uint32_t SR;      /* 0x0C reset 0x00000000 */
    volatile uint32_t CR;      /* 0x10 reset 0x80000000 */
    volatile uint32_t OPTCR;   /* 0x14 reset 0x0FFFAAED */
} bm_flashif_t;
BM_REG_AT(bm_flashif_t, SR, 0x0C);
BM_REG_AT(bm_flashif_t, OPTCR, 0x14);

#define BM_FLASH_ACR_LATENCY_Msk 7UL
#define BM_FLASH_ACR_PRFTEN      BM_BIT(8)
#define BM_FLASH_ACR_ICEN        BM_BIT(9)
#define BM_FLASH_ACR_DCEN        BM_BIT(10)
#define BM_FLASH_ACR_ICRST       BM_BIT(11)
#define BM_FLASH_ACR_DCRST       BM_BIT(12)

#define BM_FLASH_SR_EOP    BM_BIT(0)
#define BM_FLASH_SR_OPERR  BM_BIT(1)
#define BM_FLASH_SR_WRPERR BM_BIT(4)
#define BM_FLASH_SR_PGAERR BM_BIT(5)
#define BM_FLASH_SR_PGPERR BM_BIT(6)
#define BM_FLASH_SR_PGSERR BM_BIT(7)
#define BM_FLASH_SR_BSY    BM_BIT(16)
#define BM_FLASH_SR_ERRORS                                                                                             \
    (BM_FLASH_SR_OPERR | BM_FLASH_SR_WRPERR | BM_FLASH_SR_PGAERR | BM_FLASH_SR_PGPERR | BM_FLASH_SR_PGSERR)

#define BM_FLASH_CR_PG        BM_BIT(0)
#define BM_FLASH_CR_SER       BM_BIT(1)
#define BM_FLASH_CR_MER       BM_BIT(2)
#define BM_FLASH_CR_SNB_Pos   3U
#define BM_FLASH_CR_SNB_Msk   (0xFUL << 3)
#define BM_FLASH_CR_PSIZE_Pos 8U
#define BM_FLASH_CR_PSIZE_Msk (3UL << 8)
#define BM_FLASH_CR_STRT      BM_BIT(16)
#define BM_FLASH_CR_LOCK      BM_BIT(31)

#define BM_FLASH_KEY1 0x45670123UL
#define BM_FLASH_KEY2 0xCDEF89ABUL

#define BM_FLASH_OPTCR_BOR_LEV_Pos 2U

#define BM_FLASHIF ((bm_flashif_t *)BM_PERIPH(bm_flashif_t, BM_FLASHIF_BASE))

/* ------------------------------------------------------------------------ */
/* PWR: power controller (RM0090 PWR chapter)                               */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t CR;  /* 0x00 reset 0x00004000 */
    volatile uint32_t CSR; /* 0x04 reset 0x00000000 */
} bm_pwr_t;
BM_REG_AT(bm_pwr_t, CSR, 0x04);

#define BM_PWR_CR_LPDS    BM_BIT(0)
#define BM_PWR_CR_PDDS    BM_BIT(1)
#define BM_PWR_CR_CWUF    BM_BIT(2)
#define BM_PWR_CR_CSBF    BM_BIT(3)
#define BM_PWR_CR_PVDE    BM_BIT(4)
#define BM_PWR_CR_PLS_Pos 5U
#define BM_PWR_CR_PLS_Msk (7UL << 5)
#define BM_PWR_CR_DBP     BM_BIT(8)
#define BM_PWR_CR_FPDS    BM_BIT(9)
#define BM_PWR_CR_VOS     BM_BIT(14)

#define BM_PWR_CSR_WUF    BM_BIT(0)
#define BM_PWR_CSR_SBF    BM_BIT(1)
#define BM_PWR_CSR_PVDO   BM_BIT(2)
#define BM_PWR_CSR_BRR    BM_BIT(3)
#define BM_PWR_CSR_EWUP   BM_BIT(8)
#define BM_PWR_CSR_BRE    BM_BIT(9)
#define BM_PWR_CSR_VOSRDY BM_BIT(14)

#define BM_PWR ((bm_pwr_t *)BM_PERIPH(bm_pwr_t, BM_PWR_BASE))

/* ------------------------------------------------------------------------ */
/* GPIO (RM0090 GPIO chapter)                                               */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t MODER;   /* 0x00 port A reset 0xA8000000 */
    volatile uint32_t OTYPER;  /* 0x04 */
    volatile uint32_t OSPEEDR; /* 0x08 */
    volatile uint32_t PUPDR;   /* 0x0C */
    volatile uint32_t IDR;     /* 0x10 */
    volatile uint32_t ODR;     /* 0x14 */
    volatile uint32_t BSRR;    /* 0x18 */
    volatile uint32_t LCKR;    /* 0x1C */
    volatile uint32_t AFR[2];  /* 0x20 AFRL, 0x24 AFRH */
} bm_gpio_regs_t;
BM_REG_AT(bm_gpio_regs_t, IDR, 0x10);
BM_REG_AT(bm_gpio_regs_t, BSRR, 0x18);
BM_REG_AT(bm_gpio_regs_t, LCKR, 0x1C);
BM_REG_AT(bm_gpio_regs_t, AFR, 0x20);

#define BM_GPIO_LCKR_LCKK BM_BIT(16)
#define BM_GPIO_REGS(port)                                                                                             \
    ((bm_gpio_regs_t *)BM_PERIPH(bm_gpio_regs_t, BM_GPIOA_BASE + ((uint32_t)(port) * BM_GPIO_STRIDE)))

/* ------------------------------------------------------------------------ */
/* SYSCFG and EXTI (RM0090 SYSCFG and EXTI chapters)                        */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t MEMRMP;    /* 0x00 */
    volatile uint32_t PMC;       /* 0x04 */
    volatile uint32_t EXTICR[4]; /* 0x08 to 0x14 */
    uint32_t reserved[2];        /* 0x18 */
    volatile uint32_t CMPCR;     /* 0x20 */
} bm_syscfg_t;
BM_REG_AT(bm_syscfg_t, EXTICR, 0x08);
BM_REG_AT(bm_syscfg_t, CMPCR, 0x20);
#define BM_SYSCFG ((bm_syscfg_t *)BM_PERIPH(bm_syscfg_t, BM_SYSCFG_BASE))

typedef struct {
    volatile uint32_t IMR;   /* 0x00 */
    volatile uint32_t EMR;   /* 0x04 */
    volatile uint32_t RTSR;  /* 0x08 */
    volatile uint32_t FTSR;  /* 0x0C */
    volatile uint32_t SWIER; /* 0x10 */
    volatile uint32_t PR;    /* 0x14 */
} bm_exti_regs_t;
BM_REG_AT(bm_exti_regs_t, PR, 0x14);
#define BM_EXTI ((bm_exti_regs_t *)BM_PERIPH(bm_exti_regs_t, BM_EXTI_BASE))

/* ------------------------------------------------------------------------ */
/* DMA (RM0090 DMA controller chapter)                                      */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t CR;   /* 0x10 + 0x18 x stream */
    volatile uint32_t NDTR; /* +0x04 */
    volatile uint32_t PAR;  /* +0x08 */
    volatile uint32_t M0AR; /* +0x0C */
    volatile uint32_t M1AR; /* +0x10 */
    volatile uint32_t FCR;  /* +0x14 reset 0x00000021 */
} bm_dma_stream_regs_t;

typedef struct {
    volatile uint32_t LISR;         /* 0x00 */
    volatile uint32_t HISR;         /* 0x04 */
    volatile uint32_t LIFCR;        /* 0x08 */
    volatile uint32_t HIFCR;        /* 0x0C */
    bm_dma_stream_regs_t STREAM[8]; /* 0x10 */
} bm_dma_regs_t;
BM_REG_AT(bm_dma_regs_t, HIFCR, 0x0C);
BM_REG_AT(bm_dma_regs_t, STREAM, 0x10);
_Static_assert(sizeof(bm_dma_stream_regs_t) == 0x18, "DMA stream block is 0x18 bytes");
_Static_assert(sizeof(bm_dma_regs_t) == 0xD0, "DMA register block ends at 0xD0");

#define BM_DMA_SCR_EN        BM_BIT(0)
#define BM_DMA_SCR_DMEIE     BM_BIT(1)
#define BM_DMA_SCR_TEIE      BM_BIT(2)
#define BM_DMA_SCR_HTIE      BM_BIT(3)
#define BM_DMA_SCR_TCIE      BM_BIT(4)
#define BM_DMA_SCR_DIR_Pos   6U
#define BM_DMA_SCR_CIRC      BM_BIT(8)
#define BM_DMA_SCR_PINC      BM_BIT(9)
#define BM_DMA_SCR_MINC      BM_BIT(10)
#define BM_DMA_SCR_PSIZE_Pos 11U
#define BM_DMA_SCR_MSIZE_Pos 13U
#define BM_DMA_SCR_PL_Pos    16U
#define BM_DMA_SCR_CHSEL_Pos 25U
#define BM_DMA_SFCR_FEIE     BM_BIT(7)
#define BM_DMA_SFCR_DMDIS    BM_BIT(2)

/* Per-stream flag bits, before shifting by bm_dma flag offset. */
#define BM_DMA_FLAG_FEIF  BM_BIT(0)
#define BM_DMA_FLAG_DMEIF BM_BIT(2)
#define BM_DMA_FLAG_TEIF  BM_BIT(3)
#define BM_DMA_FLAG_HTIF  BM_BIT(4)
#define BM_DMA_FLAG_TCIF  BM_BIT(5)
#define BM_DMA_FLAG_ALL   0x3DUL

#define BM_DMA_REGS(ctrl) ((bm_dma_regs_t *)BM_PERIPH(bm_dma_regs_t, ((ctrl) == 1U) ? BM_DMA1_BASE : BM_DMA2_BASE))

/* ------------------------------------------------------------------------ */
/* USART (RM0090 USART chapter)                                             */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t SR;   /* 0x00 reset 0x00C00000 */
    volatile uint32_t DR;   /* 0x04 */
    volatile uint32_t BRR;  /* 0x08 */
    volatile uint32_t CR1;  /* 0x0C */
    volatile uint32_t CR2;  /* 0x10 */
    volatile uint32_t CR3;  /* 0x14 */
    volatile uint32_t GTPR; /* 0x18 */
} bm_usart_regs_t;
BM_REG_AT(bm_usart_regs_t, CR1, 0x0C);
BM_REG_AT(bm_usart_regs_t, GTPR, 0x18);

#define BM_USART_SR_PE      BM_BIT(0)
#define BM_USART_SR_FE      BM_BIT(1)
#define BM_USART_SR_NF      BM_BIT(2)
#define BM_USART_SR_ORE     BM_BIT(3)
#define BM_USART_SR_IDLE    BM_BIT(4)
#define BM_USART_SR_RXNE    BM_BIT(5)
#define BM_USART_SR_TC      BM_BIT(6)
#define BM_USART_SR_TXE     BM_BIT(7)
#define BM_USART_CR1_RE     BM_BIT(2)
#define BM_USART_CR1_TE     BM_BIT(3)
#define BM_USART_CR1_IDLEIE BM_BIT(4)
#define BM_USART_CR1_RXNEIE BM_BIT(5)
#define BM_USART_CR1_TCIE   BM_BIT(6)
#define BM_USART_CR1_UE     BM_BIT(13)
#define BM_USART_CR3_EIE    BM_BIT(0)
#define BM_USART_CR3_DMAR   BM_BIT(6)
#define BM_USART_CR3_DMAT   BM_BIT(7)

#define BM_USART2 ((bm_usart_regs_t *)BM_PERIPH(bm_usart_regs_t, BM_USART2_BASE))

/* ------------------------------------------------------------------------ */
/* SPI (RM0090 SPI chapter)                                                 */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t CR1;     /* 0x00 */
    volatile uint32_t CR2;     /* 0x04 */
    volatile uint32_t SR;      /* 0x08 reset 0x00000002 */
    volatile uint32_t DR;      /* 0x0C */
    volatile uint32_t CRCPR;   /* 0x10 reset 0x00000007 */
    volatile uint32_t RXCRCR;  /* 0x14 */
    volatile uint32_t TXCRCR;  /* 0x18 */
    volatile uint32_t I2SCFGR; /* 0x1C */
    volatile uint32_t I2SPR;   /* 0x20 */
} bm_spi_regs_t;
BM_REG_AT(bm_spi_regs_t, DR, 0x0C);
BM_REG_AT(bm_spi_regs_t, I2SPR, 0x20);

#define BM_SPI_CR1_CPHA    BM_BIT(0)
#define BM_SPI_CR1_CPOL    BM_BIT(1)
#define BM_SPI_CR1_MSTR    BM_BIT(2)
#define BM_SPI_CR1_BR_Pos  3U
#define BM_SPI_CR1_SPE     BM_BIT(6)
#define BM_SPI_CR1_SSI     BM_BIT(8)
#define BM_SPI_CR1_SSM     BM_BIT(9)
#define BM_SPI_CR2_RXDMAEN BM_BIT(0)
#define BM_SPI_CR2_TXDMAEN BM_BIT(1)
#define BM_SPI_SR_RXNE     BM_BIT(0)
#define BM_SPI_SR_TXE      BM_BIT(1)
#define BM_SPI_SR_MODF     BM_BIT(5)
#define BM_SPI_SR_OVR      BM_BIT(6)
#define BM_SPI_SR_BSY      BM_BIT(7)

#define BM_SPI1 ((bm_spi_regs_t *)BM_PERIPH(bm_spi_regs_t, BM_SPI1_BASE))

/* ------------------------------------------------------------------------ */
/* I2C (RM0090 I2C chapter)                                                 */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t CR1;   /* 0x00 */
    volatile uint32_t CR2;   /* 0x04 */
    volatile uint32_t OAR1;  /* 0x08 */
    volatile uint32_t OAR2;  /* 0x0C */
    volatile uint32_t DR;    /* 0x10 */
    volatile uint32_t SR1;   /* 0x14 */
    volatile uint32_t SR2;   /* 0x18 */
    volatile uint32_t CCR;   /* 0x1C */
    volatile uint32_t TRISE; /* 0x20 reset 0x00000002 */
    volatile uint32_t FLTR;  /* 0x24 */
} bm_i2c_regs_t;
BM_REG_AT(bm_i2c_regs_t, SR1, 0x14);
BM_REG_AT(bm_i2c_regs_t, FLTR, 0x24);

#define BM_I2C_CR1_PE       BM_BIT(0)
#define BM_I2C_CR1_START    BM_BIT(8)
#define BM_I2C_CR1_STOP     BM_BIT(9)
#define BM_I2C_CR1_ACK      BM_BIT(10)
#define BM_I2C_CR1_POS      BM_BIT(11)
#define BM_I2C_CR1_SWRST    BM_BIT(15)
#define BM_I2C_CR2_FREQ_Msk 0x3FUL
#define BM_I2C_CR2_ITERREN  BM_BIT(8)
#define BM_I2C_CR2_ITEVTEN  BM_BIT(9)
#define BM_I2C_CR2_ITBUFEN  BM_BIT(10)
#define BM_I2C_SR1_SB       BM_BIT(0)
#define BM_I2C_SR1_ADDR     BM_BIT(1)
#define BM_I2C_SR1_BTF      BM_BIT(2)
#define BM_I2C_SR1_STOPF    BM_BIT(4)
#define BM_I2C_SR1_RXNE     BM_BIT(6)
#define BM_I2C_SR1_TXE      BM_BIT(7)
#define BM_I2C_SR1_BERR     BM_BIT(8)
#define BM_I2C_SR1_ARLO     BM_BIT(9)
#define BM_I2C_SR1_AF       BM_BIT(10)
#define BM_I2C_SR1_OVR      BM_BIT(11)
#define BM_I2C_SR1_TIMEOUT  BM_BIT(14)
#define BM_I2C_SR2_MSL      BM_BIT(0)
#define BM_I2C_SR2_BUSY     BM_BIT(1)
#define BM_I2C_CCR_DUTY     BM_BIT(14)
#define BM_I2C_CCR_FS       BM_BIT(15)

#define BM_I2C1 ((bm_i2c_regs_t *)BM_PERIPH(bm_i2c_regs_t, BM_I2C1_BASE))

/* ------------------------------------------------------------------------ */
/* bxCAN (RM0090 bxCAN chapter)                                             */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t TIR;
    volatile uint32_t TDTR;
    volatile uint32_t TDLR;
    volatile uint32_t TDHR;
} bm_can_txmb_t;

typedef struct {
    volatile uint32_t RIR;
    volatile uint32_t RDTR;
    volatile uint32_t RDLR;
    volatile uint32_t RDHR;
} bm_can_rxfifo_t;

typedef struct {
    volatile uint32_t FR1;
    volatile uint32_t FR2;
} bm_can_filter_regs_t;

typedef struct {
    volatile uint32_t MCR;           /* 0x000 reset 0x00010002 */
    volatile uint32_t MSR;           /* 0x004 reset 0x00000C02 */
    volatile uint32_t TSR;           /* 0x008 reset 0x1C000000 */
    volatile uint32_t RF0R;          /* 0x00C */
    volatile uint32_t RF1R;          /* 0x010 */
    volatile uint32_t IER;           /* 0x014 */
    volatile uint32_t ESR;           /* 0x018 */
    volatile uint32_t BTR;           /* 0x01C reset 0x01230000 */
    uint32_t reserved0[88];          /* 0x020 */
    bm_can_txmb_t TX[3];             /* 0x180 */
    bm_can_rxfifo_t RX[2];           /* 0x1B0 */
    uint32_t reserved1[12];          /* 0x1D0 */
    volatile uint32_t FMR;           /* 0x200 reset 0x2A1C0E01 */
    volatile uint32_t FM1R;          /* 0x204 */
    uint32_t reserved2;              /* 0x208 */
    volatile uint32_t FS1R;          /* 0x20C */
    uint32_t reserved3;              /* 0x210 */
    volatile uint32_t FFA1R;         /* 0x214 */
    uint32_t reserved4;              /* 0x218 */
    volatile uint32_t FA1R;          /* 0x21C */
    uint32_t reserved5[8];           /* 0x220 */
    bm_can_filter_regs_t FILTER[28]; /* 0x240 */
} bm_can_regs_t;
BM_REG_AT(bm_can_regs_t, BTR, 0x01C);
BM_REG_AT(bm_can_regs_t, TX, 0x180);
BM_REG_AT(bm_can_regs_t, RX, 0x1B0);
BM_REG_AT(bm_can_regs_t, FMR, 0x200);
BM_REG_AT(bm_can_regs_t, FS1R, 0x20C);
BM_REG_AT(bm_can_regs_t, FFA1R, 0x214);
BM_REG_AT(bm_can_regs_t, FA1R, 0x21C);
BM_REG_AT(bm_can_regs_t, FILTER, 0x240);

#define BM_CAN_MCR_INRQ       BM_BIT(0)
#define BM_CAN_MCR_SLEEP      BM_BIT(1)
#define BM_CAN_MCR_TXFP       BM_BIT(2)
#define BM_CAN_MCR_RFLM       BM_BIT(3)
#define BM_CAN_MCR_NART       BM_BIT(4)
#define BM_CAN_MCR_AWUM       BM_BIT(5)
#define BM_CAN_MCR_ABOM       BM_BIT(6)
#define BM_CAN_MCR_TTCM       BM_BIT(7)
#define BM_CAN_MCR_RESET      BM_BIT(15)
#define BM_CAN_MSR_INAK       BM_BIT(0)
#define BM_CAN_MSR_SLAK       BM_BIT(1)
#define BM_CAN_TSR_RQCP0      BM_BIT(0)
#define BM_CAN_TSR_TXOK0      BM_BIT(1)
#define BM_CAN_TSR_ALST0      BM_BIT(2)
#define BM_CAN_TSR_TERR0      BM_BIT(3)
#define BM_CAN_TSR_TME0       BM_BIT(26)
#define BM_CAN_RFR_FMP_Msk    3UL
#define BM_CAN_RFR_FULL       BM_BIT(3)
#define BM_CAN_RFR_FOVR       BM_BIT(4)
#define BM_CAN_RFR_RFOM       BM_BIT(5)
#define BM_CAN_IER_TMEIE      BM_BIT(0)
#define BM_CAN_IER_FMPIE0     BM_BIT(1)
#define BM_CAN_IER_FFIE0      BM_BIT(2)
#define BM_CAN_IER_FOVIE0     BM_BIT(3)
#define BM_CAN_IER_FMPIE1     BM_BIT(4)
#define BM_CAN_IER_FFIE1      BM_BIT(5)
#define BM_CAN_IER_FOVIE1     BM_BIT(6)
#define BM_CAN_IER_EWGIE      BM_BIT(8)
#define BM_CAN_IER_EPVIE      BM_BIT(9)
#define BM_CAN_IER_BOFIE      BM_BIT(10)
#define BM_CAN_IER_LECIE      BM_BIT(11)
#define BM_CAN_IER_ERRIE      BM_BIT(15)
#define BM_CAN_ESR_EWGF       BM_BIT(0)
#define BM_CAN_ESR_EPVF       BM_BIT(1)
#define BM_CAN_ESR_BOFF       BM_BIT(2)
#define BM_CAN_ESR_LEC_Pos    4U
#define BM_CAN_ESR_TEC_Pos    16U
#define BM_CAN_ESR_REC_Pos    24U
#define BM_CAN_BTR_LBKM       BM_BIT(30)
#define BM_CAN_BTR_SILM       BM_BIT(31)
#define BM_CAN_TIR_TXRQ       BM_BIT(0)
#define BM_CAN_TIR_RTR        BM_BIT(1)
#define BM_CAN_TIR_IDE        BM_BIT(2)
#define BM_CAN_FMR_FINIT      BM_BIT(0)
#define BM_CAN_FMR_CAN2SB_Pos 8U
#define BM_CAN_FMR_CAN2SB_Msk (0x3FUL << 8)

#define BM_CAN1 ((bm_can_regs_t *)BM_PERIPH(bm_can_regs_t, BM_CAN1_BASE))

/* ------------------------------------------------------------------------ */
/* General-purpose and advanced timers (RM0090 TIM2 to TIM5, TIM1/TIM8)     */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t CR1;    /* 0x00 */
    volatile uint32_t CR2;    /* 0x04 */
    volatile uint32_t SMCR;   /* 0x08 */
    volatile uint32_t DIER;   /* 0x0C */
    volatile uint32_t SR;     /* 0x10 */
    volatile uint32_t EGR;    /* 0x14 */
    volatile uint32_t CCMR1;  /* 0x18 */
    volatile uint32_t CCMR2;  /* 0x1C */
    volatile uint32_t CCER;   /* 0x20 */
    volatile uint32_t CNT;    /* 0x24 */
    volatile uint32_t PSC;    /* 0x28 */
    volatile uint32_t ARR;    /* 0x2C */
    volatile uint32_t RCR;    /* 0x30 */
    volatile uint32_t CCR[4]; /* 0x34 to 0x40 */
    volatile uint32_t BDTR;   /* 0x44 */
    volatile uint32_t DCR;    /* 0x48 */
    volatile uint32_t DMAR;   /* 0x4C */
    volatile uint32_t OR;     /* 0x50, TIM2 and TIM5 only */
} bm_tim_regs_t;
BM_REG_AT(bm_tim_regs_t, CNT, 0x24);
BM_REG_AT(bm_tim_regs_t, CCR, 0x34);
BM_REG_AT(bm_tim_regs_t, BDTR, 0x44);
BM_REG_AT(bm_tim_regs_t, OR, 0x50);

#define BM_TIM_CR1_CEN         BM_BIT(0)
#define BM_TIM_CR1_URS         BM_BIT(2)
#define BM_TIM_CR1_ARPE        BM_BIT(7)
#define BM_TIM_CR2_MMS_Pos     4U
#define BM_TIM_SMCR_SMS_Pos    0U
#define BM_TIM_SMCR_TS_Pos     4U
#define BM_TIM_DIER_UIE        BM_BIT(0)
#define BM_TIM_DIER_CC1IE      BM_BIT(1)
#define BM_TIM_DIER_CC4IE      BM_BIT(4)
#define BM_TIM_SR_UIF          BM_BIT(0)
#define BM_TIM_SR_CC1IF        BM_BIT(1)
#define BM_TIM_SR_CC2IF        BM_BIT(2)
#define BM_TIM_SR_CC4IF        BM_BIT(4)
#define BM_TIM_SR_CC1OF        BM_BIT(9)
#define BM_TIM_SR_CC2OF        BM_BIT(10)
#define BM_TIM_SR_CC4OF        BM_BIT(12)
#define BM_TIM_EGR_UG          BM_BIT(0)
#define BM_TIM_BDTR_MOE        BM_BIT(15)
#define BM_TIM5_OR_TI4_RMP_Pos 6U
#define BM_TIM5_OR_TI4_RMP_LSI 1U

/* TIM14 (RM0090 TIM10 to TIM14 chapter) has a subset of these registers at
 * the same offsets (CR1, DIER, SR, EGR, CNT, PSC, ARR, CCR1); only those are
 * used through this struct. */
#define BM_TIM(base) ((bm_tim_regs_t *)BM_PERIPH(bm_tim_regs_t, (base)))

/* ------------------------------------------------------------------------ */
/* ADC (RM0090 ADC chapter)                                                 */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t SR;      /* 0x00 */
    volatile uint32_t CR1;     /* 0x04 */
    volatile uint32_t CR2;     /* 0x08 */
    volatile uint32_t SMPR1;   /* 0x0C */
    volatile uint32_t SMPR2;   /* 0x10 */
    volatile uint32_t JOFR[4]; /* 0x14 */
    volatile uint32_t HTR;     /* 0x24 reset 0x00000FFF */
    volatile uint32_t LTR;     /* 0x28 */
    volatile uint32_t SQR1;    /* 0x2C */
    volatile uint32_t SQR2;    /* 0x30 */
    volatile uint32_t SQR3;    /* 0x34 */
    volatile uint32_t JSQR;    /* 0x38 */
    volatile uint32_t JDR[4];  /* 0x3C */
    volatile uint32_t DR;      /* 0x4C */
} bm_adc_regs_t;
BM_REG_AT(bm_adc_regs_t, HTR, 0x24);
BM_REG_AT(bm_adc_regs_t, SQR3, 0x34);
BM_REG_AT(bm_adc_regs_t, DR, 0x4C);

typedef struct {
    volatile uint32_t CSR; /* 0x00 */
    volatile uint32_t CCR; /* 0x04 */
    volatile uint32_t CDR; /* 0x08 */
} bm_adc_common_regs_t;
BM_REG_AT(bm_adc_common_regs_t, CCR, 0x04);

#define BM_ADC_SR_EOC         BM_BIT(1)
#define BM_ADC_SR_STRT        BM_BIT(4)
#define BM_ADC_SR_OVR         BM_BIT(5)
#define BM_ADC_CR1_SCAN       BM_BIT(8)
#define BM_ADC_CR1_OVRIE      BM_BIT(26)
#define BM_ADC_CR2_ADON       BM_BIT(0)
#define BM_ADC_CR2_DMA        BM_BIT(8)
#define BM_ADC_CR2_DDS        BM_BIT(9)
#define BM_ADC_CR2_EXTSEL_Pos 24U
#define BM_ADC_CR2_EXTEN_Pos  28U
#define BM_ADC_CR2_SWSTART    BM_BIT(30)
#define BM_ADC_CCR_ADCPRE_Pos 16U
#define BM_ADC_CCR_TSVREFE    BM_BIT(23)

#define BM_ADC1       ((bm_adc_regs_t *)BM_PERIPH(bm_adc_regs_t, BM_ADC1_BASE))
#define BM_ADC_COMMON ((bm_adc_common_regs_t *)BM_PERIPH(bm_adc_common_regs_t, BM_ADC_COMMON_BASE))

/* ------------------------------------------------------------------------ */
/* Watchdogs (RM0090 IWDG and WWDG chapters)                                */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t KR;  /* 0x00 */
    volatile uint32_t PR;  /* 0x04 */
    volatile uint32_t RLR; /* 0x08 reset 0x00000FFF */
    volatile uint32_t SR;  /* 0x0C */
} bm_iwdg_regs_t;
BM_REG_AT(bm_iwdg_regs_t, SR, 0x0C);
#define BM_IWDG_SR_PVU      BM_BIT(0)
#define BM_IWDG_SR_RVU      BM_BIT(1)
#define BM_IWDG_KEY_START   0xCCCCUL
#define BM_IWDG_KEY_UNLOCK  0x5555UL
#define BM_IWDG_KEY_REFRESH 0xAAAAUL
#define BM_IWDG             ((bm_iwdg_regs_t *)BM_PERIPH(bm_iwdg_regs_t, BM_IWDG_BASE))

typedef struct {
    volatile uint32_t CR;  /* 0x00 reset 0x0000007F */
    volatile uint32_t CFR; /* 0x04 reset 0x0000007F */
    volatile uint32_t SR;  /* 0x08 */
} bm_wwdg_regs_t;
BM_REG_AT(bm_wwdg_regs_t, SR, 0x08);
#define BM_WWDG_CR_WDGA       BM_BIT(7)
#define BM_WWDG_CFR_WDGTB_Pos 7U
#define BM_WWDG_CFR_EWI       BM_BIT(9)
#define BM_WWDG_SR_EWIF       BM_BIT(0)
#define BM_WWDG               ((bm_wwdg_regs_t *)BM_PERIPH(bm_wwdg_regs_t, BM_WWDG_BASE))

/* ------------------------------------------------------------------------ */
/* RTC and backup registers (RM0090 RTC chapter)                            */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t TR;       /* 0x00 */
    volatile uint32_t DR;       /* 0x04 reset 0x00002101 */
    volatile uint32_t CR;       /* 0x08 */
    volatile uint32_t ISR;      /* 0x0C reset 0x00000007 */
    volatile uint32_t PRER;     /* 0x10 reset 0x007F00FF */
    volatile uint32_t WUTR;     /* 0x14 reset 0x0000FFFF */
    volatile uint32_t CALIBR;   /* 0x18 */
    volatile uint32_t ALRMAR;   /* 0x1C */
    volatile uint32_t ALRMBR;   /* 0x20 */
    volatile uint32_t WPR;      /* 0x24 */
    volatile uint32_t SSR;      /* 0x28 */
    volatile uint32_t SHIFTR;   /* 0x2C */
    volatile uint32_t TSTR;     /* 0x30 */
    volatile uint32_t TSDR;     /* 0x34 */
    volatile uint32_t TSSSR;    /* 0x38 */
    volatile uint32_t CALR;     /* 0x3C */
    volatile uint32_t TAFCR;    /* 0x40 */
    volatile uint32_t ALRMASSR; /* 0x44 */
    volatile uint32_t ALRMBSSR; /* 0x48 */
    uint32_t reserved;          /* 0x4C */
    volatile uint32_t BKP[20];  /* 0x50 to 0x9C */
} bm_rtc_regs_t;
BM_REG_AT(bm_rtc_regs_t, WPR, 0x24);
BM_REG_AT(bm_rtc_regs_t, SSR, 0x28);
BM_REG_AT(bm_rtc_regs_t, TAFCR, 0x40);
BM_REG_AT(bm_rtc_regs_t, BKP, 0x50);

#define BM_RTC_CR_WUCKSEL_Msk    7UL
#define BM_RTC_CR_WUCKSEL_SPRE   4UL
#define BM_RTC_CR_FMT            BM_BIT(6)
#define BM_RTC_CR_ALRAE          BM_BIT(8)
#define BM_RTC_CR_WUTE           BM_BIT(10)
#define BM_RTC_CR_ALRAIE         BM_BIT(12)
#define BM_RTC_CR_WUTIE          BM_BIT(14)
#define BM_RTC_ISR_ALRAWF        BM_BIT(0)
#define BM_RTC_ISR_WUTWF         BM_BIT(2)
#define BM_RTC_ISR_INITS         BM_BIT(4)
#define BM_RTC_ISR_RSF           BM_BIT(5)
#define BM_RTC_ISR_INITF         BM_BIT(6)
#define BM_RTC_ISR_INIT          BM_BIT(7)
#define BM_RTC_ISR_ALRAF         BM_BIT(8)
#define BM_RTC_ISR_WUTF          BM_BIT(10)
#define BM_RTC_PRER_PREDIV_A_Pos 16U

#define BM_RTC ((bm_rtc_regs_t *)BM_PERIPH(bm_rtc_regs_t, BM_RTC_BASE))

/* ------------------------------------------------------------------------ */
/* CRC calculation unit (RM0090 CRC chapter)                                */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t DR;  /* 0x00 reset 0xFFFFFFFF */
    volatile uint32_t IDR; /* 0x04 */
    volatile uint32_t CR;  /* 0x08 */
} bm_crc_regs_t;
BM_REG_AT(bm_crc_regs_t, CR, 0x08);
#define BM_CRC_CR_RESET BM_BIT(0)
#define BM_CRC          ((bm_crc_regs_t *)BM_PERIPH(bm_crc_regs_t, BM_CRC_BASE))

/* ------------------------------------------------------------------------ */
/* DBGMCU (RM0090 debug support chapter)                                    */
/* ------------------------------------------------------------------------ */
typedef struct {
    volatile uint32_t IDCODE;  /* 0x00 */
    volatile uint32_t CR;      /* 0x04 */
    volatile uint32_t APB1_FZ; /* 0x08 */
    volatile uint32_t APB2_FZ; /* 0x0C */
} bm_dbgmcu_regs_t;
BM_REG_AT(bm_dbgmcu_regs_t, APB2_FZ, 0x0C);
#define BM_DBGMCU_CR_DBG_SLEEP          BM_BIT(0)
#define BM_DBGMCU_CR_DBG_STOP           BM_BIT(1)
#define BM_DBGMCU_CR_DBG_STANDBY        BM_BIT(2)
#define BM_DBGMCU_APB1_FZ_DBG_WWDG_STOP BM_BIT(11)
#define BM_DBGMCU_APB1_FZ_DBG_IWDG_STOP BM_BIT(12)
#define BM_DBGMCU                       ((bm_dbgmcu_regs_t *)BM_PERIPH(bm_dbgmcu_regs_t, BM_DBGMCU_BASE))

/* ------------------------------------------------------------------------ */
/* Factory calibration values (DS8626, temperature sensor and Vrefint       */
/* characteristics). Addresses confirmed in docs/hw/ds8626-values.md.       */
/* ------------------------------------------------------------------------ */
#define BM_VREFINT_CAL_ADDR 0x1FFF7A2AUL
#define BM_TS_CAL1_ADDR     0x1FFF7A2CUL
#define BM_TS_CAL2_ADDR     0x1FFF7A2EUL
#define BM_UID_ADDR         0x1FFF7A10UL

#endif /* BM_REGS_H */
