# Boot chain: what each stage verifies, and what verifies it

This document answers BSP-BOOT-07 and VB-FIT-09 (spec sections 6.1 and
6.4). It describes the BeagleBone Black (AM3358, GP device) as built by
`bbb_gateway_defconfig`, and notes where the QEMU stand-in differs.

Nothing here has been observed on the board yet. The descriptions come from
the repo's configuration, the U-Boot 2026.10 and Linux 7.3.4 sources, and
the AM335x TRM (SPRUH73, chapter 26). The board checks at the end are
pending hardware.

## Summary table

| Stage | Loaded by | Verified by | How | What it verifies in turn |
|---|---|---|---|---|
| ROM | (silicon) | nothing, immutable | n/a | `MLO`: table of contents and GP header only (size, load address) |
| SPL (`MLO`) | ROM | ROM, header only | no signature on a GP device | `u-boot.img`: loaded as a FIT, no signature (`SPL_FIT_SIGNATURE` off, ADR-0011) |
| U-Boot proper | SPL | nothing cryptographic | FIT structure only | environment (CRC per copy, import filter); kernel FIT (RSA-3072 over the configuration, SHA-256 per image) |
| U-Boot environment | U-Boot | U-Boot | CRC32 per copy; only `slot`, `upgrade_available`, `bootcount` imported | nothing |
| Kernel, base DTB, overlays | U-Boot `bootm` | U-Boot | `sha256,rsa3072` signature on `conf-gateway`, key `gw-fit-2026` with `required = "conf"` | nothing at boot (no dm-verity) |
| Root filesystem in a slot | kernel | nothing at boot | ext4 mounted read-only | n/a |
| New root filesystem (bundle) | RAUC | RAUC, at install | CMS signature chained to `/etc/rauc/keyring.pem`; verity bundle format | n/a |
| Node firmware images | gatewayd | gatewayd, then the node bootloader | repo 2's `image_verify()` with OpenSSL Ed25519, counters, slot, hardware ID | n/a |

Two rows are weak by design and stated plainly: SPL is not authenticated
(GP device), and the installed root filesystem is not verified at boot.

## 1. ROM

- The ROM reads the SYSBOOT straps. On the BBB the default list starts with
  the eMMC on MMC1; holding S2 at power-on puts the SD card on MMC0 first.
- For MMC it looks for a raw image with a table of contents at 0x0,
  0x20000, 0x40000 and 0x60000, then for a file `MLO` in an active FAT
  partition of an MBR disk.
- On a **GP device** it checks only the image header (size and load
  address) and copies SPL into on-chip SRAM. **It does not authenticate
  SPL.** Anyone with physical access can replace `MLO`, or hold S2 and boot
  their own SD card, and the ROM runs it.
- SD card (`board/bbb/genimage-sd.cfg`): no image at the raw offsets, so the
  ROM falls back to `MLO` on the FAT partition p1 (type 0xC, bootable).
- eMMC (`board/bbb/genimage-emmc.cfg`): `MLO` raw at 0x20000 and a second
  copy at 0x40000 (BSP-BOOT-06), `u-boot.img` raw at 0x60000.

## 2. SPL (MLO)

U-Boot 2026.10 SPL from `am335x_evm_defconfig`. In
`arch/arm/mach-omap2/am33xx/board.c` it disables WDT1, saves the ROM boot
parameters, reads the board ID EEPROM on I2C0 (`A335BNLT` is a Black),
raises the TPS65217 rails before the PLLs, programs the PLLs, initialises
DDR3L, and loads `u-boot.img` from FAT or raw sector 0x300.

- `u-boot.img` is a FIT holding U-Boot proper and the control DTBs of
  `CONFIG_OF_LIST`; SPL picks the DTB that matches the EEPROM name.
- **SPL does not verify `u-boot.img` cryptographically.** Whether
  `CONFIG_SPL_FIT_SIGNATURE` fits the SRAM budget is open (ADR-0011).
- Falcon mode is off (`CONFIG_SPL_OS_BOOT` unset in
  `board/bbb/uboot-bbb.fragment`), because it would skip U-Boot proper and
  with it the FIT check and the boot counter.

## 3. U-Boot proper

1. Re-arms WDT1 (`CONFIG_WDT_OMAP3`, `CONFIG_WATCHDOG_AUTOSTART`) so it
   runs until systemd opens `/dev/watchdog0`. SPL's own run is the only
   unguarded window.
2. Loads the environment from the SD card at 0x260000 and 0x280000
   (redundant, CRC per copy). Only `slot`, `upgrade_available` and
   `bootcount` are imported (ADR-0006); the rest is the compiled-in default.
3. Increments `bootcount` if a trial is running (ADR-0004), and runs
   `altbootcmd` instead of `bootcmd` once the count exceeds `bootlimit` (3).
4. The boot script (`board/common/uboot-env-common.txt`) builds `bootargs`
   from fixed strings, loads `/boot/fitImage` from the slot's ext4
   partition to 0x88000000, and runs `bootm 0x88000000#conf-gateway`.
5. A failed trial boot resets so that it is counted. On a normal boot, a
   slot whose FIT fails is followed by one try of the other slot without
   changing the environment.

