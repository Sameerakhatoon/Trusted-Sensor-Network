# ADR-0011: SPL FIT signature checking of u-boot.img is deferred until the SPL size is measured

- Status: Proposed
- Date: 
- Spec: section 6.4, requirement VB-FIT-08; section 6.1 (SRAM budget)

## Context

On the BeagleBone the chain is ROM, SPL (`MLO`), U-Boot proper
(`u-boot.img`, itself a FIT holding U-Boot and its control DTBs), then the
signed kernel FIT. U-Boot proper checks the kernel FIT (ADR-0005). Nothing
checks `u-boot.img` cryptographically: SPL loads it as a FIT without a
signature.

`CONFIG_SPL_FIT_SIGNATURE` would let SPL verify `u-boot.img` with an RSA
key in SPL's own DTB, extending the chain one link down. It costs RSA, hash
and FIT signature code inside SPL. SPL runs from on-chip SRAM, and the ROM
loads it into a download area of roughly 109 KiB (0x1B400 bytes per the
book's reading of the TRM memory map; confirm against TRM chapter 26 for
the silicon revision). `am335x_evm` already fills much of that area.

VB-FIT-08 says SPL should verify `u-boot.img` if it still fits, and that
the measured overrun and the decision go into an ADR if it does not.

## Proposed decision

Keep `CONFIG_SPL_FIT_SIGNATURE` off for now, and decide once both SPL sizes
are measured on a real build:

1. Build `bbb_gateway_defconfig` and record the size of `u-boot-spl.bin`
   and `MLO`, plus the `.bss` and stack use that SPL needs in SRAM.
2. Build again with `CONFIG_SPL_FIT_SIGNATURE=y` (and the SPL RSA and SHA
   options it selects), the key included in SPL's DTB, and record the same.
3. Compare both with the limit the build enforces for this board
   (`CONFIG_SPL_MAX_SIZE` and the SRAM layout) and with the TRM.
4. If it fits with margin: enable it, add a T-UB style refusal test for a
   tampered `u-boot.img`, and set this ADR to Accepted with the numbers.
5. If it does not: record the overrun in bytes here, set this ADR to
   Accepted with "off", and keep the residual in `docs/threat-model.md`.

`board/bbb/uboot-bbb.fragment` points at this file and leaves the option
off.

## What it would and would not buy on this GP device

- It would stop an attacker who replaces only `u-boot.img` (for example
  with one that carries a different FIT key or none).
- It would not close the GP gap: the ROM does not authenticate `MLO`, so an
  attacker who can replace `u-boot.img` can replace `MLO` too, or hold S2
  and boot their own card. SPL signature checking is defence in depth and
  practice for an HS device, where the ROM would verify a signed `MLO`.

## Alternatives considered

- Enable it now and accept a build failure if it overflows: the overflow
  would hide which features had to go.
- Trim SPL (drop unused boot devices or the EEPROM probe) to make room: a
  possible outcome of step 5, decided only with numbers.

## Consequences

- Until measured, `docs/boot-chain.md` lists `u-boot.img` as not verified.
- The measurement needs only a build (T-CI-04, SPL size report), not the
  board; no BeagleBone image has been built yet.
- A failsafe bootloader update (redundant raw `MLO` copies) is a separate
  stretch goal; it does not depend on this ADR.

## References

- Spec 04, sections 6.1, 6.4 (VB-FIT-08) and 7.5.
- U-Boot 2026.10 `common/spl/Kconfig`, `doc/usage/fit/signature.rst`,
  `doc/board/ti/am335x_evm.rst`.
- TI AM335x TRM (SPRUH73), chapter 26, "Initialization".
