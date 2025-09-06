<!-- SPDX-License-Identifier: Apache-2.0 -->
# Current measurements

**Status: pending hardware.** This is the template that HIL-PWR-05 fills in
(BM-PWR-07). Until then every measured cell reads "pending hardware" and
`docs/power/budget.md` uses DS8626 typical values only.

## Method

- **Where:** JP1 removed and the meter in series, so only the MCU supply
  current (IDD) is measured (UM1472, JP1). The rest of the Discovery board
  (ST-LINK, LEDs, audio DAC, MEMS) is not included.
- **Instrument:** record the meter model, or the shunt amplifier and the
  meter reading its output. Record the burden voltage of each range: a
  high-burden uA range can drop the MCU supply enough to brown it out when it
  wakes, so switch to a mA range before each wake or use a shunt amplifier.
- **Board state:** power-cycled since the last debugger attach (OpenOCD
  sets DBGMCU_CR DBG_SLEEP, DBG_STOP and DBG_STANDBY, which keep clocks
  running in low-power modes); unused pins in analog mode (BM-GPIO-03); the
  release image for the final table, the test image for the per-mode holds.
- **Settling:** read after at least 5 s in the mode; for Stop and Standby,
  note the minimum and maximum over 10 s.
- **Temperature:** ambient at the board, in degC.
- **Firmware:** version and build ID from GET_INFO.

## Results

| Mode | Configuration | Measured | Unit | DS8626 typical | Method | Meter range | Temperature (degC) | Date | Firmware | Status |
|---|---|---|---|---|---|---|---|---|---|---|
| Run | 168 MHz, busy loop, test image peripherals | pending hardware | mA | 40 (all off) to 87 (all on) | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Sleep | 168 MHz, WFI, 1 ms tick | pending hardware | mA | 12 (all off) to 59 (all on) | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Stop | main regulator, flash in Stop (LPDS 0, FPDS 0) | pending hardware | mA | 0.45 | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Stop | main regulator, flash deep power-down (LPDS 0, FPDS 1) | pending hardware | mA | 0.40 | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Stop | low-power regulator, flash in Stop (LPDS 1, FPDS 0) | pending hardware | mA | 0.31 | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Stop | low-power regulator, flash deep power-down (LPDS 1, FPDS 1) | pending hardware | mA | 0.28 | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Standby | backup SRAM on (BRE 1), RTC on | pending hardware | uA | 4.0 (LSE and RTC on) | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |
| Standby | backup SRAM off (BRE 0), RTC on | pending hardware | uA | 3.3 (LSE and RTC on) | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware | pending hardware |

DS8626 figures are typical values at 25 degC and VDD = 3.3 V from
`docs/hw/ds8626-values.md` (Tables 20, 22, 23 and 24). The Standby figures in
DS8626 assume the LSE drives the RTC; without the optional crystal the RTC
runs on the LSI, so note the clock source in the Configuration cell.

## Notes

pending hardware
