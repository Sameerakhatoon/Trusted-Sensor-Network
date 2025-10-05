<!-- SPDX-License-Identifier: Apache-2.0 -->
# Hardware-in-the-loop tests

Status: written, pending hardware. Every test here is skipped with the reason
"pending hardware" unless `BM_HIL=1` is set, so CI (`python3 -m pytest
tests/hil -q -rs`) collects them all and runs none.

The suite holds one test function per ID in spec sections 7.4 (HIL-BOOT-01 to
HIL-DIAG-01), 7.5 (every LA capture) and 7.6 (every FI test). Each docstring
gives the requirement IDs, the bench setup, the numbered procedure, the
expected values and the pass criterion. The body runs the automated part
through `bmtool`; manual steps prompt the operator.

## Bench TEST_RUN commands

The suite's bench commands are served by `apps/test_agent/bench_cmds.c`
(ids in `bench_cmds.h`, mirrored in `tools/bmtool/bmtool/protocol.py` `TR`;
`tests/host/check_tr_table.py` keeps the two in step and checks that every
name a test here passes to `Board.tr()` is in `TR`). Each entry gives the
arguments after the TEST_RUN id byte and the reply body after the status
byte; all integers are little-endian. Every command takes exactly the
arguments listed: any other length answers BM_ERR_BADARG with an empty
reply. `tests/host/test_bench_cmds.c` runs every command on the register
fakes.

