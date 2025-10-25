# Requirements

Source of truth for every `BM-*` requirement (spec sections 6 and 7.1), with the tests that verify each one (spec section 7.9). `tools/trace.py` checks this table against the test sources in both directions and writes `docs/TRACEABILITY.md`.

Text is summarised from the specification; register and bit names are the RM0090 names.


## 6.1 Build system and toolchain

| ID | Requirement | Tests |
|---|---|---|
| BM-BLD-01 | The build shall use CMake (3.25 or newer) with Ninja and a toolchain file that pins the Arm GNU Toolchain release (13.3.Rel1 in the container image) [42]. | BLD-REPRO-01 |
| BM-BLD-02 | Every firmware image shall be produced as `.elf`, `.bin`, `.hex` and `.map`, and the build shall print the memory-region usage (`-Wl,--print-memory-usage`). | BLD-MAP-01 |
| BM-BLD-03 | Every image shall contain a GNU build ID (`-Wl,--build-id=sha1`) placed in flash in a `KEEP`ed section after the vector table, readable at run time through linker symbols [33]. | BLD-ID-01, BLD-MAP-01 |
| BM-BLD-04 | Two builds of the same commit in different directories and at different times shall produce identical `.bin` files and identical build IDs [34][43]. | BLD-REPRO-01 |
| BM-BLD-05 | CI shall publish a size report per image (text, data, bss per section and the 20 largest symbols) and a diff against the main branch on every pull request. | BLD-SIZE-01 |
| BM-BLD-06 | The bootloader subset (bsp, clock, gpio, uart, crc, flash, can, diag) built at `-Os` shall fit in 20 KB of flash, leaving repo 2 at least 12 KB for its own code inside the 32 KB bootloader region. A linker `ASSERT` in a test image enforces it. | BLD-SIZE-02 |
| BM-BLD-07 | The build shall compile with `-Wall -Wextra -Werror -Wshadow -Wdouble-promotion -Wundef -Wcast-align -Wdate-time` and zero warnings. | BLD-WARN-01 |
| BM-BLD-08 | A release configuration (`BM_RELEASE=ON`) shall exclude every test-automation command handler listed in ADR-012. | BLD-REL-01 |

## 6.2 Startup code and vector table

| ID | Requirement | Tests |
|---|---|---|
| BM-STA-01 | The vector table shall contain the initial MSP, the 15 Cortex-M system exception entries and all 82 STM32F407 interrupt entries (IRQ 0 to 81, RM0090 vector table [1]), each defaulting to a `Default_Handler` that records the active vector number from `SCB->ICSR.VECTACTIVE` and enters the fault path. | BLD-VEC-01, FI-FLT-07 |
| BM-STA-02 | The vector table shall be placed at the start of the image and aligned to 512 bytes, because VTOR requires alignment to the next power of two of the table size (98 entries x 4 bytes = 392 bytes, so 512) [7]. | BLD-VEC-01 |
| BM-STA-03 | `Reset_Handler` shall, in order: enable CP10 and CP11 full access in `SCB->CPACR` followed by `DSB` and `ISB`; copy `.data`, `.ccm_data` and `.ramfunc` from flash; zero `.bss` and `.ccm_bss`; leave `.noinit` untouched; paint the unused main stack with 0xA5A5A5A5; call `bm_clock_init()`; set VTOR to the image's vector table; call C constructors if any; call `main()`. | RN-BOOT-01, RN-MEM-01, HIL-BOOT-01 |
| BM-STA-04 | If `main()` returns, the startup code shall record a `MAIN_RETURNED` reset reason and reset the device. | RN-BOOT-01 |
| BM-STA-05 | The startup code shall log the silicon revision from `DBGMCU_IDCODE` (REV_ID and DEV_ID) at boot so that errata applicability is known for every HIL log. | HIL-BOOT-01 |

## 6.3 Linker script and memory map

| ID | Requirement | Tests |
|---|---|---|
| BM-MEM-01 | The linker script shall define memory regions FLASH (origin and length from template parameters), SRAM1 (0x20000000, 112 KB), SRAM2 (0x2001C000, 16 KB), CCM (0x10000000, 64 KB) and BKPSRAM (0x40024000, 4 KB), per the RM0090 memory map [1]. | BLD-MAP-01 |
| BM-MEM-02 | The main stack shall be in CCM with a configurable size (default 8 KB), with a 256-byte MPU guard region immediately below it, aligned to 256 bytes. | BLD-MAP-03, FI-MPU-01 |
| BM-MEM-03 | All buffers used by DMA shall be in the `.dma_bss` section in SRAM1 or SRAM2; a linker `ASSERT` shall fail the build otherwise. | BLD-MAP-02, UT-DMA-03 |
| BM-MEM-04 | A bounded heap (default 0 bytes, configurable) shall sit in SRAM2 after `.sram2_bss`; `_sbrk` shall never grow past `__heap_limit` and shall return `ENOMEM` instead. | UT-HEAP-01 |
| BM-MEM-05 | A `.ramfunc` section of at most 1 KB shall be placed in SRAM1, copied at startup, and marked read-only and executable by the MPU after the copy (section 6.24). | BLD-MAP-03, HIL-MPU-01 |
| BM-MEM-06 | The script shall export symbols for every region boundary used by the MPU setup, the stack painter, the crash record and the stack snapshot bounds check. | BLD-MAP-03, RN-MEM-01 |

## 6.4 Clock tree, flash latency and the ART accelerator

| ID | Requirement | Tests |
|---|---|---|
| BM-CLK-01 | `bm_clock_init()` shall configure HSE 8 MHz, PLL M=4, N=168, P=2, Q=7 (VCO input 2 MHz, VCO 336 MHz), SYSCLK = PLL = 168 MHz, AHB /1 (168 MHz), APB1 /4 (42 MHz), APB2 /2 (84 MHz) (ADR-009) [1]. | UT-CLK-01, RN-CLK-01, HIL-CLK-01 |
| BM-CLK-02 | Before switching SYSCLK to the PLL, the function shall set the regulator voltage scale to Scale 1 (PWR_CR VOS, after enabling the PWR clock) and set FLASH_ACR LATENCY to 5 wait states for 168 MHz at 2.7 to 3.6 V (RM0090 embedded flash chapter, "number of wait states according to CPU clock frequency" table [1]), and shall read ACR back to confirm the latency took effect before the switch. | UT-CLK-02, RN-CLK-01 |
| BM-CLK-03 | The function shall enable the instruction cache, data cache and prefetch (FLASH_ACR ICEN, DCEN, PRFTEN), pulsing each cache reset (ICRST, DCRST) while that cache is disabled, before enabling it. | RN-CLK-01 |
| BM-CLK-04 | Every wait for a ready flag (HSERDY, PLLRDY, SWS) shall be bounded; on HSE timeout the function shall fall back to HSI 16 MHz with PLL M=8, N=168, P=2, Q=7 (still 168 MHz) and return `BM_CLK_DEGRADED_HSI`. | UT-CLK-02, FI-CLK-01 |
| BM-CLK-05 | The clock security system (RCC_CR CSSON) shall be enabled; on HSE failure the NMI handler shall clear CSSF, switch to the HSI-based PLL, record the event in the diagnostics counters and continue. | FI-CLK-01 |
| BM-CLK-06 | The module shall export `bm_clock_hz()` for SYSCLK, HCLK, PCLK1, PCLK2 and both timer clocks, and shall report timer clocks as twice the APB clock when the APB prescaler is not 1 (84 MHz for APB1 timers, 168 MHz for APB2 timers) [1]. | UT-CLK-01, HIL-CLK-01 |
| BM-CLK-07 | `bm_clock_restore_after_stop()` shall re-enable HSE and the PLL and switch back, because the system wakes from Stop on HSI (RM0090 PWR chapter, exiting Stop mode [1]). | HIL-CLK-02, HIL-PWR-02 |
| BM-CLK-08 | A diagnostic option shall output HSE / 5 on MCO1 (PA8) so the crystal frequency can be checked with the logic analyzer. | LA-CLK-01 |

## 6.5 GPIO

