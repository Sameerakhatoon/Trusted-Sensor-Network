# ADR-0001: Mainline U-Boot and mainline Linux, not a vendor BSP

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-01, requirements BSP-BOOT-02 and BSP-BOOT-03

## Context

A BeagleBone Black can run three software stacks: TI's Processor SDK
(TI kernel and U-Boot trees), BeagleBoard's `ti-arm32` kernel with its
overlay set, or mainline (U-Boot `am335x_evm_defconfig`, kernel
`omap2plus_defconfig` with `am335x-boneblack.dts`). Buildroot's own
`beaglebone_defconfig` has moved back to mainline. Every driver the gateway
needs is mainline: `c_can_platform` (`ti,am3352-d_can`), `i2c-omap`,
`gpio-omap`, the OMAP MMC host, `cpsw` and `omap_wdt`.

PREEMPT_RT for 32-bit ARM reached mainline in Linux 7.1. The 6.12 and 6.18
longterm kernels cannot select `PREEMPT_RT` on ARM, so the RT study of
spec section 6.11 needs a 7.x kernel.

The AS7341 driver (ADR-0009) is written as an upstream series, so it must
apply to a mainline tag.

## Decision

- U-Boot 2026.10 for SPL and U-Boot proper, from `am335x_evm_defconfig`
  plus `board/common/uboot.fragment` and `board/bbb/uboot-bbb.fragment`.
- Linux 7.3.4 from `omap2plus_defconfig` plus
  `board/common/linux-base.fragment` and a board fragment.
- Buildroot 2026.02.3 builds both (ADR-0002).

## Where the repo differs from the spec

- **One kernel for both boards.** The spec left the QEMU kernel open. The
  repo uses Linux 7.3.4 with `omap2plus_defconfig` for the QEMU `virt`
  stand-in as well: `omap2plus` is a multi-platform ARMv7 configuration, and
  `board/qemu/linux-qemu.fragment` only adds the virt machine's devices
  (`ARCH_VIRT`, PCI host, PL011, sdhci-pci, `kvaser_pci`, `gpio-sim`). Code
  shared with the board is therefore built with the same configuration in
  both places (`configs/fragments/qemu.cfg`).
- **Exact pins.** The spec said "latest 7.3.y"; the repo pins 7.3.4. The
  kernel hash in `patches/linux/linux.hash` comes from kernel.org's signed
  `sha256sums.asc`. The U-Boot hash in `patches/uboot/uboot.hash` was
  computed locally from the copy on sources.buildroot.net, because
  ftp.denx.de was unreachable from the build machine. It must
  be rechecked against ftp.denx.de when that is reachable.
- **QEMU U-Boot.** The stand-in uses `qemu_arm_defconfig` plus
  `board/qemu/uboot-qemu.fragment`; see ADR-0005 for its control DTB.

## Alternatives considered

- TI Processor SDK: older kernels and vendor patches; an upstream series
  cannot be developed against it.
- BeagleBoard kernel: a good overlay set, but the IIO series must apply to
  mainline.
- A 6.18 longterm kernel: no `PREEMPT_RT` on 32-bit ARM.

## Consequences

- The overlays are the repo's own (`kernel/overlays/`); there is no
  `cape-universal` pinmux helper.
- SGX graphics and PRU firmware stay out of scope.
- The kernel moves to the 2026 longterm release once kernel.org designates
  it; the AS7341 series is rebased at that point.
- Nothing in this ADR has run on the board yet. Bring-up on hardware is
  milestone M1 (Mh): T-HIL-01 and T-HIL-02, pending hardware.

## References

- Spec 04, sections 5.5 (ADR-01), 6.1, 6.2 and 6.11.
- `br2-external/configs/fragments/common.cfg`, `bbb.cfg`, `qemu.cfg`.
