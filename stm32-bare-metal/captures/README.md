<!-- SPDX-License-Identifier: Apache-2.0 -->
# Logic-analyzer captures

Status: planned, pending hardware. Nothing has been captured yet.

This folder holds the captures listed in spec section 7.5. Each one is taken
by a test in `tests/hil/test_la_captures.py` (run with `BM_HIL=1`), which
checks what the capture must show and then copies it here. The analyzer is
an 8-channel 24 MS/s fx2lafw board driven by sigrok-cli through `tools/la.py`;
it always records all eight channels, so bit n of each sample is channel Dn.

## Analyzer limits (state these in every capture README)

- 24 MS/s is 41.7 ns per sample (12 MS/s is 83.3 ns). Any edge time is known
  to one sample; a single-period measurement at 1.6 MHz is only good to about
  6 percent, so frequencies are averaged over thousands of periods.
- The inputs see logic levels only: rise times, overshoot, the I2C 300 ns
  rise-time limit and the analog quality of any signal are invisible. Use a
  scope for those (spec section 4.4).
- The analyzer's own crystal (typically 20 to 50 ppm) sets the floor for
  frequency and drift results.
- CAN is probed on the logic side of the transceiver (PD1 TX, PD0 RX),
  because the inputs are single-ended; CANH and CANL are never probed.
- Long captures stream over USB; at 24 MS/s keep them under about 2 s to
  avoid dropped samples.

## Folder layout

One folder per capture, created by the test when it first saves:

| Folder | Capture |
|---|---|
| `la-clk-01/` | LA-CLK-01 |
| `la-gpio-01/` | LA-GPIO-01 |
| `la-irq-01/` | LA-IRQ-01 |
| `la-time-01/` | LA-TIME-01 |
| `la-uart-01/` | LA-UART-01 |
| `la-spi-01/` | LA-SPI-01 |
| `la-i2c-01/` | LA-I2C-01 |
| `la-i2c-02/` | LA-I2C-02 |
| `la-can-01/` | LA-CAN-01 |
| `la-tim-01/` | LA-TIM-01 |
| `la-pwr-01/` | LA-PWR-01 (two captures: `-fpds0` and `-fpds1`) |

Each folder holds:

- `<id>.sr`: the sigrok session file (all eight channels);
- `<id>.csv`: decoded annotations with sample numbers (or raw samples when
  there is no decoder);
- `capture-info.txt`: written by the test (firmware version and build ID,
  silicon revision, sample rate, decoder, what the capture shows);
- `<id>.png`: a PulseView screenshot of the region of interest, taken by hand
  from the `.sr` file;
- `README.md`: written by hand after the capture: firmware version, sample
  rate, what to look at (with the cursor positions in the PNG), and the
  analyzer limits above.

## Capture plan

Channel lists give analyzer channel = board pin. Ground is always on the
board's GND pin next to the probed signals.

### LA-CLK-01: clock tree

- Channels: D4 = PA8 (MCO1), D5 = PD12 (TIM4 CH1).
- Sample rate: 24 MS/s, 20 ms. Trigger: D5 rising.
- Firmware: TEST_RUN `mco1` 1; PWM_SET channel 1, 1 kHz, 50 percent.
- Decoder: none.
- Must show: 1.6 MHz on PA8 (HSE 8 MHz / 5), so the crystal is 8 MHz; an
  exact 1 kHz on PD12, so the PLL (M 4, N 168, P 2) and the APB1 timer clock
  (84 MHz) are right. Requirement BM-CLK-08.

### LA-GPIO-01: input to output with a preset level

- Channels: D4 to D7 = PD12 to PD15 (LEDs).
- Sample rate: 24 MS/s, 100 ms. Trigger: none (capture runs across the
  command).
- Firmware: TEST_RUN `gpio_reconfig_leds` 100.
- Decoder: none.
- Must show: each pin moves straight to its preset level when MODER makes it
  an output; no pulse shorter than 1 us at the switch. Requirement BM-GPIO-01.

### LA-IRQ-01: EXTI to ISR latency

- Channels: D5 = PD12 (TIM4 CH1, jumpered to PB4), D4 = TP0 (PE7, set on
  EXTI 4 handler entry).
- Sample rate: 24 MS/s, 200 ms. Trigger: none.
- Firmware: TEST_RUN `irq_latency` 1000 events, mode 0.
- Decoder: none; the test records min, mean and max of PD12 rising to TP0
  rising.
- Must show: one TP0 pulse per PD12 rising edge (PR cleared once per edge)
  and the EXTI-to-ISR latency (about 0.1 to 0.3 us). Requirement BM-IRQ-06.

### LA-TIME-01: delay accuracy

- Channels: D5 = TP1 (PE8).
- Sample rate: 24 MS/s, 200 ms. Trigger: none.
- Firmware: TEST_RUN `delay_pulse` for 1, 10, 100, 1000 us, 10 pulses each.
- Decoder: none.
- Must show: pulse widths equal to the requested delays within 1 us plus the
  call overhead. Requirement BM-TIME-05.

### LA-UART-01: bit timing, framing, TC before Stop

- Channels: D0 = PA2 (USART2 TX), D1 = PA3 (USART2 RX).
- Sample rate: 12 MS/s (104 samples per bit at 115200, 13 at 921600).
  300 ms per baud rate; 3 s for the Stop case. Trigger: none.
- Firmware: PINGs at 115200, then TEST_RUN `uart_set_baud` 921600 and PINGs;
  back at 115200, TEST_RUN `log_flood` then LOWPOWER Stop (RTC wake 2 s).
