# Recovery

What to do when the gateway cannot fix itself (spec sections 6.1 and 6.5,
failure tables). None of these procedures has been carried out on the
board yet; they follow from the configuration in this repo and the
BeagleBone Black boot rules, and each step marked "check on the board" is
pending hardware.

## 1. What the gateway recovers from by itself

| Failure | Automatic handling | Reference |
|---|---|---|
| New slot fails to verify, panics or fails its health check on a trial boot | counted reset; after `bootlimit` (3) `altbootcmd` returns to the old slot | ADR-0004, `docs/boot-chain.md` |
| Primary slot's FIT fails to verify on a normal boot | the boot script tries the other slot once, without changing the environment | `uboot-env-common.txt` |
| One environment copy torn by a power cut | U-Boot uses the other copy (CRC and flag) | ADR-0004 |
| Both environment copies corrupt | compiled-in default: slot A, no trial | ADR-0004 |
| User space hangs | systemd stops kicking WDT1 and the board resets | ADR-0010 |
| A node update aborts | gatewayd sends `11 01`; the node boots its last good slot | `docs/uds-tester.md` |

## 2. When it cannot

- **Both slots broken.** On a normal boot the script tries the primary,
  then the other slot, then resets, forever. Nothing in the environment
  changes, so the loop does not end by itself.
- **Boot media damaged** below the slots: `MLO`, `u-boot.img` or the FAT
  partition on the SD card.
- **Both environment copies corrupt and slot A broken**: the default
  environment selects A, which fails, and the script falls back to B on
  every boot. This boots if B is good, but every boot first tries A.
- **A bootloader with the wrong FIT key**, for example after a key rotation
  went wrong: no FIT verifies, so neither slot boots.

## 3. The recovery SD card

The bill of materials (spec 4.1, item 6) has two cards: one for
development and one kept as a known-good recovery card.

Making it, on the developer machine:

1. Build a tagged release (`tools/br-make.sh bbb_gateway_defconfig` from
   the tag) or take its released `sdcard.img`.
2. Record its SHA-256 next to the card's label.
3. Write it: `dd if=sdcard.img of=/dev/sdX bs=4M conv=fsync status=progress`
   (or `bmaptool`), then read it back and compare the hash over the image
   length.
4. Label the card with the version and the FIT key name (`gw-fit-2026`).
   A card signed with a key the board's U-Boot does not trust will not boot
   past U-Boot; keep the card in step with key rotations.

The recovery card is an ordinary gateway image: SPL and U-Boot on its FAT
partition, both slots holding the release rootfs, the environment written
fresh by `post-image.sh` (slot A, no trial), and an empty `/data` that
grows to fill the card on first boot.

## 4. Booting the recovery card with S2

The ROM's boot order comes from the SYSBOOT straps. On the BeagleBone Black
the default order tries the eMMC first; holding the S2 button at power-on
selects an order that tries the SD card on MMC0 first (BBB System Reference
Manual, boot configuration).

1. Remove power (barrel jack and USB).
2. Insert the recovery card.
3. Hold S2, apply power, keep S2 held until the console on J1 shows the SPL
   banner, then release.
4. Watch UART0 at 115200 8N1: SPL, U-Boot, `gw: booting slot A`, the FIT
   verification line, the kernel and the systemd target (T-HIL-02).

The board then runs the recovery release with its own environment, which
lives on the recovery card.

## 5. Repairing the broken medium

**Today the product boots from the SD card.** The eMMC image
(`emmc.img`) is a layout only: U-Boot's environment device and
`gw_mmcdev` both name MMC 0, the SD slot, and an eMMC variant of the board
environment does not exist yet. Until it does, repair means:

1. Power off, remove the broken card, and put it in the developer machine.
2. Save `/data` if it matters: copy partition 4 (telemetry database, RAUC
   status, the MQTT key) with `dd` or mount it read-only and copy
   `/data/gatewayd/`.
3. Rewrite the card from a release `sdcard.img` as in section 3, or put the
   recovery card in service and make a new recovery card.
4. Restore `/data` if saved. The MQTT key and certificate can also be
   re-enrolled (`gwctl pki csr`, `sign-csr.sh`, `gwctl pki install`).

**Once the eMMC variant exists** (planned): boot the recovery card with S2,
then write `emmc.img` to the eMMC block device from the running recovery
system and check its hash. Which `mmcblk` number the kernel gives the eMMC
when booted from SD must be checked on the board first: `fw_env.config` and
the RAUC slot devices assume the boot medium is `mmcblk0`, and the root
device uses `PARTUUID`, which is the same on both media today (see section
6). Check on the board.

## 6. Known gaps

- `emmc.img` uses the same MBR disk signature (0x4757a7e5) as the SD card.
  With an SD card of this build inserted while booting from eMMC, two
  partitions answer to `PARTUUID=4757a7e5-02`, and the kernel may mount the
  wrong one. The eMMC variant needs its own signature.
- `fw_env.config`, the RAUC slot devices and `/etc/fstab` name
  `/dev/mmcblk0` directly. That is correct only while the boot medium is
  `mmcblk0`.
- The long-press unit `gw-recovery.service` only switches the LED to the
  fast pattern and logs "recovery requested". No field recovery action
  (for example, forcing the other slot or a factory reset of `/data`) is
  defined yet.
- A failsafe bootloader update with redundant raw `MLO` copies is a stretch
  goal; until then SPL and U-Boot are updated on the bench only.

## 7. Node recovery (for reference)

A node with no bootable image stays in repo 2's bootloader and answers
`22 FD 10` with 0x01. gatewayd's updater handles this case: it reads the
mode after `10 02`, uses the bootloader's erase form and targets slot A
when nothing runs (`docs/uds-tester.md`). A node running only its golden
image is currently rejected by gatewayd's DID 0xFD00 parser.