| Id | TEST_RUN name | Arguments | Reply | Used by |
|---|---|---|---|---|
| 29 | `boot_trace` | enable (1) | none; on the next boot TP0 (PE7) goes high on the first instruction of `main()` (flag kept in a backup register) | HIL-BOOT-01 |
| 30 | `mco1` | enable (1) | none; PA8 as MCO1 = HSE / 5 through `bm_clock_mco1_hse_div5()` | HIL-CLK-01, LA-CLK-01 |
| 31 | `gpio_toggle_stress` | toggles (4) | main toggles (4), ISR toggles (4), read-back mismatches (4); main toggles TP0 and a timer ISR toggles TP1, both through BSRR | HIL-GPIO-01 |
| 32 | `gpio_lock_probe` | none | PE10 MODER word before (4) and after (4) an attempt to change it after `gpio_lock` | HIL-GPIO-01 |
| 33 | `gpio_reconfig_leds` | cycles (4) | none; PD12 to PD15 input, 100 us, then output with alternating preset levels through `bm_gpio_config()` | LA-GPIO-01 |
| 34 | `exti_loop_count` | frequency Hz (4), duration ms (4) | callbacks (4), TIM4 periods (4), PR-still-set count (4); TIM4 CH1 on PD12 looped to PB4, EXTI 4 moved from PE4 to PB4 | HIL-IRQ-01 |
| 35 | `irq_latency` | events (4), mode (1): 0 idle, 1 BASEPRI section in main, 2 PRIMASK section | min (4), max (4) latency in core cycles, from the TIM4 counter read in the handler (see notes); TP0 set on EXTI 4 entry, cleared before return | HIL-IRQ-02, LA-IRQ-01 |
| 36 | `time_pulse` | period ms (4), pulses (4) | none; TP1 rises each period of the image's time base (SysTick or TIM2) | HIL-TIME-01 |
| 37 | `delay_pulse` | microseconds (4), repetitions (4) | none; TP1 high around each `bm_delay_us()` call | HIL-TIME-02, LA-TIME-01 |
| 38 | `dma_m2m_64k` | none | intact (1), CRC of the destination (4), CPU CRC of the source (4), CPU iterations during the DMA (4); 64 KB from flash to SRAM1 | HIL-DMA-01 |
| 39 | `dma_teif` | none | TEIF seen (1), EN after (1), stream error counter increment (4), driver status (1); stream started with a reserved peripheral address | HIL-DMA-01, FI-DMA-01 |
| 40 | `uart_set_baud` | baud (4) | none; reply sent at the old rate, then USART2 switches | HIL-UART-01, LA-UART-01 |
| 41 | `uart_echo` | bytes (4) | none; after the reply, raw echo of that many bytes, then back to the framed protocol | HIL-UART-01 |
| 42 | `uart_rx_latency` | reset (1) | deliveries by IDLE (4), half transfer (4), transfer complete (4), 1 ms poll (4); worst byte age at delivery in us (4) | HIL-UART-02 |
| 43 | `log_ring_tear` | none | none; writes a record header with no body at the backup SRAM ring head | HIL-LOG-01 |
| 44 | `log_text_vs_token` | lines (4) | tokenized bytes (4), text bytes (4), dropped (4) | HIL-LOG-02 |
| 45 | `log_swo` | enable (1) | none; every log record also on ITM stimulus port 1, COBS-framed, 0x00-delimited | HIL-LOG-03 |
| 46 | `i2c_speed` | 0 = 400 kHz, 1 = 88 kHz (1) | none; re-initialises I2C1 | HIL-I2C-01, LA-I2C-02 |
| 47 | `i2c_soak` | transfers (4), address (1) | done (4), failed (4); BME280 burst reads 0xF7..0xFE back to back | HIL-I2C-02 |
| 48 | `bme_stream` | enable (1) | none; continuous BME280 burst reads until the next reset | LA-I2C-02, FI-I2C-01 |
| 49 | `bme_cycles` | none | min and max DWT cycles for temperature, pressure, humidity compensation (6 x 4) | HIL-BME-02 |
| 50 | `can_bitrate` | bit rate (4) | none; re-initialises CAN1 at that rate, normal mode | FI-CAN-01 |
| 51 | `can_esr` | none | CAN1 ESR raw (4) | FI-CAN-02 |
| 52 | `can_reinit` | PD0 pull-up enable (1) | none; status is the `bm_can_init()` result | FI-CAN-03 |
| 53 | `ic_status` | none | last input-capture result code (1, signed), overcapture count (4) | HIL-TIM-02 |
| 54 | `crc_busy` | none | ISR status (1, signed), main CRC of "123456789" (4) | HIL-CRC-01 |
| 55 | `flash_inject` | kind (1): 1 PG with SER set, 2 odd address, 3 wrong PSIZE | driver status (1, signed), FLASH_SR after the clear (4); sector 11 only | FI-FLASH-01, FI-FLASH-02 |
| 56 | `iwdg_timeout_trace` | timeout ms (4), use measured LSI (1) | none; TP2 pulse at every refresh, 5 refreshes, then stop | HIL-WDG-01 |
| 57 | `iwdg_reload_stop` | cycles (4) | cycles done (4); IWDG at 4 s, new RLR then Stop with RTC wake 1 s, each cycle | HIL-WDG-03 |
| 58 | `sup_breadcrumb` | none | registered checkpoint mask (4), checked-in mask at the last refresh attempt (4), kept across the reset | FI-WDG-01 |
| 59 | `rtc_lock_check` | none | INITF (1), TR before (4), value written (4), TR after an unkeyed write (4) | HIL-RTC-01 |
| 60 | `rtc_config` | source (1): 1 LSE, 2 LSI; calibrate from measured LSI (1) | none | HIL-RTC-02 |
| 61 | `bkpsram_pattern` | op (1): 1 write, 2 check, 3 BRE on, 4 BRE off | op 2: words matching (4), words checked (4) | HIL-RTC-03, HIL-PWR-05 |
| 62 | `pwr_audit` | none | MODER of ports A to I (9 x 4), AHB1ENR, APB1ENR, APB2ENR (3 x 4), DBGMCU_CR (4) | HIL-PWR-01 |
| 63 | `run_hold` | seconds (4) | none; busy loop at 168 MHz, no WFI | HIL-PWR-01, HIL-PWR-05 |
| 64 | `sleep_hold` | seconds (4) | none; Sleep (WFI) woken only by the 1 ms tick | HIL-PWR-01, HIL-PWR-05 |
| 65 | `stop_hold` | LPDS (1), FPDS (1), seconds (4, 0 = no RTC, UART edge wakes), trace (1) | wake source (1); with trace, TP2 high before WFI and low after, TP3 pulse when clocks are restored | HIL-PWR-05, LA-PWR-01 |
| 66 | `fpu_latency` | none | min and max cycles for no FPU context, FPU context with a non-FPU ISR, FPU context with an FPU ISR (6 x 4), cycles to the end of the first FPU instruction (4), FPCCR (4) | HIL-FPU-01 |