| ID | Requirement | Tests |
|---|---|---|
| BM-GPIO-01 | `bm_gpio_config()` shall set MODER, OTYPER, OSPEEDR, PUPDR and AFRL/AFRH for one pin from a `bm_gpio_cfg_t`, writing the output level through BSRR before switching the pin to output, so the pin never glitches to the wrong level. | UT-GPIO-01, LA-GPIO-01, UT-GPIO-03 |
| BM-GPIO-02 | Pin set and clear shall be single writes to BSRR (no read-modify-write of ODR), so an interrupt cannot corrupt another pin's state on the same port. | UT-GPIO-01, HIL-GPIO-01, UT-GPIO-03 |
| BM-GPIO-03 | The BSP shall put every unused pin in analog mode at boot to reduce leakage, except the SWD pins. | RN-GPIO-01, HIL-PWR-01, UT-GPIO-03 |
| BM-GPIO-04 | `bm_gpio_lock()` shall apply the LCKR lock key sequence to pins whose configuration must never change at run time (SWD, CAN, console) and verify that LCKK reads back as set. | RN-GPIO-01, HIL-GPIO-01, UT-GPIO-03 |
| BM-GPIO-05 | The board pin table shall contain each pin at most once; a host test shall check it. | UT-GPIO-02 |

## 6.6 EXTI, NVIC and the interrupt priority scheme

| ID | Requirement | Tests |
|---|---|---|
| BM-IRQ-01 | The system shall use all 4 implemented priority bits as preemption priority with no sub-priority (AIRCR PRIGROUP set accordingly, with the VECTKEY write) [6]. | UT-IRQ-02, RN-IRQ-01, UT-IRQ-04 |
| BM-IRQ-02 | Every enabled interrupt shall take its priority from one table in `bsp/board/irq_prio.h`; a host test shall fail if a source lacks an entry. | UT-IRQ-01, UT-IRQ-04 |
| BM-IRQ-03 | Levels 0 to 4 shall be reserved for interrupts that never call RTOS services; levels 5 to 14 may; level 15 is PendSV and SysTick (section 5.4). | UT-IRQ-03 |
| BM-IRQ-04 | `bm_exti_config()` shall select the port for a line through SYSCFG_EXTICRx (after enabling the SYSCFG clock), set RTSR and FTSR, clear any pending bit in PR by writing 1, then unmask IMR. | RN-IRQ-01, HIL-IRQ-01, UT-IRQ-05 |
| BM-IRQ-05 | `bm_exti_config()` shall refuse to map a line that is already mapped to another port and return `BM_ERR_BUSY` (the PA0 and PE0 conflict in section 4.3). | UT-IRQ-03 |
| BM-IRQ-06 | EXTI handlers shall clear the PR bit by writing 1 to that bit only, before calling the callback, and read PR back before returning so the clear completes before exception return. | HIL-IRQ-01, LA-IRQ-01, UT-IRQ-05 |
| BM-IRQ-07 | Critical sections shall use BASEPRI at level 5 (masking only RTOS-aware interrupts) by default and PRIMASK only where every interrupt must be blocked, with nesting support. | UT-IRQ-03, HIL-IRQ-02 |

## 6.7 Time base: SysTick, TIM2 and the DWT cycle counter

| ID | Requirement | Tests |
|---|---|---|
| BM-TIME-01 | The SysTick backend shall interrupt at 1 kHz from HCLK (reload 168000 - 1) and maintain a 32-bit millisecond counter. | RN-TIME-01, HIL-TIME-01 |
| BM-TIME-02 | The TIM2 backend shall run TIM2 as a free-running 32-bit counter at 1 MHz (prescaler from the 84 MHz timer clock) and derive milliseconds from it without an interrupt. | HIL-TIME-01 |
| BM-TIME-03 | Elapsed-time and deadline helpers shall use unsigned subtraction so that every deadline check works across counter wrap; a host test shall check the wrap at 2^32. | UT-TIME-01 |
| BM-TIME-04 | `bm_dwt_init()` shall set DEMCR TRCENA, reset CYCCNT and set DWT_CTRL CYCCNTENA; `bm_dwt_cycles()` shall return CYCCNT. | HIL-TIME-02 |
| BM-TIME-05 | `bm_delay_us()` shall busy-wait on CYCCNT and be accurate to within 1 us plus call overhead at 168 MHz for delays of 1 to 1000 us. | HIL-TIME-02, LA-TIME-01 |
| BM-TIME-06 | The time base shall provide the 1 ms tick for the user button debounce (section 4.3) with a 20 ms stable-state filter. | UT-TIME-02 |

## 6.8 DMA

| ID | Requirement | Tests |
|---|---|---|
| BM-DMA-01 | `bm_dma_config()` shall disable the stream, wait until SxCR.EN reads 0 (bounded), clear all five stream flags in LIFCR or HIFCR, then program PAR, M0AR, NDTR, FCR and CR, in that order (RM0090 DMA stream configuration procedure [1]). | UT-DMA-01, RN-DMA-01 |
| BM-DMA-02 | The driver shall support normal and circular modes with half-transfer and transfer-complete callbacks, and shall report transfer-error, FIFO-error and direct-mode-error flags as `BM_ERR_HW`, recording the flag in a per-stream error counter. | RN-DMA-01, HIL-DMA-01, FI-DMA-01 |
| BM-DMA-03 | After writing SxCR, the driver shall read it back and return `BM_ERR_HW` if requested mode bits (CIRC, HTIE) did not stick, so a missing feature (as in the Renode model) is detected rather than silently mishandled. | UT-DMA-02, RN-DMA-01 |
| BM-DMA-04 | The driver shall reject memory addresses outside SRAM1 and SRAM2 (and flash, for memory-to-peripheral sources) with `BM_ERR_BADADDR`. | UT-DMA-03 |
| BM-DMA-05 | Stream and channel assignments shall come from one table matching the RM0090 DMA request mapping tables, and a host test shall check that no stream is assigned twice. | UT-DMA-01 |

## 6.9 UART console driver

| ID | Requirement | Tests |
|---|---|---|
| BM-UART-01 | The driver shall configure USART2 for 8N1 at a requested baud rate (115200 default, 921600 supported), computing BRR from PCLK1 with rounding, and shall return `BM_ERR_BADARG` if the resulting error exceeds 2 percent. | UT-UART-01, LA-UART-01 |
| BM-UART-02 | Reception shall use DMA1 stream 5 in circular mode into a 512-byte buffer, with the USART IDLE interrupt and the DMA half-transfer and transfer-complete interrupts all calling one function that hands the bytes between the last read position and the current write position (derived from NDTR) to the consumer. | UT-UART-02, RN-UART-01, HIL-UART-01 |
| BM-UART-03 | Because an idle frame can be missed when the remote transmitter's clock is faster than the receiver's (USART erratum "Idle frame is not detected if receiver clock speed is deviated", with no workaround [4]; confirm in ES0182 [3]), the time base shall also poll the DMA position every 1 ms so no received byte waits longer than 1 ms for delivery. | UT-UART-02, HIL-UART-02 |
| BM-UART-04 | Transmission shall use DMA1 stream 6 from a 1 KB software ring, sending the largest contiguous chunk per DMA transfer and continuing from the TC interrupt; `bm_uart_write()` shall never block and shall return the number of bytes accepted. | UT-UART-03, UT-RING-01, RN-UART-02, HIL-UART-01, UT-RING-02 |
| BM-UART-05 | The driver shall count overrun (ORE), framing (FE), noise (NF) and parity (PE) errors, clear them with the SR-then-DR read sequence (RM0090 USART status register [1]), and expose the counters. | FI-UART-01 |
| BM-UART-06 | `bm_uart_flush()` shall wait (bounded) for the TX ring to empty and for the USART TC flag, so low-power entry does not cut off the last byte. | HIL-PWR-02, LA-UART-01 |
| BM-UART-07 | A polled, interrupt-free `bm_uart_panic_write()` shall exist for the fault handler. | HIL-FLT-01 |

## 6.10 Framed binary protocol (COBS with CRC-32)

