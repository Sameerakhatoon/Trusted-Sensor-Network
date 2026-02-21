# Power measurements (pending hardware)

Values are entered in `measurements.yaml` and checked by T-PWR-01 to 05
(`tests/hil/test_la_power_fi.py`). Until then only the datasheet column and
the estimates below exist; no measured number is quoted anywhere.

| Mode | Conditions | Datasheet typical (DS8626) | Measured |
|---|---|---|---|
| Run | 168 MHz, application active | 87 mA, all peripherals on | pending |
| Sleep | WFI idle at 168 MHz | 59 mA, all peripherals on | pending |
| Stop, main regulator | flash in Stop | 0.45 mA | pending |
| Stop, low-power regulator | flash in Stop | 0.31 mA | pending (product choice) |
| Stop, low-power regulator | flash deep power-down | 0.28 mA | pending |
| Standby | RTC on | about 3 uA | not used: RAM lost |

## Estimates (datasheet values, not measurements)

The Stop break-even of spec 6.24: an exit of about 2.5 ms at half of Run
current costs about the charge of 350 ms in Stop, so `stop_threshold_ms` in
`taskset.yaml` starts at 30 ms and is replaced by the value derived from the
measured wake latency (T-PWR-05, FW-PWR-02). `pwr_battery_hours()` with the
typicals above, 1 percent Run, 1 percent Sleep and 98 percent Stop, gives
about 1133 hours on 2000 mAh (checked by the host test T-HOST-23); the real
figure comes from the residencies in DID 0xFD24 and measured currents
(FW-PWR-08).

## Procedure

1. Remove JP1, put the DMM (uA or mA range) in series; detach the ST-LINK
   session and clear DBGMCU_CR DBG_STOP.
2. Flash the node image built for measurement (all unused pins analog).
3. Run: read with the application active; Sleep: hold the node in WFI;
   Stop: block every task for 60 s; average: 60 s of normal operation.
4. Record each value with its conditions in `measurements.yaml`.
