# ADR-0002: Buildroot, not Yocto

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-02, requirements BSP-BR-01 to BSP-BR-08

## Context

The gateway ships one firmware image with A/B root filesystem slots. It
needs a cross toolchain, a kernel and U-Boot from fragments, a rootfs with
systemd, RAUC, a signed FIT, an SD image, an SBOM and a CVE report, all from
one command and reproducibly.

| Criterion | Buildroot | Yocto / OpenEmbedded |
|---|---|---|
| Learning curve and build time | Kconfig and Make; a BBB image in well under an hour with an external toolchain | BitBake, layers, recipes and bbappends; the first build takes hours |
| Output | one image, no package manager on target | a distribution with package feeds and an SDK |
| Reproducibility | `BR2_REPRODUCIBLE`, hashes for every download, a yearly LTS branch | strong (sstate, hash equivalence), heavier machinery |
| A/B updates | RAUC and SWUpdate packages, integrated in the external tree | `meta-rauc` and `meta-swupdate` layers |
| SBOM and CVE | `legal-info`, `show-info`, `utils/generate-cyclonedx`, `support/scripts/cve-check` | SPDX output and the `cve-check` class |

## Decision

Buildroot 2026.02.3 (the 2026.02.x LTS branch) with a `BR2_EXTERNAL` tree,
`br2-external/`, so the Buildroot tree is never edited.

## How it is implemented

- Seven defconfigs: `bbb_gateway_defconfig`, `bbb_gateway_preempt_defconfig`,
  `bbb_gateway_rt_defconfig`, `bbb_gateway_debug_defconfig`,
  `qemu_arm_gateway_defconfig`, `qemu_arm_gateway_rt_defconfig` and
  `qemu_arm_gateway_debug_defconfig`. The spec listed four; the QEMU debug
  variant was added so KASAN and lockdep can run in QEMU first (spec 8a,
  M11 Me), the QEMU RT variant for the cyclictest smoke test, and the
  `CONFIG_PREEMPT` board variant so the latency study has its three kernels
  (RT-LAT-01).
- The defconfigs are generated, not edited: `tools/gen-defconfigs.sh`
  concatenates `configs/fragments/common.cfg`, a board fragment (`bbb.cfg`,
  `qemu.cfg`) and a variant fragment (`preempt.cfg`, `rt.cfg`, `rt-qemu.cfg`,
  `debug-bbb.cfg`, `debug-qemu.cfg`). `--check` fails when a committed defconfig is stale,
  and `test/host/test_config_lint.py` runs it (BSP-BR-08, T-CI-05).
- Kernel and U-Boot configuration is defconfig plus fragments only
  (BSP-BR-02).
- `tools/br-make.sh` wraps every build: `nice` and `flock`, a shared
  download directory and ccache, a `PATH` with the Windows directories that
  WSL adds removed (Buildroot rejects spaces in `PATH`), and a refusal to
  start without the signing keys (BSP-BR-07).

## Alternatives considered

- Yocto: the larger industry footprint, but far more machinery for one
  image. `docs/yocto-port.md` maps each piece of the external tree to its
  Yocto equivalent, because the question comes up in interviews.
- A hand-built rootfs: no SBOM, no licence manifest, no reproducibility.

## Consequences

- No package feeds; every update is a whole-rootfs RAUC bundle (ADR-0003),
  which is the intended update model anyway.
- `BR2_GLOBAL_PATCH_DIR` points at `br2-external/patches/`, which holds the
  kernel and U-Boot source hashes and the AS7341 series as Buildroot applies
  it (ADR-0009).
- Build status as of this ADR: the QEMU image build was started and has
  produced U-Boot only; no BeagleBone image has been built yet. T-CI-04 and
  T-CI-10 are not started, and there is no CI workflow in the repo yet
  (spec 7.4). See `docs/requirements.md`.

## References

- Spec 04, sections 5.5 (ADR-02), 6.2 and 7.4.
- Buildroot manual, "Keeping customizations outside of Buildroot".