HIL-PWR-01 also needs DBGMCU_CR in a release image, where test commands are
compiled out: GET_INFO now ends with a `dbgmcu_cr` field (4 bytes, appended,
so older readers still parse the reply; the layout version stays 1), and
`bmtool` `info()` returns it as `dbgmcu_cr` when the reply carries it.

### How the commands measure, where the row leaves room

- `boot_trace` keeps its flag in BKP9R (marker 0xBE in the top byte, so a
  value left by other firmware is ignored). The first statement of
  `main()` drives TP0 high; the clock tree is already up by then
  (`Reset_Handler` runs `bm_clock_init()`).
- `irq_latency` and `fpu_latency` time the interrupt from the timer that
  raised it: the handler reads the counter (TIM4 for the PD12 edge, TIM14
  for `fpu_latency`) and converts it to core cycles (2 cycles per count at
  PSC 0). The cycle counter cannot timestamp a hardware edge, so it is used
  only for the time to the end of the first FPU instruction. Both numbers
  include the driver's dispatch before the callback, a constant offset.
  `irq_latency` runs main in 20 us sections: plain, under BASEPRI level 5,
  or under PRIMASK.
- `uart_rx_latency` counts receive passes that delivered bytes. The half
  transfer interrupt only marks a buffer boundary and never delivers, so
  its count stays 0 in circular mode. The age is measured from the
  previous receive pass, which the 1 ms poll keeps at most a tick earlier:
  an upper bound on how long a byte waited.
- `uart_set_baud` checks the rate (BRR error within 2 percent), replies,
  and switches in the main loop once the reply has left.
- `log_text_vs_token` emits three representative lines (two integers; a
  hex value and an integer; a string and an integer) in turn, paced so the
  TX ring never overflows; the byte counts are the UART's TX counters for
  each phase, after a flush.
- `bme_stream` reads in the main loop, up to four bursts per millisecond,
  so the protocol is still served; `bme_stream 0` stops it.
- `crc_busy` repeats the main calculation while a 100 kHz TIM14 interrupt
  tries the unit, until one attempt finds it locked (at most 1 s).
- `flash_inject 2` writes a word at an odd address that crosses a 128-bit
  row of sector 11, with UNALIGN_TRP cleared for that one store (debug
  images trap unaligned accesses). How the bus splits that store decides
  whether FLASH_SR shows PGAERR, PGPERR or both; the test records it.
- `iwdg_timeout_trace` stops the main loop's supervision check-in, starts
  the IWDG, refreshes five times half a timeout apart (TP2 high for 10 us
  at each), then lets it expire.
- `iwdg_reload_stop` writes the new reload with `bm_iwdg_reload()` (no wait)
  and enters Stop through the path that waits for PVU and RVU.
- `sup_breadcrumb` reads BKP8R, which `bm_sup_poll()` writes when it
  refuses a refresh (registered checkpoints in the high half, checked-in
  ones in the low half).
- `rtc_config` to another clock source needs a backup domain reset; the
  driver keeps the 20 backup registers and the time across it.
- `bkpsram_pattern` uses the repo 1 test area at backup SRAM 0x400 to
  0x4FF, after the crash record (`bm_bkp_map.h`).
- `stop_hold` with 0 seconds asks for the UART wake source: `bm_pwr_stop`
  routes PA3 to EXTI 3 (falling edge) for each Stop and releases it after
  the wake (BM-PWR-03), so the first start bit wakes the core.
- `run_hold`, `sleep_hold` and `stop_hold` accept at most 3600 s.

### Name table mismatches found while writing the suite (fixed)

- `bmtool` `TR` listed `pwm` (16), `adc_scan` (17), `sleep` (19), `stop`
  (23) and `i2c_stuck` (24), which the firmware does not serve. They are
  gone from `TR`; the suite uses the dedicated frames (PWM_SET, ADC_READ,
  LOWPOWER, GPIO_SET on PE11) and no test calls those names. Ids 16, 17,
  23 and 24 stay unused.
- Id 19 is now `mpu_regions_ext` in `TR`, as `BM_TR_MPU_REGIONS_EXT` in
  `apps/test_agent/periph_cmds.h` (it still answers UNSUPPORTED).

