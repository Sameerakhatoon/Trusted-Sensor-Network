<!-- SPDX-License-Identifier: Apache-2.0 -->
# MCUboot comparison build (M10, SB-CMP-01)

This directory documents and scripts the MCUboot build that M10 measures against this bootloader. It
is the documented partition layout that SB-CMP-01 requires, plus the Kconfig fragments for both upgrade
modes, a tiny Zephyr comparison application and a reproducible build script.

Status: the build is **not run**. MCUboot's sources (a Zephyr workspace with the MCUboot module) and a
toolchain are not on the shared build machine. `build.sh` checks for them and, if they are absent,
prints the exact install commands and exits without inventing any result. See `docs/comparison.md`
section 8 for the install routes and the pending decision. The written design and standards comparison
is already complete in `docs/comparison.md` sections 3 to 7; only the measured numbers wait here.

## What is measured

The same quantities as this bootloader (spec 6.20, HIL-20): bootloader flash `.text + .data` and RAM,
reset to the application's first instruction with a valid image, time to verify a 64 KB image, time and
number of sector erases per update, and behaviour under a power cut at every flash operation (FI-02
style) and the FI-03 debugger-reset sweep. `results.md` holds the table; every MCUboot cell is "pending
build" until `build.sh` runs on a machine with the toolchain.

## Comparison partition layout (not the product layout)

MCUboot with Ed25519 does not fit the product's 32 KB first stage (about 39 to 40 KB has been reported
on another SoC, spec reference [17]), so the comparison gives MCUboot 64 KB and uses the slot region
for the two images. These addresses are for the comparison only; the product flash map is unchanged
(spec 5.2).

| Partition | Sectors | Offset | Size | Role |
|---|---|---|---|---|
| boot | S0 to S3 | 0x00000000 | 0x10000 (64 KB) | MCUboot itself |
| (gap) | S4 | 0x00010000 | 0x10000 (64 KB) | unused in the comparison (crash and log ring in the product) |
| slot0 (primary) | S5 to S8 (swap) or S5 to S7 (direct-xip) | 0x00020000 | 0x80000 swap, 0x60000 direct-xip | running image |
| slot1 (secondary) | S9 to S11 | 0x000A0000 | 0x60000 (384 KB) | downloaded image |

Swap-using-move needs the primary one sector larger than the secondary (spec 6.20.2, reference [1]), so
in swap mode slot0 is S5 to S8 (512 KB) and slot1 is S9 to S11 (384 KB). Direct-XIP uses equal 384 KB
slots (slot0 S5 to S7, slot1 S9 to S11); S8 (0x80000) is left unused. The overlays
`boards/stm32f4_disco_directxip.overlay` and `boards/stm32f4_disco_swapmove.overlay` encode these.

## Files

| File | Purpose |
|---|---|
| `build.sh` | reproducible build of both modes; checks for the toolchain, prints install commands if absent; output to `build/mcuboot/` |
| `sysbuild.conf` | sysbuild options common to both modes (Ed25519, security counter) |
| `prj.conf` | the comparison application's Kconfig |
| `direct-xip.conf` | MCUboot Kconfig fragment: direct-XIP with revert |
| `swap-move.conf` | MCUboot Kconfig fragment: swap-using-move |
| `boards/stm32f4_disco_directxip.overlay` | partition overlay, direct-XIP (equal slots) |
| `boards/stm32f4_disco_swapmove.overlay` | partition overlay, swap-using-move (primary one sector larger) |
| `app/` | the Zephyr comparison application: toggles PE10 on its first instruction and confirms the image |
| `results.md` | the measurement table, filled in once `build.sh` has run and HIL-20 has flashed the build |

## How to run (once the toolchain is installed)

```
bash comparison/mcuboot/build.sh          # builds both modes into build/mcuboot/
# then, on the bench:
TSN_HIL=1 pytest test/hil/test_hil_protect.py -k hil20
```

HIL-20 (`test/hil/test_hil_protect.py`) flashes `build/mcuboot/<mode>/zephyr/zephyr.elf`, measures it
the same way as HIL-04 and LA-01, and writes the numbers into `results.md` and `docs/comparison.md`.
</content>
