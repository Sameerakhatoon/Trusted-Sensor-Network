# Errata review: ES0182 Rev 18 against this repo

Source: ST ES0182 "STM32F405/407xx and STM32F415/417xx device errata", Rev 18, read in full for milestone M0. The spec was written from ES0206 (the F42x errata). Every ES0206 item the spec relies on is also in ES0182, on all eight silicon revisions (A, Z, 1, 2, Y, 4, 5, 6). This table replaces the spec's "confirm in ES0182" notes.

Status column from ES0182 Table 3: A = workaround available, N = none, P = partial. "Applies" means this repo uses the feature. Workarounds are summarised, not quoted.

Silicon revision IDs (ES0182 Table 2, DBGMCU_IDCODE REV_ID): A 0x1000, Z 0x1001, 1 0x1003, 2 0x1007, Y and 4 0x100F, 5 and 6 0x101F. The firmware logs REV_ID at boot (BM-STA-05) and `bmtool info` prints the letter. Kits with MB997 D-01 shipped with revision Y; E-01 and G-01 with revision 5 or 6 (UM1472 Rev 9, Table 8).

## Core

| ES0182 | Item | Status | Applies | How this repo handles it |
|---|---|---|---|---|
| 2.1.1 | Interrupted loads to SP (Arm 752770) | A | no | The compiler does not emit `LDR SP`; the fault stub uses `MOV SP, r12`. |
| 2.1.2 | VDIV/VSQRT with very short ISRs (Arm 776924) | A | yes, in principle | Every ISR here is longer than two instructions plus return, so lazy stacking stays on (BM-FPU-02). Recorded in `docs/design/faults.md`. |
| 2.1.3 | Store immediate overlapping exception return (Arm 838869) | A | yes | Driver ISRs end with `bm_dsb()` (DMA, EXTI dispatch). The MPU is enabled, so DISDEFWBUF is not the chosen workaround in release; debug builds set it anyway (BM-FLT-10). |

## System

| ES0182 | Item | Status | Applies | How this repo handles it |
|---|---|---|---|---|
| 2.2.1 | ART prefetch queue not supported | Rev A only | no | Later silicon. GET_INFO reports REV_ID so a Rev A part would be visible. |
| 2.2.2 | Device ID wrong on Rev A | Rev A only | no | As above. |
| 2.2.3 | Debugging Stop mode and SysTick | A | yes | `bm_pwr_stop()` masks the SysTick interrupt when DBG_STOP is set. |
| 2.2.4 | Debugging Stop with WFE | A | no | WFE is not used. |
| 2.2.5 | Debugging Sleep/Stop with WFI (prefetch off, wait states) | A | debug only | Prefetch is on; measurements run without a debugger (BM-PWR-06). |
| 2.2.6 | Standby wake-up with more than one source | A | yes | `bm_pwr_standby()` disables all sources, clears flags, re-enables, then enters Standby (BM-PWR-04, UT-PWR-01). |
| 2.2.7 | Full JTAG without NJTRST | A | yes | PB4 is TIM3_CH1; the board uses SWD only. |
| 2.2.8 | PDR_ON absent on LQFP100 | N | yes | Power-down reset is always on; nothing to do. |
| 2.2.9 | BOR option byte programmed twice | A | no | Option bytes belong to repo 2. Noted for them. |
| 2.2.10 | PH10/PI10 as EXTI sources | N | no | Not used. |
| 2.2.11 | Slowing APB during DMA blocks DMA | A | yes | APB prescalers change only in `bm_clock_init()` (before any DMA) and the CSS NMI path (which keeps them). |
| 2.2.12 | MPU non-bufferable ignored on RTC/IWDG at APB /1 | A | no (APB1 is /4) | The RTC and IWDG drivers read back after critical writes anyway. |
| 2.2.13 | Delay after RCC peripheral clock enable | A | yes | `bm_rcc_enable()` reads the enable register back and executes DSB. |
| 2.2.14 | VBAT monitoring wrong at VDD 2.4 V or less | P | no | VBAT channel not used. |
| 2.2.15 | Internal noise affects ADC accuracy | A | yes | Caches on and prefetch on is the default; the ADC driver averages nothing yet. HIL-ADC-02 measures with and without prefetch and records the difference. This differs from the spec's note, which pointed at an ADCDC1 bit that the F407 does not have. |
| 2.2.16 | RDP level 2 sector protection still changeable | A | no | Repo 2 owns option bytes. |
| 2.2.17 | Delay after DBP before backup domain write | A | yes | `bm_bkp_unlock()` reads PWR_CR back after setting DBP (BM-RTC-01). |
| 2.2.18 | PC13 transitions disturb the LSE | N | yes if an LSE is fitted | PC13 is not driven by this firmware. |
| 2.2.19 | DMA2 corruption serving AHB and APB2 peripherals concurrently | A | yes | DMA2 serves only APB2 peripherals (SPI1, ADC1) and memory-to-memory tests, never GPIO or FSMC (`bm_dma.h`). |
| 2.2.20 | Backup domain corrupted by a missed POR | A | yes | Each backup SRAM area carries magic, version and CRC and is cleared when invalid (BM-RTC-08). |