| ID | Requirement | Tests |
|---|---|---|
| BM-PROTO-01 | A frame on the wire shall be `COBS(header // body // CRC-32)` followed by a single 0x00 delimiter; COBS guarantees that no 0x00 appears inside the encoded frame [37]. | UT-COBS-01, UT-COBS-02 |
| BM-PROTO-02 | The header shall be `version (1 byte, value 1)`, `type (1 byte)`, `seq (1 byte)`, `flags (1 byte)`; the body is 0 to 256 bytes; the CRC is CRC-32/ISO-HDLC over header and body, little-endian (ADR-006). | UT-CRC-01, UT-PROTO-01 |
| BM-PROTO-03 | The decoder shall resynchronise on the next 0x00 after any error, discard frames with a bad CRC, bad length or unknown version, and count each class of error. | UT-PROTO-02, HIL-PROTO-01, UT-PROTO-04 |
| BM-PROTO-04 | Every request from the host shall get exactly one response with the same `seq`, whose first body byte is the status (`bm_err_t` value). | UT-PROTO-01, RN-PROTO-01, HIL-PROTO-01, UT-PROTO-04 |
| BM-PROTO-05 | Device-originated frames (LOG, EVENT) shall use `seq = 0` and set the `unsolicited` flag. | UT-PROTO-01, HIL-LOG-01 |
| BM-PROTO-06 | The encoder and decoder shall be pure C with no hardware dependencies and shall survive a host fuzz run of 10 million random and mutated frames with no crash and no sanitizer report. | UT-PROTO-03 |
| BM-PROTO-07 | The command table shall be data-driven (type, minimum body length, handler, release-allowed flag) so BM-BLD-08 can exclude handlers by flag. | BLD-REL-01 |

## 6.11 SPI driver

| ID | Requirement | Tests |
|---|---|---|
| BM-SPI-01 | `bm_spi_init()` shall configure SPI1 as master, 8-bit frames, MSB first, software slave management (SSM = 1, SSI = 1), with CPOL, CPHA and the baud prescaler taken from the device descriptor. | RN-SPI-01, LA-SPI-01 |
| BM-SPI-02 | Chip select shall be a GPIO driven by the driver around each transaction, with a configurable setup and hold delay in microseconds. | LA-SPI-01 |
| BM-SPI-03 | `bm_spi_xfer()` shall perform full-duplex transfers by polling for lengths up to 8 bytes and by DMA (DMA2 streams 2 and 3) above that, completing through a callback. | UT-SPI-01, HIL-SPI-01 |
| BM-SPI-04 | Ending a transfer shall follow the RM0090 sequence before CS is released or SPE cleared: wait for RXNE to drain the last byte, then TXE = 1, then BSY = 0, all bounded (RM0090 SPI chapter, disabling the SPI [1]). | UT-SPI-02, LA-SPI-01 |
| BM-SPI-05 | The driver shall detect and clear overrun (OVR, cleared by reading DR then SR) and mode fault (MODF), report them as `BM_ERR_OVR` and `BM_ERR_HW`, and count them. | UT-SPI-02 |
| BM-SPI-06 | The driver shall serialise access from multiple callers with a busy flag and return `BM_ERR_BUSY` rather than corrupting an ongoing transfer (C6). | UT-SPI-01 |

## 6.12 On-board accelerometer (LIS3DSH or LIS302DL)

| ID | Requirement | Tests |
|---|---|---|
| BM-ACC-01 | At init the driver shall read `WHO_AM_I` (0x0F) and select the LIS3DSH backend for 0x3F [19], the LIS302DL backend for 0x3B [20], or return `BM_ERR_HW` with the raw ID logged for any other value. | UT-ACC-01, RN-ACC-01, HIL-ACC-01 |
| BM-ACC-02 | Both backends shall implement one `acc_ops` interface: `init(odr, range)`, `read_xyz_mg(int16_t out[3])`, `enable_drdy_irq()`, `enable_motion_wake(threshold_mg)`, `enable_fifo(watermark, cb, ctx)` (BM-ACC-07). | UT-ACC-01, UT-ACC-07 |
| BM-ACC-03 | The LIS3DSH backend shall configure 100 Hz output data rate with all axes enabled and block data update set (CTRL_REG4 at 0x20), plus +/-2 g full scale (CTRL_REG5 at 0x24), and shall route data ready to INT1 (CTRL_REG3 at 0x23). Register addresses and bit positions shall be checked against the LIS3DSH datasheet [19]. | RN-ACC-01, HIL-ACC-02 |
| BM-ACC-04 | A data-ready interrupt on PE0 (EXTI0) shall start a DMA burst read of the six output registers (OUT_X_L at 0x28 onwards, with address auto-increment) without CPU polling, and deliver the converted sample through a callback. | HIL-ACC-02, LA-SPI-01 |
| BM-ACC-05 | Raw counts shall be converted to milli-g with the datasheet sensitivity for the configured range (0.06 mg/digit at +/-2 g for the LIS3DSH, 18 mg/digit at +/-2.3 g for the LIS302DL; confirm both in the datasheets [19][20]), in integer arithmetic. | UT-ACC-02, HIL-ACC-02 |
| BM-ACC-06 | A host test shall check the conversion and the backend selection with recorded register dumps. | UT-ACC-01, UT-ACC-02 |
| BM-ACC-07 | 400 Hz and FIFO watermark mode. `init(400, 2)` on the LIS3DSH shall set CTRL_REG4 ODR 0111 (400 Hz) with BDU and X, Y, Z enabled; `init(100, 2)` stays as BM-ACC-03 and any other combination returns `BM_ERR_BADARG` (the LIS302DL backend keeps 100 Hz only). `enable_fifo(watermark, cb, ctx)` shall set FIFO stream mode with the watermark (FIFO_CTRL at 0x2E), route the watermark interrupt to INT1 on PE0 (EXTI0) through CTRL_REG3 and CTRL_REG6 (FIFO_EN alongside ADD_INC), and on each watermark interrupt start one SPI DMA burst of watermark x 6 bytes from OUT_X_L, then call `cb` in interrupt context (the DMA completion, at `BM_PRIO_SENSOR`) with n = watermark samples in milli-g and `overrun` from FIFO_SRC (0x2F) OVRN read at the watermark. The watermark shall be 1 to 31 and the burst shall fit the DMA buffer, else `BM_ERR_BADARG`; the LIS302DL backend returns `BM_ERR_UNSUPPORTED`. Data-ready mode and FIFO mode are exclusive on INT1: enabling one shall disable the other first. Each watermark interrupt shall read FIFO_SRC and drain the whole fill level (FSS), repeating while WTM stays set (bounded), so INT1 falls below the watermark; after any wake an owned EXTI line whose latched source is at its active level shall be served once, so a missed INT1 edge cannot stall sampling. | UT-ACC-03, UT-ACC-04, UT-ACC-05, UT-ACC-06, UT-ACC-07, RN-ACC-02, RN-ACC-03, HIL-ACC-02, UT-ACC-08, UT-PWR-07, RN-ACC-04, RN-ACC-05 |

## 6.13 I2C master with timeouts, NACK handling and bus recovery