**Out-of-tree U-Boot changes** (BSP-BOOT-02): none. `patches/uboot/` holds
only the source hash. `external.mk` adds two Buildroot hooks that copy
`gw-fit-pubkey.dtsi` and the QEMU control DTS into the U-Boot tree and name
QEMU's control DTB `u-boot.dtb`; no U-Boot source file is modified.

## 4. The signed kernel FIT

`bootm` with `CONFIG_FIT_SIGNATURE`:

1. Finds `conf-gateway` (node names with `@` are refused).
2. Reads `/signature` in the control DTB and, for every key with
   `required = "conf"`, verifies the configuration signature. The signature
   covers the configuration node, the image nodes it references and their
   hash values.
3. Loads `kernel-1` and `fdt-base`, checking each SHA-256.
4. Applies `fdt-dcan1`, `fdt-as7341` and `fdt-status` in the signed order.
5. Fixes up `/chosen` and jumps to the kernel at 0x82000000.

Legacy images and `bootz`, `booti`, `bootefi` are compiled out, so there is
no unsigned path to fall into. The FIT holds no initramfs yet (ADR-0005).

### Behaviour that the source shows and the docs do not

- **A tampered overlay is skipped, not fatal.** In U-Boot 2026.10,
  `boot_get_fdt_fit()` (`boot/image-fit.c`) prints that the load failed and
  continues with the next overlay when one overlay's data fails its hash.
  Unverified data is never applied, and the overlay *list* is covered by the
  configuration signature, so removing, reordering or swapping an overlay
  breaks the signature and nothing boots from that FIT. Changing one
  overlay's bytes therefore removes a feature (for example no `can0`) but
  injects nothing. On a trial boot the health check then fails and the slot
  rolls back. T-HIL-07 covers the list case; a modified overlay byte belongs
  next to it and can be tried first in QEMU with `qemu-gw-status.dtbo`.
- **A control DTB without `/signature` verifies nothing.**
  `fit_config_verify_required_keys()` returns success when the control DTB
  has no `/signature` node: no key means nothing is required, and unsigned
  FITs boot. A build change that dropped the include would therefore
  disable verified boot silently. That is why T-CI-06 checks the **built**
  `u-boot.dtb` for `/signature/key-gw-fit-2026` and `required = "conf"`,
  not only the committed `.dtsi`, and why `post-build.sh` runs
  `fit_check_sign` against the built `u-boot.dtb` and fails the build on
  error.

## 5. Kernel and root filesystem

The kernel mounts `root=PARTUUID=4757a7e5-02` or `-03` read-only. The
command line also carries `rauc.slot=A|B`, `panic=5` (so a panic becomes a
counted reboot) and the board console. Read-only is a mount option, not a
protection: the rootfs is not hash-verified. dm-verity with the root hash
inside the signed FIT is stretch goal S2. U-Boot 2026.10's FIT dm-verity
support needs a Linux FIT block driver that the pinned 7.3.4 tree does not
have, so the initramfs route is the planned one.

## 6. GP device, and what an HS device would change

The BeagleBone Black carries a GP AM3358. Every protection above assumes
the bootloader is genuine. An attacker with physical access can:

- replace `MLO` or `u-boot.img` with their own, carrying another FIT key or
  no check at all;
- hold S2 and boot their own SD card;
- write an older, validly signed slot image directly (FIT has no
  anti-rollback).

On an **HS** AM335x the ROM verifies an X.509 certificate in the boot image
against a key hash fused into the chip, so only a signed `MLO`
(`u-boot-spl_HS_MLO`, built with TI's SECDEV package and
`CONFIG_TI_SECURE_DEVICE`) would run, and JTAG stays locked unless the image
says otherwise. The root of trust would move into the ROM. SPL would then be
required to verify `u-boot.img` for the chain to hold. SECDEV needs an NDA
with TI, and HS parts are not fitted to a BeagleBone Black.

## 7. QEMU stand-in differences

- No ROM and no SPL: QEMU starts `u-boot.bin` with `-bios`.
- `qemu_arm` takes its devicetree from the prior stage (`OF_HAS_PRIOR_STAGE`).
  The control DTB (machine dump plus the key) is passed by
  `board/qemu/run-qemu.sh` with `-dtb`, so whoever starts QEMU chooses the
  key. Acceptable for an emulator, not for a product.
- Same FIT structure, key and configuration name; one overlay
  (`qemu-gw-status.dtbo`) instead of three.

## 8. Board checks (pending hardware)

- UART0 shows the SPL banner, the U-Boot banner, `gw: booting slot A`, the
  verification line with `sha256,rsa3072:gw-fit-2026+`, the kernel banner
  and the systemd target (T-HIL-02).
- A changed kernel byte is refused and the other slot is tried (T-HIL-06);
  a changed overlay list is refused (T-HIL-07); a stored `bootargs` is
  ignored (T-HIL-08).
- `fdtget` on the control DTB that SPL selected shows the key and
  `required = "conf"`.
- The eMMC boots from the second `MLO` copy when the first is corrupted
  (T-FI-06), once an eMMC variant exists (see `docs/recovery.md`).
- WDT1 keeps running from U-Boot proper until systemd owns it.
- SPL size with and without `CONFIG_SPL_FIT_SIGNATURE` (ADR-0011).