## Required parts

From spec section 4.1: STM32F407G-DISC1 (record the MB997 revision), BME280
module (chip ID 0x60), two SN65HVD230 modules, CP2102 USB-UART (3.3 V), an
8-channel 24 MS/s fx2lafw logic analyzer, a multimeter with a uA range (or a
uCurrent-style shunt amplifier), a 10 kohm trimmer, two 120 ohm resistors, a
330 ohm resistor, 1 kohm and 100 ohm resistors for FI-CLK-01, Dupont wires
and a twisted pair. For CAN and FI-I2C-03: a second node (STM32F407G-DISC1 or
Nucleo-F446RE running test_agent) with its own CP2102. Optional: a
32.768 kHz crystal and capacitors (LSE), a bench supply (FI-PWR-01).

Host: OpenOCD, sigrok-cli with the fx2lafw firmware, `arm-none-eabi-addr2line`,
Python 3 with pytest, pyserial and pyelftools (`tools/requirements.txt`).

## Wiring summary (spec section 4.4)

| From | To | Notes |
|---|---|---|
| CP2102 TXD | PA3 (USART2_RX) | |
| CP2102 RXD | PA2 (USART2_TX) | |
| CP2102 GND | GND | |
| BME280 VIN, GND | 3V, GND | |
| BME280 SCL, SDA | PB6, PB9 | shared with the CS43L22 (reset on PD4) |
| BME280 SDO, CSB | GND, 3V | address 0x76, I2C mode |
| SN65HVD230 D, R | PD1 (CAN1_TX), PD0 (CAN1_RX) | Rs to GND (high-speed mode), 3V3 and GND from the board |
| CANH, CANL | far node, twisted pair | 120 ohm at each end, about 60 ohm measured with power off |
| Potentiometer | ends to 3V and GND, wiper to PA1 | |
| Self-test jumper | PD12 to PB4 | TIM4 CH1 to TIM3 CH1 |
| Stuck-bus fixture | PE11 through 330 ohm to PB9 | |
| Meter | in place of JP1 | IDD of the MCU |

Logic analyzer, default: D0 PA2, D1 PA3, D2 PB6, D3 PB9, D4 PA5, D5 PA7,
D6 PD1, D7 PD0, ground to GND. Timing captures move D4 to D7 to the trace
pins TP0 to TP3 (PE7 to PE10). Several tests use other assignments (PA8,
PD12, PB4, NRST); each docstring and `captures/README.md` say which.

## Running on the bench

```
cmake --preset fw-debug && cmake --build build/fw-debug
export BM_HIL=1 BM_PORT=/dev/ttyUSB0
python3 -m pytest tests/hil -rs                      # everything
python3 -m pytest tests/hil -m "hil and not can2"    # one board
python3 -m pytest tests/hil -k hil_clk_01            # one test
python3 -m pytest tests/hil -m "not power and not fi"
```