## Peripherals used by this repo

| ES0182 | Item | Status | How this repo handles it |
|---|---|---|---|
| 2.5.1 | ADC sequencer change during a software-triggered conversion | A | The driver stops the ADC (ADON = 0) before changing SQRx; conversions are hardware triggered by TIM8, which the item does not affect. |
| 2.7.3 | Consecutive compare event missed | N | PWM duty changes go through the preload register (BM-TIM-01). |
| 2.8.1, 2.8.2 | IWDG RVU/PVU not reset in Stop | A | `bm_iwdg_wait_idle()` before Stop (BM-WDG-03). |
| 2.8.3, 2.8.4 | RVU/PVU not cleared when APB < 2 x LSI | A | PCLK1 is 42 MHz, far above 2 x 47 kHz. |
| 2.9.2 | RTC calendar registers not locked properly | A | The driver reads the calendar twice and accepts two matching reads (BM-RTC-05). |
| 2.9.3 | RTC interrupt masked by another on the same EXTI line | A | The RTC alarm handler checks flag A, then B, then A again. |
| 2.9.4 | Calendar init may fail on consecutive INIT entries | A | `bm_rtc_init()` waits for RSF after leaving INIT before any second INIT entry. |
| 2.10.1 | I2C spurious BERR in master mode | A | Cleared, counted, transfer continues (BM-I2C-06). |
| 2.10.3 | I2C START impossible after misplaced STOP | A | First step of the recovery ladder is SWRST (BM-I2C-08). |
| 2.10.4 | I2C tSU;STA violated between 88 and 100 kHz | A | Standard mode runs at 87.9 kHz (BM-I2C-07). |
| 2.11.1 | USART idle frame not detected with a fast transmitter clock | N | 1 ms poll of the DMA position as a backstop (BM-UART-03). |
| 2.11.2 | USART PE cleared by a DR write in full duplex | A | Parity is off; noted in `bm_uart.h`. |
| 2.12.1 | SPI BSY may stay high when disabled | A | Master transmit ends with RXNE, TXE = 1, BSY = 0, bounded (BM-SPI-04). |
| 2.12.3, 2.12.4, 2.12.5 | SPI CRC, last bit, slave BSY | A | No CRC, no slave mode. SPI pins are HIGH speed and APB2 is 84 MHz, inside ES0182 Table 5 for that speed. |
| 2.13.1 | bxCAN TTCM not supported | N | TTCM = 0 always (BM-CAN-05). |

Not used by this repo: FSMC (2.3), SDIO (2.4), DAC (2.6), advanced-timer break items (2.7.1, 2.7.4), I2C slave and SMBus items (2.10.2, 2.10.5), I2C pull-up voltage (2.10.6, pull-ups are at 3.3 V), USART smartcard, mute and hardware flow control items (2.11.3 to 2.11.9), I2S (2.12.6, 2.12.7), USB OTG (2.14, 2.15) and Ethernet (2.16).

## Differences from the spec

- The spec's I2C "analog filter may lock BUSY" note is correctly attributed to the F1; ES0182 has no such item.
- ES0182 has no separate DMA section: the DMA2 item is 2.2.19 under System.
- The ADC noise workaround in ES0182 2.2.15 is "prefetch off, caches on, average", not the F42x ADCDC1 bit.
