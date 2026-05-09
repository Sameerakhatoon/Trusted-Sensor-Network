# Reproducible builds

BSP-BR-06 requires that two clean builds of one commit with
`BR2_REPRODUCIBLE=y` give byte-identical rootfs images, or that every
difference is listed and explained here. The test is T-CI-10.

**Status: T-CI-10 has not run.** No BeagleBone image has been built yet, and
the QEMU build has produced U-Boot only. This page describes what the repo
does for reproducibility and what to compare; the "Differences found"
section is empty until the first comparison.

## What the repo does

### Inputs are pinned

- `BR2_DOWNLOAD_FORCE_CHECK_HASHES=y` (`configs/fragments/common.cfg`):
  every download must match a recorded hash.
- Linux 7.3.4: `patches/linux/linux.hash`, taken from kernel.org's signed
  `sha256sums.asc`.
- U-Boot 2026.10: `patches/uboot/uboot.hash`, computed locally from the
  copy on sources.buildroot.net because ftp.denx.de was unreachable on
 . To recheck against ftp.denx.de.
- Buildroot 2026.02.3, fetched by `tools/br-fetch.sh`.
- Vendored contracts from repos 2 and 3 are pinned by commit in
  `gatewayd/third_party/PINNED`, and `tools/sync-contracts.sh --check`
  fails on drift.

### Build-time variation is removed

- `BR2_REPRODUCIBLE=y` (`common.cfg`). Buildroot then exports
  `SOURCE_DATE_EPOCH`, from the last commit date of the Buildroot tree (or
  its release date outside git), and fixes the kernel's
  `KBUILD_BUILD_USER`, `KBUILD_BUILD_HOST`, `KBUILD_BUILD_VERSION` and
  `KBUILD_BUILD_TIMESTAMP` from it.
- **The signed FIT.** `post-build.sh` runs `mkimage` with
  `SOURCE_DATE_EPOCH` set, so the FIT's `timestamp` property is fixed. The
  signature is RSA PKCS#1 v1.5 (ADR-0005), which is deterministic: the same
  key over the same data gives the same signature. The signature node also
  records a signing time and signer fields, which come from the same
  environment; confirm on the first comparison that they are stable.
- **`post-image.sh`** derives its build stamp from `SOURCE_DATE_EPOCH`
  (`date -u -d "@${SOURCE_DATE_EPOCH:-0}"`), not from the clock.
- **The kernel patch series.** `tools/kernel-series.sh` exports the AS7341
  series with fixed `format-patch` options (no signature, zero commit hash,
  full index, a fixed subject prefix) and dates the cover letter like the
  last patch. Its output is byte-identical between runs, and `--check`
  fails when the committed series differs from what the kernel worktree
  produces (T-CI-12, passing locally).
- **Generated sources.** `gatewayd/gen/can_table.c` is generated from
  `can_ids.yaml` and committed; `gen_can_table.py --check` fails when it is
  stale (a ctest case). The defconfigs are generated from fragments and
  `gen-defconfigs.sh --check` fails when stale (T-CI-05).

### Inputs that change on purpose

- `git describe --tags --dirty --always` gives the version written to
  `/etc/os-release` (`VERSION_ID`), to the RAUC bundle and to the own
  packages. Two builds of the same commit agree; a dirty tree does not
  agree with a clean one, by design.
- `BR2_CCACHE=y` must not change output; ccache returns the objects a
  compile would produce.

### Expected to differ, and how to compare

- **The RAUC bundle signature.** The bundle is signed with an ECDSA P-256
  leaf through CMS. ECDSA signatures are normally randomised, and CMS adds a
  signing time. The bundle's payload (the squashfs and the verity data) is
  compared instead, and the signature is checked to verify over it.
- **Anything signed with a different key.** CI builds use a published test
  key; compare builds signed with the same key.

## How to run the comparison (T-CI-10)

1. Two clean checkouts of the same commit in **different directories**
   (Buildroot's output paths then differ, which is what exposes path leaks).
2. `tools/br-make.sh bbb_gateway_defconfig` in each, with the same test keys.
3. Compare `images/rootfs.ext4`, `images/fitImage`, `images/MLO`,
   `images/u-boot.img`, `images/sdcard.img` and the bundle payload with
   `cmp`, and with `diffoscope` where they differ.
4. Record every difference below with its cause and whether it is fixed or
   accepted.

## Differences found

None recorded yet; T-CI-10 has not run.

| Artifact | Difference | Cause | Fixed or accepted |
|---|---|---|---|
| | | | |

## References

- Spec 04, sections 6.2 (BSP-BR-06), 6.14 and 7.4 (stage 7).
- Buildroot 2026.02.3 manual, "Reproducible builds".
- reproducible-builds.org, `SOURCE_DATE_EPOCH` specification.