The `board` fixture flashes the image once per session with OpenOCD
(`board/stm32f4discovery.cfg`), asks the operator to power-cycle the board
(flashing leaves DHCSR.C_DEBUGEN set, which makes the fault handler stop at
BKPT), opens the CP2102 port, resets the board with the RESET command and
waits for the banner. Tests that start the IWDG, or attach a debugger, end
with another power-cycle prompt. Manual steps print `[OPERATOR]` prompts on
the terminal; answer them there (pytest's capture is suspended for them).

From WSL, pass the USB devices through with `usbipd` (CP2102, ST-LINK and the
analyzer) before running.

### Markers

| Marker | Meaning |
|---|---|
| `hil` | every test in this folder (added automatically) |
| `la` | needs the logic analyzer |
| `fi` | fault injection; excluded from the per-test crash check that feeds HIL-MPU-01 |
| `power` | meter or bench-supply readings |
| `can2` | needs the second node on BM_PORT_PEER |
| `image(name)` | flashes another firmware image for this test (`benchlib.IMAGES`) |

### Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `BM_HIL` | unset | `1` runs the suite; anything else skips every test ("pending hardware") |
| `BM_PORT` | none | CP2102 port of the node (any pyserial URL) |
| `BM_PORT_PEER` | none | CP2102 port of the second node |
| `BM_STLINK_SERIAL`, `BM_STLINK_SERIAL_PEER` | none | ST-LINK serial numbers when two are plugged in (`adapter serial`) |
| `BM_ELF` | `build/fw-debug/apps/test_agent.elf` | node image |
| `BM_ELF_PEER` | as `BM_ELF` | peer image |
| `BM_ELF_RELEASE` | `build/fw-release/apps/test_agent.elf` | release image (HIL-WDG-02, HIL-PWR-01) |
| `BM_ELF_TIM2` | `build/fw-tim2/apps/test_agent.elf` | TIM2 time base (HIL-TIME-01) |
| `BM_ELF_NODEBUG` | `build/fw-nodebug/apps/test_agent.elf` | `BM_DEBUG_FEATURES=OFF` (FI-FLT-03) |
| `BM_ELF_SPI_SLOW` | `build/fw-spi-slow/apps/test_agent.elf` | `BM_SPI_SLOW=ON` (HIL-SPI-01, LA-SPI-01) |
| `BM_ELF_MAIN_RETURN` | `build/fw-debug/apps/main_return.elf` | HIL-RST-02 |
| `BM_NO_FLASH` | unset | `1` skips flashing (the image is already on the board) |
| `BM_POWER_CYCLE_AFTER_FLASH` | `1` | `0` skips the power-cycle prompt after flashing |
| `BM_OPENOCD`, `BM_OPENOCD_CFG`, `BM_OPENOCD_TCL_PORT` | `openocd`, `board/stm32f4discovery.cfg`, `6666` | OpenOCD |
| `BM_LA_DRIVER`, `BM_LA_CONN` | `fx2lafw`, none | sigrok driver and connection |
| `BM_SAVE_CAPTURES` | `1` | copy LA captures into `captures/<id>/` |
| `BM_HIL_LOGDIR` | `tests/hil/logs/<date>-<git describe>` | log folder |
| `BM_OPERATOR_AUTO` | unset | `1` skips every test step that needs a person |
| `BM_AMBIENT_C`, `BM_ALTITUDE_M` | ask | ambient temperature, bench altitude |
| `BM_METER_METHOD` | `DMM in series with JP1 (IDD)` | method recorded with each reading |
| `BM_CAN_GAP_US` | `475` | frame gap for the 80 percent load in HIL-CAN-02 |
| `BM_LSE_FITTED` | unset | `1` runs the LSE case of HIL-RTC-02 |
| `BM_BENCH_SUPPLY` | unset | `1` runs FI-PWR-01 |

Images not built by the default presets (`fw-nodebug`, `fw-spi-slow`) are
configured by hand, for example
`cmake -B build/fw-spi-slow --preset fw-debug -DBM_SPI_SLOW=ON`.

## Logs

Each run writes `tests/hil/logs/<date>-<git describe>/`:

- `junit.xml`: the pytest result, with each recorded measurement as a
  property;
- `measurements.csv`: one JSON object per line (test, name, value, unit,
  meter range, method, ambient temperature where relevant);
- one folder per test with `transcript-<board>.txt` (timestamped TX and RX
  bytes), `frames-<board>.txt` (decoded frames), `logs-<board>.txt` (LOG
  records decoded with the ELF), `text-<board>.txt` (raw bytes, including
  the boot banner and crash summary lines), `notes.txt` (operator answers),
  OpenOCD output and any `.sr` captures.

Commit the folder of the run that closes a milestone (spec section 7.4).

## Files

| File | Contents |
|---|---|
| `conftest.py` | markers, the "pending hardware" skip, fixtures `board`, `can_peer`, `la`, `meter`, `operator`, `ocd`, `rec`, `ambient` |
| `benchlib.py` | `Board` (bmtool client with transcript), `OpenOCD`, `Operator`, `Meter`, `Recorder`, STATS field names, fault expectations, ELF helpers |
| `test_m1_boot_clock.py` to `test_m8_mpu_diag.py` | HIL tests by milestone |
| `test_la_captures.py` | the section 7.5 captures |
| `test_fault_injection.py` | the section 7.6 tests |
| `../../tools/la.py` | sigrok-cli wrapper (capture, edges, frequency, decode) |
