# Performance and size

SB-PERF-01 asks for reset to jump in under 400 ms with a valid image, and the bootloader must fit S0
and S1 (32,768 bytes). Silicon numbers come from HIL-04, HIL-05 and LA-01 and are pending hardware;
the emulator numbers below are instruction counts, not cycles with flash wait states, and are kept
only to compare builds with each other.

## Size (arm-none-eabi-gcc 13.2.1, -Os)

| Build | text | data | Margin to 32,768 |
|---|---|---|---|
| fw-prod (no UART link) | 30,804 | 4 | 1,960 |
| fw-dev | 31,344 | 4 | 1,420 |
| fw-hil (bench hooks) | 32,676 | 8 | 84 |
| fw-em05 (4-record test build) | 31,332 | 4 | 1,432 |

The production image is reproducible bit for bit (CI-08).

## Renode (fw-hil PERF line, DWT on Renode's instruction counting)

```
PERF sha_kb=120447 verify=7321637 boot=52317966 stack=3368
```

| Quantity | Renode value | Meaning |
|---|---|---|
| sha_kb | 120,447 | SHA-256 of 1 KB of flash |
| verify | 7,321,637 | last image verification: hash of a 14.6 KB test image, certificate and image signatures |
| boot | 52,317,966 | DWT count at the PERF line, from DWT start in hal_init() |
| stack | 3,368 bytes | painted-stack high-water mark of the bootloader |

At 168 MHz the boot count corresponds to about 311 ms of emulated time, under the 400 ms budget, but
the emulator has no wait states or ART cache, so the silicon figure (HIL-04, LA-01) decides.

## Pending hardware

| Measurement | Test | Recorded in |
|---|---|---|
| SHA-256 per KB, verification, boot cycles on silicon | HIL-04 | test/hil/results/hil04.log |
| erase and program times, 16, 64 and 128 KB sectors | HIL-05 | test/hil/results/hil05_s*.log |
| reset to jump, verification share | LA-01 | test/hil/results/la01.txt |
| power-on to IWDG reconfiguration | HIL-11 | test/hil/results/hil11.log |
| update throughput over UART and CAN | HIL-06, HIL-07 | test/hil/results/hil06_*.log, hil07.log |
