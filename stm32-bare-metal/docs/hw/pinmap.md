# Pin map: STM32F407G-DISC1 (MB997)

The board pin table in `bsp/board/mb997.c` is the single source of truth (BM-GPIO-05). This page records where each row comes from. On-board use is from UM1472 Rev 9 Table 7 ("STM32 pin description versus board functions"); alternate function numbers are from the DS8626 alternate function mapping table; peripheral behaviour from the RM0090 chapter named.

M0 acceptance item 1: every "check free" pin in spec section 4.3 was checked against UM1472 Rev 9 Table 7. PD0, PD1, PA1, PA8, PE7 to PE11 and PB4 are listed as free I/O. PD4 is the audio DAC reset. This must be rechecked against the board in hand when it arrives (board revision G changes the audio DAC, see `board-revision.md`).

| Pin | Signal | Peripheral | AF | Mode, type, speed, pull | On-board use (UM1472 Table 7) | Reference |
|---|---|---|---|---|---|---|
| PA2 | USART2_TX to CP2102 RX | USART2 | 7 | AF, push-pull, medium | free | RM0090 USART; DS8626 AF table |
| PA3 | USART2_RX from CP2102 TX | USART2 | 7 | AF, push-pull, medium, pull-up | free | as above; pull-up keeps the line idle when the CP2102 is unplugged |
| PA5 | SPI1_SCK | SPI1 | 5 | AF, push-pull, high | motion sensor SCK | UM1472 Table 7 |
| PA6 | SPI1_MISO | SPI1 | 5 | AF, high | motion sensor SDO | UM1472 Table 7 |
| PA7 | SPI1_MOSI | SPI1 | 5 | AF, high | motion sensor SDI | UM1472 Table 7 |
| PE3 | Accelerometer CS, active low | GPIO | - | output, high, initial 1 | motion sensor CS | UM1472 Table 7 |
| PE0 | Accelerometer INT1 (data ready) | EXTI0 | - | input | motion sensor INT1 | RM0090 EXTI |
| PE1 | Accelerometer INT2 (motion wake) | EXTI1 | - | input | motion sensor INT2 | RM0090 EXTI |
| PB6 | I2C1_SCL | I2C1 | 4 | AF, open drain, medium, no pull | audio DAC SCL | RM0090 I2C |
| PB9 | I2C1_SDA | I2C1 | 4 | AF, open drain, medium, no pull | audio DAC SDA | RM0090 I2C |
| PD4 | CS43L22 reset | GPIO | - | output, low, initial 0 (held in reset) | audio DAC RESET | UM1472 Table 7 |
| PD0 | CAN1_RX | CAN1 | 9 | AF, high, pull-up | free | RM0090 bxCAN; DS8626 AF table |
| PD1 | CAN1_TX | CAN1 | 9 | AF, high | free | as above |
| PD12 | LD4 green, TIM4_CH1 | TIM4 | 2 | AF, low | LED | RM0090 general-purpose timers |
| PD13 | LD3 orange, TIM4_CH2 | TIM4 | 2 | AF, low | LED | as above |
| PD14 | LD5 red, TIM4_CH3 | TIM4 | 2 | AF, low | LED | as above |
| PD15 | LD6 blue, TIM4_CH4 | TIM4 | 2 | AF, low | LED | as above |
| PB4 | TIM3_CH1 input capture | TIM3 | 2 | AF, low | free (NJTRST) | ES0182 2.2.7: SWD only |
| PA1 | ADC123_IN1 potentiometer | ADC1 | analog | analog | free | RM0090 ADC |
| PA0 | User button B1, WKUP | GPIO, PWR | - | input | B1 | RM0090 PWR |
| PA8 | MCO1, HSE / 5 | RCC | 0 | AF, very high | free | RM0090 RCC |
| PB3 | SWO | DBG | 0 | AF, very high | SWO | UM1472 |
| PA13, PA14 | SWDIO, SWCLK | DBG | 0 | AF, very high | ST-LINK | UM1472 |
| PE7 to PE10 | Trace pins TP0 to TP3 | GPIO | - | output, very high | free | RM0090 GPIO |
| PE11 | Stuck-bus fixture through 330 ohm to SDA | GPIO | - | output, open drain, released high | free | test fixture |

## Speed choice (skill A3)

The GPIO output speed (OSPEEDR) sets the output driver's slew rate, and DS8626's I/O AC characteristics table gives the maximum frequency and rise time for each setting at a load capacitance. Faster edges radiate more and ring on long wires. So:

- Console and I2C: medium. 921600 baud is a 1.1 us bit; I2C at 400 kHz needs edges slower than the 300 ns rise time limit anyway, which the pull-ups set, not the driver.
- SPI: high. 5.25 MHz SCK has a 190 ns period. ES0182 Table 5 limits the APB2 clock for SPI master receive by pin speed: 84 MHz at high or very high speed, 75 MHz at medium. APB2 is 84 MHz, so SPI must be high or very high.
- Trace pins and MCO1: very high, because they carry timing measurements.

## Conflicts found and resolved

- EXTI line 0 is time-shared. PA0, PD0 and PE0 can all reach it (SYSCFG_EXTICR1 picks one port per line). It belongs to the accelerometer INT1 (PE0: data ready, or the FIFO watermark); during a Stop with BM_WAKE_CAN, `bm_pwr_stop()` lends it to CAN1 RX (PD0, falling edge) through `bm_exti_handover()` and gives it back with its callback through `bm_exti_restore()` before interrupts run, replaying a latched INT1 through the NVIC. INT1 events are not seen during that Stop; the motion wake stays on INT2 (PE1, EXTI 1) and the UART wake on EXTI 3 (PA3). the button is sampled every 1 ms with a 20 ms debounce. `bm_exti_config()` returns BM_ERR_BUSY for a second port (BM-IRQ-05).
- CAN1 on PB8/PB9 collides with I2C1_SDA on PB9, and on PA11/PA12 with USB OTG FS. CAN1 uses PD0/PD1.
- PB10 (I2C2_SCL) drives the microphone clock, so I2C2 is not used.
- SPI1 is fixed to the accelerometer, so the BME280 is on I2C1.