- Decoder: `uart:rx=D1:tx=D0:baudrate=115200` (and 921600); annotations
  `uart=rx-data:tx-data`, warnings checked with `uart=rx-warning:tx-warning`.
- Must show: 8.68 us and 1.085 us bit times (921600 is really 913,043 baud,
  -0.9 percent, from the BRR rounding), clean framing, and the last byte
  before Stop complete with its stop bit (the TC wait in `bm_uart_flush()`).
  Requirements BM-UART-01, BM-UART-06.

### LA-SPI-01: SPI mode 3 and the data-ready burst

- Channels: D2 = PA5 (SCK), D3 = PA6 (MISO), D4 = PA7 (MOSI), D5 = PE3 (CS),
  D6 = PE0 (INT1).
- Sample rate: 24 MS/s, 50 ms. Trigger: D6 rising.
- Firmware: image built with `BM_SPI_SLOW=ON` (SPI1 at 84 MHz / 64 =
  1.3125 MHz, 18 samples per bit); the accelerometer runs at 100 Hz with
  data ready on INT1.
- Decoder: `spi:clk=D2:miso=D3:mosi=D4:cs=D5:cpol=1:cpha=1`; annotations
  `spi=miso-data:mosi-data`.
- Must show: SCK idle high (mode 3), CS setup before the first edge and hold
  after the last, INT1 rising to CS falling (the EXTI-started DMA burst), a
  7-byte burst (address 0x28 with read and auto-increment, then six data
  bytes), and no CS release before the last bit. Requirements BM-SPI-01,
  BM-SPI-02, BM-SPI-04, BM-ACC-04.

### LA-I2C-01: BME280 burst read at 400 kHz

- Channels: D2 = PB6 (SCL), D3 = PB9 (SDA).
- Sample rate: 12 MS/s (30 samples per 400 kHz bit), 100 ms. Trigger: none.
- Firmware: TEST_RUN `bme_measure`.
- Decoder: `i2c:scl=D2:sda=D3`; annotations `i2c`.
- Must show: START, address 0x76 write, ACK, register 0xF7, ACK, repeated
  START, address 0x76 read, ACK, eight data bytes (ACK on each but the last,
  NACK on the last), STOP; SCL at most 400 kHz. Requirements BM-I2C-01,
  BM-I2C-02.

### LA-I2C-02: stuck SDA, bus clear, 88 kHz

- Channels: D2 = PB6 (SCL), D3 = PB9 (SDA), D4 = PE11 (stuck-bus fixture),
  D7 = NRST.
- Sample rate: 12 MS/s, 300 ms. Trigger: D7 rising (end of the reset).
- Firmware: TEST_RUN `bme_stream`, then NRST at a random point (repeated up
  to 50 times until a boot reports a bus clear); then TEST_RUN `i2c_speed` 1
  and `bme_measure` for a second 100 ms capture (`la-i2c-02-88k.sr` in the
  test log).
- Decoder: `i2c:scl=D2:sda=D3`.
- Must show: SDA held low by the BME280 after the mid-byte reset, up to nine
  SCL pulses until SDA goes high, a STOP, then a normal transfer; and
  Standard-mode SCL at 88 kHz or less (the repeated-START setup erratum).
  Requirements BM-I2C-07, BM-I2C-09.

### LA-CAN-01: bit time, sample point, ACK, error frame

- Channels: D6 = PD1 (CAN1_TX), D7 = PD0 (CAN1_RX). Logic side only.
- Sample rate: 12 MS/s (24 samples per 2 us bit), 20 ms. Trigger: D6
  falling (start of frame).
- Firmware: node sends standard 0x123 with 8 bytes; the peer acknowledges.
  Second capture (2 s): `can_send_many` while the operator briefly shorts
  CANH to CANL (FI-CAN-01).
- Decoder: `can:can_rx=D7:nominal_bitrate=500000:sample_point=85.7` (older
  libsigrokdecode: `bitrate=500000`); annotations `can`.
- Must show: a 2 us bit time; the decoder's sample-point markers at 85.7
  percent of each bit (12 of 14 time quanta) relative to the edges; the ACK
  slot with TX recessive and RX dominant (the peer drove it); an error frame
  (six or more dominant bits) during the short. Requirement BM-CAN-02.

### LA-TIM-01: PWM and input-capture loopback

- Channels: D5 = PD12 (TIM4 CH1), D4 = PB4 (TIM3 CH1, via the jumper).
- Sample rate: 24 MS/s, 20 ms. Trigger: D5 rising.
- Firmware: PWM_SET channel 1, 1 kHz, 250 permille; IC_READ.
- Decoder: none.
- Must show: the PWM on PD12 and the same edges on PB4; IC_READ's period and
  high time agree with the capture within 1 us. Requirements BM-TIM-01,
  BM-TIM-06.

### LA-PWR-01: Stop entry and wake-up latency

- Channels: D1 = PA3 (USART2 RX, the wake edge), D6 = TP2 (PE9: high before
  WFI, low on the first instruction after it), D7 = TP3 (PE10: pulse when
  the clocks are restored).
- Sample rate: 24 MS/s, 2 s per case. Trigger: none.
- Firmware: TEST_RUN `stop_hold` with LPDS 1, FPDS 0 then 1, no RTC, trace
  on; the host sends 0x00 to wake it.
- Decoder: none.
- Must show: wake edge to first instruction after WFI, and to clocks
  restored, for FPDS off and on (flash power-down adds its wake-up time).
  Requirement BM-PWR-08.