| ID | Requirement | Tests |
|---|---|---|
| BM-I2C-01 | `bm_i2c_init()` shall configure I2C1 with FREQ = PCLK1 in MHz (42), and for Fast mode 400 kHz CCR = 35 with F/S = 1 and DUTY = 0 (42 MHz / (3 x 400 kHz) = 35) and TRISE = 13 (300 ns x 42 MHz + 1, rounded down); for Standard mode CCR = 239 and TRISE = 43, giving 87.9 kHz rather than 100 kHz (see BM-I2C-07). Formulas from RM0090 I2C_CCR and I2C_TRISE [1]. | UT-I2C-01, LA-I2C-01 |
| BM-I2C-02 | `bm_i2c_xfer()` shall support write, read and write-then-read with a repeated START, for 1 to 255 bytes, using the RM0090 master receiver procedures for 1-byte, 2-byte and N-byte reads (ACK, POS, STOP and BTF handling). | UT-I2C-02, RN-I2C-01, LA-I2C-01 |
| BM-I2C-03 | Transfers shall be interrupt driven (event and error interrupts, ADR-007) and complete through a callback, with a blocking wrapper for simple callers. | RN-I2C-01, HIL-I2C-01 |
| BM-I2C-04 | Every transfer shall have a deadline (default 10 ms plus 100 us per byte); on expiry the driver shall abort, run the recovery ladder and return `BM_ERR_TIMEOUT`. | UT-I2C-03, FI-I2C-01 |
| BM-I2C-05 | An address NACK shall return `BM_ERR_NACK` after generating STOP and shall not trigger recovery; a data NACK during a write shall return `BM_ERR_NACK` with the count of bytes accepted. | UT-I2C-02, RN-I2C-02 |
| BM-I2C-06 | Bus error (BERR) in master mode shall be cleared and counted and the transfer continued, because the F4 can raise a spurious BERR in master mode with no effect on the transfer (erratum "Spurious Bus Error detection in Master mode" [4]); arbitration loss (ARLO) shall abort with `BM_ERR_ARLO`. | UT-I2C-02 |
| BM-I2C-07 | Standard mode shall run at no more than 88 kHz, because between 88 and 100 kHz the repeated-START setup time tSU;STA can be slightly violated (erratum "Mismatch on the Setup time for a repeated Start condition timing parameter"; workaround: 88 kHz or Fast mode [4]). | UT-I2C-01, LA-I2C-02 |
| BM-I2C-08 | The recovery ladder shall be: (1) software reset of the peripheral with I2C_CR1 SWRST, which is also the erratum workaround when a misplaced STOP leaves the peripheral unable to generate START [4]; (2) if SDA or SCL is still low or BUSY is still set, the 9-clock bus clear (BM-I2C-09); (3) RCC peripheral reset (RCC_APB1RSTR I2C1RST) and full re-initialisation; (4) give up with `BM_ERR_BUS`, mark the bus faulted, and retry from step 1 after a back-off of 100 ms doubling to 5 s. | UT-I2C-03, FI-I2C-01, FI-I2C-02, RN-I2C-03 |
| BM-I2C-09 | The bus clear shall disable the peripheral, configure SCL and SDA as open-drain GPIO outputs driven high, then while SDA reads low and fewer than 9 pulses have been sent, pulse SCL low then high for 5 us each; then generate a STOP (SDA low, SCL high, SDA high); then reconfigure the pins to AF4 and re-initialise the peripheral. If SCL reads low with the outputs released for more than 1 ms, the driver shall report `BM_ERR_SCL_STUCK` and not pulse [16][48]. | UT-I2C-04, FI-I2C-01, LA-I2C-02, RN-I2C-03 |
| BM-I2C-10 | At init, before enabling the peripheral, the driver shall check that both lines read high as inputs and run the bus clear if SDA is low, because a slave can hold SDA after the MCU resets mid-byte. | FI-I2C-03 |
| BM-I2C-11 | The driver shall keep counters: transfers, NACKs, timeouts, BERR, ARLO, SWRST recoveries, bus clears, RCC resets, give-ups. | HIL-I2C-02 |
| BM-I2C-12 | The driver shall be safe to call from several contexts: a transfer request while one is active returns `BM_ERR_BUSY` (bare metal) or is serialised by a lock hook that repo 3 binds to a FreeRTOS mutex with priority inheritance. | UT-I2C-05 |

## 6.14 BME280 driver

