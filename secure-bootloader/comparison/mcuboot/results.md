<!-- SPDX-License-Identifier: Apache-2.0 -->
# MCUboot comparison results (SB-CMP-02)

Status: **pending build**. No MCUboot build exists yet (see `README.md` and `docs/comparison.md`
section 8). Every MCUboot cell below is filled in by HIL-20 after `build.sh` runs on a machine with the
toolchain and the build is flashed on the bench. No number is estimated here.

This bootloader's own figures are from `docs/perf.md` and are repeated here so the table is complete on
one side; they are measured, not placeholders.

| Quantity | This bootloader | MCUboot direct-XIP | MCUboot swap-move |
|---|---|---|---|
| Bootloader flash `.text + .data` | 30,252 bytes (fw-prod) | pending build | pending build |
| Bootloader RAM | stack high-water 3,368 bytes (Renode) | pending build | pending build |
| Reset to app first instruction (PE10 edge) | pending HIL-04, LA-01 | pending build | pending build |
| Verify a 64 KB image | pending hardware | pending build | pending build |
| Update time, 64 KB over UART 115,200 | pending HIL-06 | pending build | pending build |
| Sector erases per update | three 128 KB erases | pending build | pending build |
| FI-03 debugger-reset sweep | pending hardware | pending build | pending build |
| FI-02 style power cut per flash op | zero FAIL in Renode (FI-02) | pending build | pending build |

## How these cells get filled

1. Run `comparison/mcuboot/build.sh` on a machine with west, a Zephyr workspace and a toolchain. It
   writes `build/mcuboot/<mode>/mcuboot/zephyr/zephyr.elf` and a `.size.txt` for the size rows.
2. On the bench, run `TSN_HIL=1 pytest test/hil/test_hil_protect.py -k hil20`. HIL-20 flashes each
   build, measures boot and update timing as HIL-04 and LA-01 do, and runs the FI sweeps as FI-02 and
   FI-03 do, then writes the numbers here and into `docs/comparison.md` section 6.
</content>
