<!-- SPDX-License-Identifier: Apache-2.0 -->
# Sensor-node power budget

**Status: datasheet-based estimate.** Every current below is a DS8626 typical
value (25 degC, VDD = 3.3 V) taken from `docs/hw/ds8626-values.md`. None has
been measured. The budget is replaced by measured values when HIL-PWR-05
fills `docs/power/measurements.md` on the bench; until then, treat the
battery-life figures as a planning number, not a result.

## Duty cycle

The sensor node wakes once per second on the RTC wake-up timer, runs for
10 ms at 168 MHz (sample the BME280 and the accelerometer, queue a CAN
frame), then returns to Stop:

- awake: 10 ms per 1 s, duty 1.0 percent;
- Stop: 990 ms per 1 s, duty 99.0 percent.

## Currents used (MCU only, measured at JP1)

| State | Configuration | DS8626 typical | Source |
|---|---|---:|---|
| Run, 168 MHz | all peripherals enabled | 87 mA | Table 20 |
| Run, 168 MHz | all peripherals disabled | 40 mA | Table 20 |
| Stop | main regulator, flash in Stop | 0.45 mA | Table 23 |
| Stop | low-power regulator (LPDS = 1), flash in Stop (FPDS = 0) | 0.31 mA | Table 23 |
| Stop | low-power regulator, flash deep power-down (FPDS = 1) | 0.28 mA | Table 23 |
| Standby | backup SRAM on, LSE and RTC on | 4.0 uA | Table 24 |

The design point uses Run with all peripherals enabled (the awake phase uses
I2C, SPI, DMA, ADC and CAN, and 87 mA is the safe upper figure) and Stop with
the low-power regulator and the flash in Stop, which is what the firmware's
`LOWPOWER` Stop path selects today (`low_power_regulator = true`,
`flash_power_down = false`).

## Average current

Average = I_run x 0.010 + I_stop x 0.990.

| Case | Run | Stop | Run share | Stop share | Average |
|---|---:|---:|---:|---:|---:|
| Design point | 87 mA | 0.31 mA | 0.870 mA | 0.307 mA | **1.18 mA** |
| Best (peripherals off, FPDS = 1) | 40 mA | 0.28 mA | 0.400 mA | 0.277 mA | 0.68 mA |
| Worst (main regulator in Stop) | 87 mA | 0.45 mA | 0.870 mA | 0.446 mA | 1.32 mA |

At the design point the awake phase is 74 percent of the charge and Stop
26 percent. The F407's Stop current is hundreds of microamps because its
1.2 V domain stays powered (see the note in `docs/hw/ds8626-values.md`), so
Stop is a large floor that a shorter awake time cannot remove.

## Battery life

Cell: 2000 mAh, assumed to deliver its rating at this load into a regulator
that keeps the MCU at 3.3 V. The second column takes 80 percent of the rating
as usable (cut-off voltage, self-discharge, regulator quiescent current not
counted here).

| Case | Average | Life at 2000 mAh | Life at 1600 mAh usable |
|---|---:|---:|---:|
| Design point | 1.18 mA | 1,699 h = 70.8 days | 56.6 days |
| Best | 0.68 mA | 2,953 h = 123.1 days | 98.4 days |
| Worst | 1.32 mA | 1,520 h = 63.3 days | 50.7 days |

Sensitivity: every extra millisecond awake per second at 87 mA adds 0.087 mA
to the average (about 7 percent of the design point).

## What the estimate leaves out

- **Wake-up and clock restore.** After Stop the core runs on HSI until
  `bm_clock_restore_after_stop()` has restarted the HSE and relocked the PLL.
  That time and its current are not in the datasheet tables used here.
  LA-PWR-01 measures the wake-up latency; fold it into the awake time once
  known.
- **The rest of the board.** JP1 measures only the MCU (IDD). The Discovery
  board's ST-LINK, LEDs, regulator, CS43L22 and MEMS sensors draw far more
  than the MCU in Stop; a real node is a custom board or has them removed.
- **External parts.** The BME280 in forced mode, the accelerometer at
  100 Hz and the SN65HVD230 (normal or standby via Rs) are not counted. Add
  their datasheet figures when the node hardware is fixed.
- **Temperature.** DS8626 gives the Stop current rising steeply with
  temperature; the typical 25 degC figures are optimistic for a warm
  enclosure.
- **Standby instead of Stop.** Standby (4.0 uA with backup SRAM and RTC)
  would cut the floor to almost nothing (average about 0.87 mA, life about
  95 days at 2000 mAh), but each wake is a reset and a full boot, which costs
  more awake time than the 10 ms window. Worth measuring, not assumed here.

## Replacing this estimate

HIL-PWR-05 measures Run, Sleep, the four Stop combinations and Standby with
backup SRAM on and off, and writes the table to
`docs/power/measurements.md`. Then:

1. Replace the DS8626 currents above with the measured ones (keep the DS8626
   column for comparison).
2. Add the measured wake-up time from LA-PWR-01 to the awake phase.
3. Recompute the average and the battery life, and change the status line at
   the top from "datasheet-based estimate" to "measured".
