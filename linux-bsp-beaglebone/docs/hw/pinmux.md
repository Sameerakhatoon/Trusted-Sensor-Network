# Pin and signal table

The gateway's pins on the BeagleBone Black expansion headers (spec section
4.2), traced to the pad offsets in Linux 7.3.4
`include/dt-bindings/pinctrl/am33xx.h` and to the overlays in
`kernel/overlays/`. Header assignments come from the BeagleBone Black
expansion header tables (BBB System Reference Manual); mux mode names were
compared with mainline board files that use the same pads.

**Status:** traced in the source only. The pad register values have not
been read back on a board (T-HIL-04, pending hardware). Check each row
against the AM335x datasheet pin attributes and TRM chapter 9 (Control
Module), "Pad Control Registers", for the silicon revision on the bench.

## How the numbers relate

- `am33xx.h` gives each pad's offset from the control module base, for
  example `#define AM335X_PIN_UART1_TXD 0x984`.
- `AM33XX_PADCONF(pa, conf, mux)` (`omap.h`) subtracts 0x800, because the
  `am33xx_pinmux` node (`pinmux@800` in `am33xx-l4.dtsi`) starts at control
  module offset 0x800. The overlay cell is therefore `pa - 0x800`.
- `am33xx_pinmux` uses `#pinctrl-cells = <2>` and
  `pinctrl-single,function-mask = <0x7f>`; the driver ORs the two cells.
- In `am33xx.h`: `PULL_DISABLE` is bit 3, `PULL_UP` is bit 4 (from
  `omap.h`), `INPUT_EN` is bit 5, so `PIN_OUTPUT` = 0x08,
  `PIN_OUTPUT_PULLUP` = 0x10, `PIN_INPUT_PULLUP` = 0x30. Bits 2:0 are the mux
  mode. Note that `am33xx.h` redefines these macros: the generic `omap.h`
  values would be wrong for this SoC.

## Table

| Header pin | Ball | Pad macro | Pad offset | Cell offset (`pa - 0x800`) | Mode | Signal | Bias macro | Expected register value | Overlay |
|---|---|---|---|---|---|---|---|---|---|
| P9.24 | D15 | `AM335X_PIN_UART1_TXD` | 0x984 | 0x184 | 2 | `dcan1_rx` | `PIN_INPUT_PULLUP` | 0x32 | `bbb-dcan1.dtso` |
| P9.26 | D16 | `AM335X_PIN_UART1_RXD` | 0x980 | 0x180 | 2 | `dcan1_tx` | `PIN_OUTPUT_PULLUP` | 0x12 | `bbb-dcan1.dtso` |
| P9.19 | D17 | `AM335X_PIN_UART1_RTSN` | 0x97c | 0x17c | 3 | `i2c2_scl` | `PIN_INPUT_PULLUP` | 0x33 | mainline `am335x-bone-common.dtsi` |
| P9.20 | D18 | `AM335X_PIN_UART1_CTSN` | 0x978 | 0x178 | 3 | `i2c2_sda` | `PIN_INPUT_PULLUP` | 0x33 | mainline `am335x-bone-common.dtsi` |
| P8.16 | V13 | `AM335X_PIN_GPMC_AD14` | 0x838 | 0x038 | 7 | `gpio1_14`, AS7341 INT (open drain, active low) | `PIN_INPUT_PULLUP` | 0x37 | `bbb-i2c2-as7341.dtso` |
| P8.11 | R12 | `AM335X_PIN_GPMC_AD13` | 0x834 | 0x034 | 7 | `gpio1_13`, status LED (active high, 330 ohm) | `PIN_OUTPUT` | 0x0F | `bbb-gw-status.dtso` |
| P8.12 | T12 | `AM335X_PIN_GPMC_AD12` | 0x830 | 0x030 | 7 | `gpio1_12`, status button (to GND, active low) | `PIN_INPUT_PULLUP` | 0x37 | `bbb-gw-status.dtso` |
| P8.14 | T11 | `AM335X_PIN_GPMC_AD10` | 0x828 | 0x028 | 7 | `gpio0_26`, latency trace pin | `PIN_OUTPUT` | 0x0F | `bbb-gw-status.dtso` |
| J1 pin 1 | | | | | | GND, debug UART0 | | | |
| J1 pin 4 | | | | | | UART0 RX (board receives; to adapter TX) | | | |
| J1 pin 5 | | | | | | UART0 TX (board transmits; to adapter RX) | | | |
| P9.1, P9.2 | | | | | | GND, shared with the transceiver and sensor | | | |
| P9.3, P9.4 | | | | | | VDD_3V3, powers the SN65HVD230 and the AS7341 breakout | | | |

The "expected register value" column is the OR of the bias macro and the
mode, the value the pad's control register should hold after the overlay
is applied. It is what the debugfs pin dump should show on the board.

## Gotchas traced in the source

- **The DCAN1 names look crossed.** On the `uart1_rxd` pad (P9.26), mode 2
  is `dcan1_tx`; on `uart1_txd` (P9.24), mode 2 is `dcan1_rx`. Mainline
  `am335x-cm-t335.dts` labels them the same way (`uart1_rxd.dcan1_tx`).
  Wire P9.26 to the transceiver's D input and P9.24 to its R output.
- **DCAN1, not DCAN0.** DCAN0 on the P9 header is mode 2 of the same pads
  that carry I2C2 in mode 3 (P9.19, P9.20); using it would remove I2C2.
- **UART1 is gone.** P9.24 and P9.26 are UART1's only header pins. UART0 on
  J1 stays the console.
- **I2C2 already exists.** Mainline `am335x-bone-common.dtsi` muxes P9.19
  and P9.20 (mode 3, `PIN_INPUT_PULLUP`) and enables I2C2 at 100 kHz with
  the cape EEPROMs at 0x54 to 0x57. The AS7341 at 0x39 does not clash. The
  overlay raises the bus to 400 kHz, so the SCL rise time (at most 300 ns,
  30% to 70%) must be measured with the BBB and breakout pull-ups in
  parallel (T-LA-02).
- **The AS7341 interrupt is level low.** Its INT is open drain and stays
  asserted until the status is cleared, so the overlay uses
  `IRQ_TYPE_LEVEL_LOW` and the driver a threaded handler with
  `IRQF_ONESHOT`.
- **eMMC, HDMI and boot straps.** The GPMC pads used here (AD10, AD12,
  AD13, AD14) are not among the eMMC's `gpmc_ad0` to `gpmc_ad7` and are not
  the HDMI framer's LCD data pads. None is a SYSBOOT strap. Confirm in the
  BBB schematic before soldering anything permanent.
- **The trace pin has no user in stage 2.** The overlay muxes and reserves
  P8.14 as an output; driving it from gatewayd (a config option, the code
  and a `gpiochip` grant in its unit) is stage 3 work, and the CAN
  end-to-end measurement (RT-LAT-07, T-LA-05) waits for it.

## Board check (T-HIL-04, pending hardware)

```
cat /sys/kernel/debug/pinctrl/44e10800.pinmux-pinctrl-single/pins
```

Each of the eight pads above must show the expected register value. Record
the output under `test/results/<date>/T-HIL-04.log`. (The debugfs directory
name depends on the kernel; list `/sys/kernel/debug/pinctrl/` first.)