| ID | Requirement | Tests |
|---|---|---|
| BM-BME-01 | Init shall read the chip ID register 0xD0 and require 0x60; a value of 0x58 shall be reported as `BMP280_DETECTED` (a common counterfeit or mislabelled module), and anything else as `BM_ERR_HW` [17][18]. | UT-BME-01, RN-BME-01, UT-BME-05 |
| BM-BME-02 | Init shall issue a soft reset (write 0xB6 to register 0xE0), wait until the status register (0xF3) im_update bit clears (bounded, 10 ms), then read the calibration blocks 0x88 to 0xA1 and 0xE1 to 0xE7 [17]. | UT-BME-01, UT-BME-05 |
| BM-BME-03 | The driver shall unpack the humidity coefficients correctly, including dig_H4 and dig_H5, which share register 0xE5 as 4-bit halves and are signed 12-bit values [17]. | UT-BME-02 |
| BM-BME-04 | Configuration shall write ctrl_hum (0xF2) before ctrl_meas (0xF4), because a ctrl_hum change only takes effect after a ctrl_meas write [17]; default oversampling x1 for all three, forced mode, IIR filter off (weather-monitoring settings recommended in the datasheet). | UT-BME-01, UT-BME-05 |
| BM-BME-05 | A measurement shall trigger forced mode, wait the datasheet maximum measurement time for the chosen oversampling (computed from the datasheet's measurement-time formula, not a fixed delay), then burst-read 0xF7 to 0xFE in one transaction so all values come from one measurement. | RN-BME-01, HIL-BME-01, UT-BME-05, UT-BME-06 |
| BM-BME-06 | Compensation shall implement the datasheet's 32-bit integer formulas for temperature (0.01 degC), pressure (the 64-bit integer variant, Pa in Q24.8) and humidity (%RH in Q22.10), written from the datasheet text and pseudo-code, with no floating point [17]. | UT-BME-03, HIL-BME-02, UT-BME-06 |
| BM-BME-07 | The compensation functions shall be pure functions tested on the host against reference vectors: the worked example in the BMP280 datasheet for temperature and pressure (its compensation is identical for those two quantities) [18], plus vectors you generate with a double-precision reference implementation from the datasheet's floating-point formulas, with a tolerance of 0.01 degC, 1 Pa and 0.1 %RH. | UT-BME-03 |
| BM-BME-08 | The driver shall reject a reading where the raw ADC value equals the skipped-measurement value 0x80000 (temperature, pressure) or 0x8000 (humidity) and return `BM_ERR_STATE` [17]. | UT-BME-04 |

## 6.15 bxCAN driver

| ID | Requirement | Tests |
|---|---|---|
| BM-CAN-01 | Init shall leave sleep mode (MCR SLEEP = 0, wait SLAK = 0), request initialisation (INRQ = 1, wait INAK = 1), program BTR, filters and MCR options, then leave initialisation (INRQ = 0, wait INAK = 0, which requires 11 consecutive recessive bits on the bus), every wait bounded (RM0090 bxCAN operating modes [1]). | RN-CAN-01, HIL-CAN-01, FI-CAN-03 |
| BM-CAN-02 | Bit timing for 500 kbit/s from the 42 MHz APB1 clock shall be BRP = 6, BS1 = 11 tq, BS2 = 2 tq, SJW = 1 tq: 14 tq per bit, sample point 12/14 = 85.7 percent, BTR = 0x001A0005 (fields hold value minus 1) [1][14]. | UT-CAN-01, LA-CAN-01 |
| BM-CAN-03 | A host-side calculator `bm_can_timing()` shall enumerate valid BRP, BS1 and BS2 combinations for a given clock and bit rate within the bxCAN limits (BS1 1 to 16, BS2 1 to 8) [14] and choose the one closest to a target sample point; a test shall confirm it returns the BM-CAN-02 values for 42 MHz and 500 kbit/s with target 87.5 percent. | UT-CAN-01, UT-CAN-05 |
| BM-CAN-04 | MCR shall set TXFP = 1 (chronological transmit order, ADR-008), NART = 0 (automatic retransmission), RFLM = 1 (receive FIFO locked on overrun), TTCM = 0, and ABOM according to the bus-off policy (BM-CAN-09). With RFLM = 1 a full FIFO discards the new frame and keeps the three oldest; with RFLM = 0 the newest frame overwrites the last one. RFLM = 1 makes ISO-TP sequence gaps visible as FOVR counts rather than silent replacement. | UT-CAN-02, HIL-CAN-02 |
| BM-CAN-05 | TTCM shall stay 0 because time-triggered communication mode is not supported on this silicon (erratum "BxCAN time triggered communication mode not supported" [4]). | UT-CAN-02 |
| BM-CAN-06 | The driver shall accept a caller-supplied filter table (up to 14 banks for CAN1, 32-bit mask or list mode, FIFO assignment per bank), program it under FMR FINIT = 1, and set CAN2SB so CAN1 owns banks 0 to 13 (the filter banks are shared with CAN2 and live in CAN1's register block [1]). | UT-CAN-02, RN-CAN-01, HIL-CAN-01 |
| BM-CAN-07 | Transmit shall go through a software queue of 32 frames feeding the three mailboxes; `bm_can_send()` shall never block and shall return `BM_ERR_NOSPACE` when the queue is full; the TX interrupt (RQCP) shall refill free mailboxes and record per-mailbox TXOK, ALST and TERR outcomes. | UT-CAN-03, RN-CAN-02 |
| BM-CAN-08 | Reception shall use FIFO 0 and FIFO 1 message-pending interrupts; the ISR shall copy each frame (RIR, RDTR, RDLR, RDHR) with the filter match index into a 64-frame ring, release the FIFO slot (RFOM), and count FIFO full and overrun (FOVR) events; callbacks run from the main loop or a deferred handler (C3). | UT-CAN-03, UT-RING-01, RN-CAN-02, HIL-CAN-02, UT-CAN-06, RN-CAN-03 |
| BM-CAN-09 | The SCE interrupt shall track error warning (EWGF), error passive (EPVF) and bus-off (BOFF), with TEC, REC and the last error code (LEC) from ESR. Bus-off policy: default manual recovery with ABOM = 0: on bus-off the driver stops queuing, waits a back-off (100 ms doubling to 3.2 s), then requests init and leaves init again, which lets the controller complete the 128 x 11 recessive-bit recovery; ABOM = 1 is selectable for applications that want hardware recovery. | UT-CAN-04, HIL-CAN-03, FI-CAN-01 |
| BM-CAN-10 | A self-test shall run in silent loopback mode (BTR LBKM = 1, SILM = 1), which needs no transceiver and does not disturb the bus, sending standard and extended data and remote frames through each filter bank and checking that exactly the expected frames are received with the right filter match index. | RN-CAN-01, HIL-CAN-01 |
| BM-CAN-11 | The driver shall expose counters: frames sent and received per FIFO, TX errors, arbitration losses, FIFO overruns, error-state transitions, bus-off events and recoveries, and the current TEC, REC and LEC. | HIL-CAN-04, FI-CAN-02 |

## 6.16 Timers: PWM and input capture

| ID | Requirement | Tests |
|---|---|---|
| BM-TIM-01 | `bm_pwm_init()` shall configure TIM4 channels 1 to 4 (PD12 to PD15, AF2) in PWM mode 1 with preload enabled (OCxPE, ARPE) and generate an update event (EGR UG) before enabling the counter, so the first period uses the programmed values. | RN-TIM-01, LA-TIM-01, UT-TIM-03 |
| BM-TIM-02 | `bm_pwm_set(ch, freq_hz, duty_permille)` shall compute PSC and ARR from the 84 MHz timer clock so that the frequency error is under 0.1 percent for 1 Hz to 100 kHz, and shall update duty glitch-free through the preload register. | UT-TIM-01, HIL-TIM-01, UT-TIM-03 |
| BM-TIM-03 | `bm_ic_init()` shall configure TIM3 channel 1 (PB4, AF2) in PWM input mode: IC1 on TI1 rising, IC2 on TI1 falling, slave mode reset on TI1FP1, at a 1 MHz count rate, and shall report period and high time in microseconds through a callback. | HIL-TIM-02, UT-TIM-03 |
| BM-TIM-04 | Input capture shall detect counter overflow between edges and report `BM_ERR_RANGE` for signals slower than the 65.5 ms window, and shall count overcapture events (CCxOF). | UT-TIM-02, HIL-TIM-02, UT-TIM-03 |
| BM-TIM-05 | `bm_lsi_measure()` shall measure the LSI frequency by connecting LSI internally to TIM5 channel 4 (TIM5_OR remap, check RM0090 TIM5 option register [1]) and capturing several periods against the HSE-derived timer clock, returning the LSI frequency in Hz to within 0.5 percent. | HIL-TIM-03, UT-TIM-04 |
| BM-TIM-06 | A self-test shall loop TIM4 CH1 (PD12) to TIM3 CH1 (PB4) with a jumper and check that a 1 kHz, 25 percent PWM is measured within 0.1 percent in period and 1 us in high time. | HIL-TIM-02, LA-TIM-01 |

## 6.17 ADC with DMA: temperature sensor, Vrefint and one external channel

| ID | Requirement | Tests |
|---|---|---|
| BM-ADC-01 | ADC1 shall be clocked at PCLK2 / 4 = 21 MHz (ADC_CCR ADCPRE), inside the datasheet maximum [2]. | RN-ADC-01, UT-ADC-03 |
| BM-ADC-02 | The scan sequence shall be IN16 (temperature sensor), IN17 (Vrefint) and IN1 (PA1), with TSVREFE set in ADC_CCR, sampling time 480 cycles on IN16 and IN17 (22.9 us at 21 MHz, above the datasheet minimum sampling time for the temperature sensor [2]) and 84 cycles on IN1. | RN-ADC-01, HIL-ADC-01, UT-ADC-03 |
| BM-ADC-03 | Conversions shall be triggered by TIM8 TRGO at 100 Hz (external trigger, rising edge), with results moved by DMA2 stream 4 channel 0 in circular mode into a 3-sample buffer in SRAM1 and a TC callback per scan. | RN-ADC-01, HIL-ADC-01, UT-ADC-03, UT-ADC-04 |
| BM-ADC-04 | VDDA shall be computed from the factory Vrefint calibration value (`VREFINT_CAL`, taken at VDDA = 3.3 V) as `VDDA = 3300 mV x VREFINT_CAL / Vrefint_raw`, and the calibration address shall be taken from the DS8626 "internal reference voltage" table [2]. | UT-ADC-01, HIL-ADC-02, UT-ADC-04 |
| BM-ADC-05 | Temperature shall be computed from the two factory calibration points (`TS_CAL1` at 30 degC and `TS_CAL2` at 110 degC, both at VDDA = 3.3 V) after scaling the raw reading by VDDA / 3.3 V, with addresses taken from the DS8626 temperature sensor calibration table [2]. Sibling F4 datasheets place `TS_CAL1` at 0x1FFF7A2C; you confirm all three addresses for the F407 before coding them (milestone M6). | UT-ADC-02, HIL-ADC-02, UT-ADC-04 |
| BM-ADC-06 | The driver shall detect DMA or ADC overrun (ADC_SR OVR), stop, clear, restart the scan, and count the event. | RN-ADC-01, UT-ADC-05 |
| BM-ADC-07 | Each result shall be published with a sequence number so a consumer can detect missed scans. | RN-ADC-01, UT-ADC-04 |

## 6.18 Flash driver

| ID | Requirement | Tests |
|---|---|---|
| BM-FLASH-01 | `bm_flash_unlock()` shall write the two key values to FLASH_KEYR in sequence (0x45670123 then 0xCDEF89AB, RM0090 flash control register unlocking [1][8]) and verify that CR.LOCK cleared; `bm_flash_lock()` shall set CR.LOCK after every operation. | UT-FLASH-01, RN-FLASH-01 |
| BM-FLASH-02 | Program and erase operations shall use PSIZE = x32 (field value 10), the parallelism allowed for the 2.7 to 3.6 V supply range of the Discovery board (RM0090 program/erase parallelism table [1]); the voltage range shall be a build-time board parameter, and x64 shall be refused because it needs an external VPP supply [1][8]. | UT-FLASH-01 |
| BM-FLASH-03 | `bm_flash_erase_sector(n)` shall check BSY = 0, clear stale error flags, set SER and SNB = n, set STRT, wait for BSY = 0 with a timeout of at least the datasheet maximum erase time for that sector size [2], then check the error flags. | UT-FLASH-02, HIL-FLASH-01 |
| BM-FLASH-04 | `bm_flash_program()` shall accept only 4-byte aligned addresses and lengths, program one word at a time with PG = 1, wait for BSY = 0 per word (bounded), and read every word back for verification, returning `BM_ERR_HW` on mismatch. | UT-FLASH-02, HIL-FLASH-01 |
| BM-FLASH-05 | After each operation the driver shall check FLASH_SR for PGSERR (sequence error), PGPERR (parallelism error), PGAERR (alignment error), WRPERR (write protection) and OPERR (operation error), clear them by writing 1, and map each to a distinct error code [1]. | UT-FLASH-03, FI-FLASH-01, FI-FLASH-02 |
| BM-FLASH-06 | The driver shall refuse to erase or program any address inside the running image or inside a caller-supplied protected range list (the bootloader passes its own sectors), returning `BM_ERR_BADADDR`. | UT-FLASH-04 |
| BM-FLASH-07 | The busy-wait loops for erase and program shall run from `.ramfunc` so that the CPU keeps executing (and can refresh the IWDG) while the flash is busy, and interrupts whose handlers live in flash shall be masked during the operation. | HIL-FLASH-02 |
| BM-FLASH-08 | After an erase or program, the driver shall reset the flash data cache (and the instruction cache if the sector can contain code) by disabling it, pulsing DCRST or ICRST, and re-enabling it, so stale cached contents of the modified sector cannot be returned (RM0090 ART accelerator description [1]). | RN-FLASH-01, HIL-FLASH-01 |
| BM-FLASH-09 | `bm_flash_is_erased(addr, len)` shall check for all 0xFF bytes, and `bm_flash_crc32_hw(addr, len)` shall compute the hardware CRC over word-aligned regions for fast verification (section 6.19). | UT-FLASH-04, HIL-FLASH-01 |

## 6.19 Hardware CRC unit

| ID | Requirement | Tests |
|---|---|---|
| BM-CRC-01 | `bm_crc_hw()` shall reset the CRC unit (CRC_CR RESET), feed 32-bit words to CRC_DR, and return CRC_DR; a test shall confirm it gives 0x0376E6E7 for the ASCII bytes "123456789" padded and fed per the CRC-32/MPEG-2 definition, documenting byte order [1][38]. | HIL-CRC-01 |
| BM-CRC-02 | The host tool library shall implement the same CRC-32/MPEG-2 so the host can verify device-computed values. | UT-CRC-02 |
| BM-CRC-03 | The driver shall be guarded by a lock flag so that the CRC unit is not shared between interrupt and thread contexts without serialisation. | HIL-CRC-01 |

## 6.20 Watchdogs: IWDG and WWDG

| ID | Requirement | Tests |
|---|---|---|
| BM-WDG-01 | `bm_iwdg_start(timeout_ms)` shall write 0xCCCC to IWDG_KR (start), 0x5555 (unlock PR and RLR), set PR and RLR for the timeout using the nominal 32 kHz LSI, wait (bounded) for SR.PVU and SR.RVU to clear, then write 0xAAAA (refresh) [1]. | RN-WDG-01, HIL-WDG-01, UT-WDG-04 |
| BM-WDG-02 | Because the LSI tolerance on the F407 is wide (DS8626 LSI characteristics give roughly 17 to 47 kHz [2]), the driver shall compute the reload from the measured LSI frequency (`bm_lsi_measure()`, BM-TIM-05) when available (`bm_sup_lsi_calibrate()` measures it at boot and passes it to the IWDG and RTC drivers; a reading outside 17 to 47 kHz is refused), and the documentation shall state the timeout range for the uncalibrated case. | UT-WDG-01, HIL-WDG-01, UT-WDG-03, UT-WDG-04 |
| BM-WDG-03 | The driver shall wait for PVU and RVU to clear before entering Stop mode, because the F4 errata say these flags are not reset if Stop is entered right after a PR or RLR write, and a later wait on them would loop until the watchdog fires (erratum "RVU and PVU flags are not reset in Stop mode" [4]). | HIL-WDG-03, UT-WDG-04 |
| BM-WDG-04 | The debug build shall freeze both watchdogs when the core is halted (DBGMCU_APB1_FZ DBG_IWDG_STOP and DBG_WWDG_STOP); release builds shall not. | HIL-WDG-02, UT-WDG-06 |
| BM-WDG-05 | `bm_wwdg_start()` shall configure the WWDG with WDGTB = 3, a counter start of 0x7F and a window value, enable the early wake-up interrupt (EWI), and document the timing: tick = 4096 x 2^WDGTB / PCLK1 = 780 us at 42 MHz, so the counter goes from 0x7F to 0x3F (reset) in 64 ticks, about 49.9 ms [1]. | UT-WDG-01, FI-WDG-02, UT-WDG-05 |
| BM-WDG-06 | The WWDG EWI handler (priority 2) shall write a crash record with reason `WDG_EARLY` and the stacked PC of the interrupted code, which shows where the main loop was stuck, then let the reset happen. | FI-WDG-02, UT-WDG-05 |
| BM-WDG-07 | A supervision helper shall refresh the IWDG only when every registered checkpoint has checked in since the last refresh; repo 3 maps checkpoints to tasks. | UT-WDG-02, FI-WDG-01 |
| BM-WDG-08 | At boot, the reset cause (section 6.21) shall distinguish IWDG and WWDG resets and increment per-cause counters kept in RTC backup registers. | HIL-RST-01 |

## 6.21 Reset cause, PVD and brown-out

| ID | Requirement | Tests |
|---|---|---|
| BM-RST-01 | At boot `bm_reset_cause()` shall read RCC_CSR (LPWRRSTF, WWDGRSTF, IWDGRSTF, SFTRSTF, PORRSTF, PINRSTF, BORRSTF), resolve one primary cause in a documented priority order (POR/BOR first, then watchdogs, low-power, software, pin), keep the raw value, then clear the flags with RMVF [1]. | UT-RST-01, HIL-RST-01 |
| BM-RST-02 | A software reset requested by firmware shall write a reason code to RTC backup register BKP4R before `NVIC_SystemReset()`, so `SFTRSTF` can be refined into "crash", "assert", "requested by host" or "main returned". | HIL-RST-02 |
| BM-RST-03 | The PVD shall be enabled at boot at PLS = 101 (RM0090 section 5.4.1, PWR_CR PLS table: 2.7 V nominal; DS8626 Table 19: 2.84 V falling typical; the spec's "2.9 V nominal" is PLS = 111, rejected as too close to the supply, see docs/hw/ds8626-values.md) with EXTI line 16 on the falling supply edge, and its handler shall set a flag, flush the log ring and stop new flash operations (`bm_sup_pvd_enable()`). | FI-PWR-01, UT-PWR-03 |
| BM-RST-04 | The BOR level option byte shall be read and reported in GET_INFO; setting it is repo 2's decision (option bytes belong to the bootloader), and this spec recommends BOR level 3 or 2 so the core never runs below the flash programming voltage. | HIL-DIAG-01 |
| BM-RST-05 | The reset cause, raw RCC_CSR and per-cause counters shall appear in GET_INFO and in the first log line of every boot. | HIL-RST-01, HIL-DIAG-01 |

## 6.22 RTC, backup registers and backup SRAM

| ID | Requirement | Tests |
|---|---|---|
| BM-RTC-01 | Backup domain access shall follow: enable the PWR clock, set PWR_CR DBP, then perform a dummy read of PWR_CR before the first backup-domain write, because the F4 errata describe a delay between setting DBP and the protection being lifted (erratum "Possible delay in backup domain protection disabling/enabling after programming the DBP bit" [4]). | HIL-RTC-01, UT-RTC-04 |
| BM-RTC-02 | The RTC clock source shall be LSE when a crystal is fitted and detected (LSERDY within 2 s), otherwise LSI; the selection shall be reported, and with LSI the prescalers shall be set from the measured LSI frequency (BM-TIM-05) so that the 1 Hz calendar tick is correct to within 0.5 percent at the time of calibration. | HIL-RTC-02, UT-RTC-03, UT-RTC-04 |
| BM-RTC-03 | RTC initialisation shall unlock the write protection (RTC_WPR keys 0xCA then 0x53), enter init mode (ISR INIT = 1, wait INITF), program PRER (PREDIV_A = 127 and PREDIV_S = 255 for LSE; PREDIV_S from the measured LSI otherwise), program time, date and 24-hour format, leave init mode and re-lock [1]. | RN-RTC-01, HIL-RTC-01, UT-RTC-04 |
| BM-RTC-04 | Calendar reads shall read SSR and TR then DR (reading the time register locks the shadow date until DR is read), and after waking from Stop or Standby the driver shall clear RSF and wait for it to be set again (bounded) before reading, so stale shadow registers are not returned [1]. | UT-RTC-01, HIL-PWR-02, UT-RTC-05 |
| BM-RTC-05 | Because the F4 errata report that calendar registers are not locked properly in some read sequences ("RTC calendar registers are not locked properly" [4]), the driver shall read the calendar twice and accept it only when two consecutive reads match. | UT-RTC-01, UT-RTC-05 |
| BM-RTC-06 | The wake-up timer shall be programmable from 1 s to 18 hours (WUCKSEL = ck_spre, WUTR) and shall raise EXTI line 22 for Stop-mode wake-up; alarm A shall use EXTI line 17 [1]. | RN-RTC-01, HIL-PWR-02, UT-RTC-06 |
| BM-RTC-07 | Backup SRAM shall be enabled (RCC_AHB1ENR BKPSRAMEN) and its retention in Standby and VBAT mode turned on with PWR_CSR BRE, waiting (bounded) for BRR [1]. | HIL-RTC-03, UT-RTC-07 |
| BM-RTC-08 | The backup SRAM map in section 5.4 shall be declared in one header shared with repos 2 and 3, each area starting with a magic, version and CRC so that an uninitialised area (random contents after the first power-up) is detected and cleared. | UT-RTC-02, HIL-RTC-03, UT-RTC-07 |

## 6.23 Low-power modes: Sleep, Stop and Standby

| ID | Requirement | Tests |
|---|---|---|
| BM-PWR-01 | `bm_pwr_sleep()` shall enter Sleep with WFI (SLEEPDEEP = 0) and support sleep-on-exit as an option. | RN-PWR-01, HIL-PWR-01 |
| BM-PWR-02 | Before Stop the caller shall flush the UART (`bm_uart_flush()`); `bm_pwr_stop()` shall set SLEEPDEEP = 1, PDDS = 0, LPDS = 1 (low-power regulator) and FPDS = 1 (flash power-down) as options, clear pending wake-up flags of the enabled sources, execute WFI, and on wake call `bm_clock_restore_after_stop()`; the caller then resynchronises the RTC shadow registers (`bm_rtc_resync()`) [1][10]. | HIL-PWR-02 |
| BM-PWR-03 | Stop-mode wake sources shall include the RTC wake-up timer (EXTI 22), the accelerometer motion interrupt (EXTI 1 on PE1) a UART RX line edge configured as an EXTI interrupt before entry (EXTI 3 on PA3), and optionally the CAN1 RX line (EXTI 0 on PD0, lent by the accelerometer INT1 on PE0 for the Stop and given back with its callback before interrupts run); a pin source already at its active level when armed shall be reported at once. | HIL-PWR-03, UT-PWR-04, RN-PWR-02, RN-PWR-03, UT-PWR-05, UT-PWR-06, RN-PWR-04, UT-PWR-07 |
| BM-PWR-04 | `bm_pwr_standby()` shall disable all wake sources, clear WUF (PWR_CR CWUF) and the RTC flags, re-enable the chosen sources (WKUP pin PA0 through PWR_CSR EWUP, RTC wake-up or alarm), set SLEEPDEEP = 1 and PDDS = 1, and execute WFI. This order is the errata workaround for multiple wake-up sources (erratum "Wakeup sequence from Standby mode when using more than one wakeup source" [4]). | UT-PWR-01, HIL-PWR-04 |
| BM-PWR-05 | At boot the driver shall detect a wake from Standby through PWR_CSR SBF, clear it with CSBF, and report it as the reset cause `STANDBY_WAKE`. | HIL-PWR-04 |
| BM-PWR-06 | Before low-power entry the BSP shall put unused pins in analog mode and gate unused peripheral clocks; release builds shall clear DBGMCU_CR DBG_SLEEP, DBG_STOP and DBG_STANDBY, because debug support keeps clocks running in low-power modes and distorts current measurements [1]. | HIL-PWR-01 |
| BM-PWR-07 | The current in Run (168 MHz, idle loop), Sleep, Stop (each regulator and flash option) and Standby (with and without backup SRAM retention, with the RTC running) shall be measured on JP1 [5] and tabulated against the DS8626 typical values [2] in `docs/power/measurements.md`, with the measurement method, meter range and ambient temperature. | HIL-PWR-05 |
| BM-PWR-08 | Wake-up latency from Stop (EXTI edge to first instruction after WFI, and to clocks restored) shall be measured with a trace pin and the logic analyzer for both FPDS settings. | LA-PWR-01 |

## 6.24 MPU configuration

| ID | Requirement | Tests |
|---|---|---|
| BM-MPU-01 | `bm_mpu_init()` shall program the regions in the table below, set PRIVDEFENA = 1 (privileged default map for everything not covered) and HFNMIENA = 0, enable MemManage in SHCSR, and execute `DSB` and `ISB` after enabling [6][7]. | UT-MPU-01, RN-MPU-01 |
| BM-MPU-02 | SRAM1, SRAM2 and CCM shall be execute-never, except the 1 KB `.ramfunc` region, which shall be read-only and executable after the startup copy. | FI-MPU-02, HIL-MPU-01 |
| BM-MPU-03 | A 256-byte no-access region shall cover the stack guard (section 6.3); it shall have the highest region number so it overrides the CCM region that contains it. | FI-MPU-01 |
| BM-MPU-04 | A no-access region shall cover 0x00000000 to 0x000003FF (the boot alias of flash) so a NULL pointer read faults instead of silently returning vector table contents; this works because VTOR points at 0x08000000 and the core fetches vectors through VTOR [7] (approach shown in lab `21-gap-cortex-m-protection-and-cores/01-mpu`). | FI-MPU-03 |
| BM-MPU-05 | The MemManage handler shall report IACCVIOL, DACCVIOL, MUNSTKERR, MSTKERR and MLSPERR and the MMFAR value when MMARVALID is set, and distinguish a guard hit from other violations by comparing MMFAR with the guard bounds [28][30]. | FI-MPU-01, FI-MPU-02, FI-MPU-03 |
| BM-MPU-06 | An API shall let repo 3 reprogram the guard region per task on context switch (region number and base passed in), keeping the other regions fixed. | UT-MPU-01 |

## 6.25 Fault handlers and crash records

| ID | Requirement | Tests |
|---|---|---|
| BM-FLT-01 | HardFault, MemManage, BusFault, UsageFault and NMI shall enter through an assembly stub that tests EXC_RETURN bit 2 to select MSP or PSP as the stacked frame pointer and passes it, together with EXC_RETURN, to a C handler [28]. | RN-FLT-01, FI-FLT-01 |
| BM-FLT-02 | The stub shall validate the frame pointer (inside CCM or SRAM and leaving room for a full frame); if it is invalid (stack overflow, corrupted SP), the stub shall switch MSP to `__fault_stack_top` before calling C and record `FRAME_INVALID`. | FI-FLT-08 |
| BM-FLT-03 | The C handler shall detect an extended (FPU) frame from EXC_RETURN bit 4 being 0 and read the stacked registers at the right offsets [7]. | UT-FLT-02, FI-FLT-05 |
| BM-FLT-04 | The handler shall capture r0 to r3, r12, LR, PC and xPSR from the frame; EXC_RETURN, MSP, PSP, CONTROL; CFSR, HFSR, MMFAR (only if MMARVALID), BFAR (only if BFARVALID), AFSR, SHCSR; ICSR VECTACTIVE; uptime; boot counter; the first 20 bytes of the GNU build ID; and up to 256 bytes of stack starting at the frame pointer, clipped to the valid RAM region [28][33]. | UT-FLT-01, HIL-FLT-01 |
| BM-FLT-05 | The handler shall decode the CFSR into named bits (IACCVIOL, DACCVIOL, MUNSTKERR, MSTKERR, MLSPERR, MMARVALID, IBUSERR, PRECISERR, IMPRECISERR, UNSTKERR, STKERR, LSPERR, BFARVALID, UNDEFINSTR, INVSTATE, INVPC, NOCP, UNALIGNED, DIVBYZERO) and HFSR (VECTTBL, FORCED, DEBUGEVT) in the record's reason field and in the host decoder [6][28]. | UT-FLT-03, FI-FLT-01, FI-FLT-02, FI-FLT-04 |
| BM-FLT-06 | The record (`bm_crash_record_v1`, below) shall be written to the backup SRAM crash area with a CRC-32, then the handler shall attempt a polled UART dump (`bm_uart_panic_write`) of a one-line summary, then reset with `NVIC_SystemReset()` (AIRCR SYSRESETREQ with VECTKEY). | RN-FLT-02, HIL-FLT-01 |
| BM-FLT-07 | If a debugger is attached (CoreDebug DHCSR C_DEBUGEN = 1), the handler shall execute `BKPT` after saving the record, so you stop at the fault in GDB; without a debugger it shall never execute `BKPT`, because a BKPT with no debugger escalates to HardFault [7]. | HIL-FLT-02 |
| BM-FLT-08 | On the next boot, `bm_diag_init()` shall validate the backup SRAM record (magic, version, CRC), copy it into the next free slot of the flash crash ring (section 6.18), and only once it is stored mark the backup copy consumed, increment the crash counter and log a summary line; if the store fails the record stays in backup SRAM for the next boot. When the ring is full, the newest 8 valid records shall be copied to RAM, the sector erased from normal context, the 8 written back first and the new record stored after them, so the oldest records are dropped. A power cut between the erase and the end of the rewrite may lose kept records but shall leave every committed slot valid (commit word written last). | HIL-FLT-03, UT-FLT-01, UT-FLT-04, FI-FLT-09 |
| BM-FLT-09 | `tools/crashdecode.py` shall read a record (from GET_CRASH over the protocol, from a raw dump, or from repo 3's UDS DID via repo 4), find the ELF whose build ID matches in a local artifacts directory, run `arm-none-eabi-addr2line -f -i -e <elf>` on PC and LR, and attempt an unwind of return addresses found in the stack snapshot (candidate addresses inside `.text`, labelled heuristic). | UT-FLT-04, HIL-FLT-04 |
| BM-FLT-10 | A debug build option shall set ACTLR DISDEFWBUF to make imprecise bus faults precise for diagnosis, documented as costing performance [28]. | FI-FLT-03 |
| BM-FLT-11 | DIV_0_TRP shall be enabled in CCR so integer division by zero faults instead of returning 0; UNALIGN_TRP shall be enabled in debug builds only. | FI-FLT-04 |

## 6.26 Assert strategy

| ID | Requirement | Tests |
|---|---|---|
| BM-AST-01 | `BM_ASSERT(expr)` shall be enabled in debug and release builds; when it fails it shall capture the PC (inline assembly), the caller's LR (`__builtin_return_address(0)`) and `__LINE__`, without storing file-name strings [29]. | UT-AST-01, HIL-AST-01 |
| BM-AST-02 | A failed assert shall write a crash record with reason `ASSERT` (section 6.25) and reset, and shall stop at `BKPT` first only if a debugger is attached (BM-FLT-07). | HIL-AST-01, FI-FLT-06 |
| BM-AST-03 | Asserts shall be used for programmer errors (invalid arguments from internal callers, impossible states, broken invariants) and never for conditions that can happen in the field (a NACK, a CRC failure, a full queue), which return `bm_err_t` [29]. | SA-AST-01 |
| BM-AST-04 | `BM_STATIC_ASSERT` (C11 `_Static_assert`) shall check every register struct offset, every protocol struct size and every linker-visible size assumption at compile time. | BLD-SVD-01, BLD-WARN-01 |
| BM-AST-05 | Expressions inside `BM_ASSERT` shall have no side effects; a clang-tidy check (`bugprone-assert-side-effect`, configured for the macro name) shall enforce it. | SA-TIDY-01 |

## 6.27 Tokenized logging

| ID | Requirement | Tests |
|---|---|---|
| BM-LOG-01 | `BM_LOG(level, "fmt", args...)` shall place the format string, file name, line and level in a non-allocated ELF section `.logfmt` and send only a token (the string's offset in that section) plus the arguments [36]. | UT-LOG-01, BLD-MAP-01 |
| BM-LOG-02 | Arguments shall be encoded as zig-zag varints for integers and length-prefixed bytes for strings (`%s` copies at most 32 bytes); floats are not supported in logs (integers in fixed units instead). | UT-LOG-02 |
| BM-LOG-03 | Log records shall be sent as LOG frames (type 0x04) over the protocol and also appended to a ring in the backup SRAM log area, so the last 2 KB of logs before a crash are replayed after reset. | HIL-LOG-01 |
| BM-LOG-04 | The host decoder shall rebuild text from the ELF's `.logfmt` section matched by build ID, and shall print "unknown token" rather than wrong text if the build ID does not match. | UT-LOG-03, RN-LOG-01 |
| BM-LOG-05 | A compile-time level filter shall remove calls below the configured level entirely; a run-time level per module shall be adjustable over the protocol. | UT-LOG-01 |
| BM-LOG-06 | Logging from interrupt context shall be allowed and non-blocking; when the TX ring is full, records are dropped and counted, never waited for. | RN-LOG-01, HIL-LOG-02 |
| BM-LOG-07 | An ITM/SWO channel option shall emit the same records on stimulus port 1 for debugging without the UART. | HIL-LOG-03 |

## 6.28 FPU and lazy stacking

| ID | Requirement | Tests |
|---|---|---|
| BM-FPU-01 | The FPU shall be enabled in `Reset_Handler` before any floating-point instruction (BM-STA-03). | RN-BOOT-01, FI-FLT-05 |
| BM-FPU-02 | FPCCR ASPEN and LSPEN shall stay set (automatic, lazy state preservation), and the documentation shall explain that an interrupt using no FPU instructions does not pay for saving S0 to S15 [6][7]. | HIL-FPU-01 |
| BM-FPU-03 | HIL-FPU-01 shall measure interrupt entry latency (event to first ISR instruction, using a trace pin and the DWT) in three cases: no FPU context active, FPU context active with an ISR that uses no FPU, and FPU context active with an ISR that uses the FPU, and record the cycle counts. | HIL-FPU-01 |
| BM-FPU-04 | The build shall use `-Wdouble-promotion` and the code shall use `float` literals (`1.0f`), because the FPU is single precision and `double` operations fall back to software emulation. | BLD-WARN-01 |

## 6.29 Diagnostics counters and the test agent

| ID | Requirement | Tests |
|---|---|---|
| BM-DIAG-01 | Every driver shall keep error counters in a `bm_stats_t` structure exposed through STATS (type 0x22), including at least the counters listed in each driver section. | HIL-DIAG-01 |
| BM-DIAG-02 | The `test_agent` app shall implement every non-release command in section 6.10 and the TEST_RUN on-target tests, and shall respond to PING within 10 ms while idle. | RN-PROTO-01, HIL-PROTO-01 |
| BM-DIAG-03 | GET_INFO shall report version, build ID, silicon revision, reset cause, raw RCC_CSR, clock status (HSE or degraded HSI), accelerometer type, RTC clock source and crash count. | HIL-DIAG-01 |

## 7.1 Strategy

| ID | Requirement | Tests |
|---|---|---|
| BM-STD-01 | All firmware C sources shall pass cppcheck with the MISRA C:2012 addon for the rule subset in `docs/CODING_STANDARD.md`, with every deviation recorded with a justification [46]. | SA-CPPC-01 |
| BM-STD-02 | All sources shall be formatted by clang-format with the committed `.clang-format`; CI fails on any diff. | SA-FMT-01 |
| BM-STD-03 | The include-dependency rule of section 5.2 shall be checked by a script in CI. | SA-LAYER-01 |
| BM-STD-04 | Host tests shall reach at least 95 percent line and 85 percent branch coverage for `services/proto`, `services/ring`, CRC, COBS, BME280 compensation and the CAN timing calculator, and at least 75 percent line coverage for drivers tested through register fakes (gcovr). | SA-COV-01 |
| BM-STD-05 | Host tests shall run clean under AddressSanitizer and UndefinedBehaviorSanitizer. | SA-SAN-01 |
