<!-- SPDX-License-Identifier: Apache-2.0 -->
# MCUboot comparison results (SB-CMP-02)

Status: **measured**, in Renode and from the ELFs. MCUboot v2.1.0 from Zephyr v3.7.0,
both bootloaders compiled with arm-none-eabi-gcc 13.2.1 at `-Os`. `docs/comparison.md` section 6 has
the same table with the reasoning behind each row; this file is the short form.

Sources: sizes from `arm-none-eabi-size` (`build/mcuboot/<mode>/mcuboot.size.txt`); boot and erase
figures from `measure.sh`, which runs `renode/cmp_boot.robot` and writes
`build/mcuboot/renode/results.txt` and `build/mcuboot/renode/sm_upgrade.flash`. Boot figures are
instructions from the bootloader's `Reset_Handler` to the application's entry.

| Quantity | This bootloader | MCUboot direct-XIP | MCUboot swap-move |
|---|---|---|---|
| Bootloader flash `.text + .data` | 30,252 bytes (fw-prod) | 35,334 bytes | 39,670 bytes |
| Bootloader RAM reserved, stacks included | 14,148 bytes | 14,741 bytes | 17,805 bytes |
| Boot, small image (first / second boot) | 7,124,329 / 7,487,349 | 2,785,467 / 2,784,633 | 2,812,304 / 2,812,304 |
| Boot, 64 KB image (first boot) | 10,502,812 | 6,400,934 | not run (same verify path) |
| Verify cost per image byte (derived) | 65 instructions | 76 instructions | as direct-XIP |
| Sector erases per update | three 128 KB, at install, none at boot | none by the bootloader | five 128 KB at boot (sectors 8, 11, 6, 5, 9) |
| Boot that applies an update | an ordinary boot | an ordinary boot | 120,721,397 instructions |
| Boot time in ms on silicon | pending hardware (HIL-04, LA-01) | pending hardware (HIL-20) | pending hardware (HIL-20) |
| Update time, 64 KB over UART 115,200 | pending hardware (HIL-06) | pending hardware (HIL-20) | pending hardware (HIL-20) |
| FI-03 debugger-reset sweep | pending hardware | pending hardware | pending hardware |
| Power cut at every flash op of an update | zero FAIL in Renode (FI-02, FI-05) | not run | not run |

"Pending hardware" cells need silicon for both bootloaders alike: Renode counts instructions with no
flash wait states, has no real UART timing, and cannot reset through a debugger. HIL-20 measures them
on the bench (`TSN_HIL=1 pytest test/hil/test_hil_protect.py -k hil20`). The two "not run" cells are a
power-cut campaign for MCUboot's swap status, which would need its own cut points and oracle.

## Reproducing

```
. ~/zephyr-venv/bin/activate
bash comparison/mcuboot/build.sh      # both MCUboot modes into build/mcuboot/
bash comparison/mcuboot/measure.sh    # build/fw-measure, image signing, cmp_boot.robot (about 3 minutes)
```

Our boot counts move by a few thousand instructions between runs (under 0.1 percent); MCUboot's are
identical from run to run.
