# DS8626 values used by this repo

Source: ST DS8626 "STM32F405xx STM32F407xx" datasheet, Rev 12. Typical values at 25 degC and VDD = 3.3 V. These are the values milestone M0 asked to record; the firmware constants that depend on them cite this file.

| Quantity | Value | DS8626 table | Used by |
|---|---|---|---|
| TS_CAL1 address (raw at 30 degC, VDDA 3.3 V) | 0x1FFF7A2C | Table 70 | `BM_TS_CAL1_ADDR`, ADC driver |
| TS_CAL2 address (raw at 110 degC, VDDA 3.3 V) | 0x1FFF7A2E | Table 70 | `BM_TS_CAL2_ADDR` |
| VREFINT_CAL address (raw at 30 degC, VDDA 3.3 V) | 0x1FFF7A2A | Table 73 | `BM_VREFINT_CAL_ADDR` |
| Temperature sensor minimum sampling time | 10 us | Table 69 | 480 cycles at 21 MHz = 22.9 us (BM-ADC-02) |
| Temperature sensor slope, V25 | 2.5 mV/degC, 0.76 V typical | Table 69 | documentation only (calibrated path used) |
| VREFINT | 1.18 / 1.21 / 1.24 V | Table 72 | sanity range in the ADC driver |
| ADC clock fADC, VDDA 2.4 to 3.6 V | 0.6 to 36 MHz | Table 67 | 84 MHz / 4 = 21 MHz (BM-ADC-01) |
| Word program time, x32 | 16 us typ, 100 us max | Table 40 | program timeout per word: 1 ms |
| Sector erase 16 KB, x32 | 250 ms typ, 500 ms max | Table 40 | erase timeout 1 s |
| Sector erase 64 KB, x32 | 550 ms typ, 1.1 s max | Table 40 | erase timeout 2 s |
| Sector erase 128 KB, x32 | 1 s typ, 2 s max | Table 40 | erase timeout 4 s |
| Mass erase, x32 | 8 s typ, 16 s max | Table 40 | not used |
| 32-bit programming supply range | 2.7 to 3.6 V | Table 40 | PSIZE x32 (BM-FLASH-02) |
| LSI frequency | 17 / 32 / 47 kHz | Table 35 | IWDG and RTC calibration (BM-WDG-02, BM-RTC-02) |
| HSI accuracy at 25 degC | -1 % to +1 % | Table 34 | fallback clock |
| HSI accuracy, -40 to 105 degC | -8 % to +4.5 % | Table 34 | UART BRR error budget on the HSI fallback |
| Run, 168 MHz, all peripherals enabled | 87 mA typ | Table 20 | `docs/power/budget.md` |
| Run, 168 MHz, all peripherals disabled | 40 mA typ | Table 20 | budget |
| Sleep, 168 MHz, peripherals enabled / disabled | 59 / 12 mA typ | Table 22 | budget |
| Stop, main regulator, flash in Stop | 0.45 mA typ | Table 23 | budget |
| Stop, main regulator, flash deep power-down | 0.40 mA typ | Table 23 | budget |
| Stop, low-power regulator, flash in Stop | 0.31 mA typ | Table 23 | budget |
| Stop, low-power regulator, flash deep power-down | 0.28 mA typ | Table 23 | budget |
| Standby, backup SRAM on, LSE and RTC on | 4.0 uA typ | Table 24 | budget |
| Standby, backup SRAM off, LSE and RTC on | 3.3 uA typ | Table 24 | budget |
| Standby, backup SRAM on, RTC off | 3.0 uA typ | Table 24 | budget |
| Standby, backup SRAM off, RTC off | 2.2 uA typ | Table 24 | budget |
| Weak pull-up and pull-down | 30 / 40 / 50 kohm | Table 48 | I2C pins use no internal pull (BM-I2C, section 4.4) |
| BOR levels (falling, typ) | 2.19, 2.50, 2.83 V | Table 19 | GET_INFO reports the BOR level |
| PVD level PLS = 101 (falling, typ) | 2.84 V | Table 19 | PVD threshold (BM-RST-03) |
| PVD level PLS = 110 (falling, typ) | 2.93 V | Table 19 | not used |

Notes:

- The Stop-mode currents are in milliamps. The F407 keeps its 1.2 V domain powered in Stop, which is why they are hundreds of microamps rather than the single microamps of an L-series part.
- PVD level. RM0090 names the PWR_CR PLS[2:0] codes by nominal level: 000 2.0 V, 001 2.1 V, 010 2.3 V, 011 2.5 V, 100 2.6 V, 101 2.7 V, 110 2.8 V, 111 2.9 V (RM0090 PWR chapter, "PWR power control register (PWR_CR)"; confirm against Rev 19). The real thresholds in Table 19 sit higher: PLS = 101 falls at 2.84 V typical and 110 at 2.93 V. The spec asked for "2.9 V nominal", which is PLS = 111 in RM0090's naming, with a real threshold above 110's 2.93 V and so too close to the supply. The firmware uses PLS = 101 (`BM_PWR_PLS_FW` in `drivers/pwr/bm_pwr.h`), which stays above BOR level 3 (2.83 V falling, typical) only by about 10 mV. Up to v0.9.2 the code used 110 under the name `BM_PWR_PLS_2V9`, which matched neither RM0090 nor this table, and never enabled the PVD; v0.9.3 fixed both. Repo 2 owns the BOR choice.
- The PLS = 100 row extracted badly from the PDF and is not used. Check it against the printed datasheet before relying on it.
