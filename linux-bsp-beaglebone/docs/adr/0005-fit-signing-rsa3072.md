# ADR-0005: FIT signing with RSA-3072 and SHA-256, configurations signed and required

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-05, requirements VB-FIT-01 to VB-FIT-06

## Context

U-Boot verifies FIT signatures with RSA or ECDSA keys stored under
`/signature` in its control DTB. Signing the configuration, not only the
images, binds the kernel, the base DTB and the overlay list together, so a
signed old DTB cannot be paired with a signed new kernel. U-Boot FIT has no
Ed25519, so the gateway's boot keys differ in algorithm from the node keys
of repo 2 (an accepted difference in `00-index.md`).

## Decision

- `algo = "sha256,rsa3072"` on `configurations/conf-gateway/signature-1`,
  `sign-images = "kernel", "fdt"`, key name `gw-fit-2026`.
- The key node in the control DTB carries `required = "conf"`.
- `CONFIG_FIT_SIGNATURE`, `CONFIG_RSA`, `CONFIG_RSA_VERIFY` on;
  `CONFIG_LEGACY_IMAGE_FORMAT`, `bootz`, `booti`, `bootefi` and the bootstd
  defaults off, so the signed FIT is the only way to start a kernel.
- Node names use hyphens (`kernel-1`), never unit addresses, because unit
  addresses were part of CVE-2021-27138.
- Padding is PKCS#1 v1.5 (the `.its` has no `padding` property). RSASSA-PSS
  is not enabled; the spec asked for this to be recorded.

## Where the repo differs from the spec

- **`CONFIG_FIT_REQUIRE_CONFIG_SIGS` does not exist in U-Boot 2026.10.**
  The policy is data, not a Kconfig option: `required = "conf"` on the key
  node, enforced by `fit_config_verify_required_keys()` in
  `boot/image-fit-sig.c`. `tools/pki/mk-fit-key.sh` refuses to finish
  without that line, and `test_key_requires_configurations` checks the
  committed `.dtsi`. Because a control DTB with no `/signature` node
  requires nothing, the check that matters is on the built DTB (T-CI-06,
  see `docs/boot-chain.md`).
- **No initramfs in the FIT yet.** VB-FIT-01 names a `ramdisk`. The root
  filesystem is mounted directly, so the FIT holds the kernel, the base DTB
  and three overlays. An initramfs arrives with dm-verity (stretch goal
  S2), and it will then be added to `sign-images`.
- **How the key reaches U-Boot.** `mk-fit-key.sh` signs a throwaway FIT
  against an empty DTB with `mkimage -K`, keeps only the `/signature` node
  and writes `board/common/fit/gw-fit-pubkey.dtsi`.
  `CONFIG_DEVICE_TREE_INCLUDES` appends it to every control DTB U-Boot
  builds; `post-build.sh` runs `fit_check_sign` against the built
  `u-boot.dtb` and fails the build on error.
- **QEMU control DTB.** `qemu_arm` selects `OF_HAS_PRIOR_STAGE` with no
  prompt and refuses `OF_SEPARATE`. The control DTB (a dump of the exact
  QEMU machine plus the key) is built anyway and handed over with
  `-dtb` by `board/qemu/run-qemu.sh`. Whoever starts QEMU chooses that DTB,
  so the emulator is weaker than the board by design.
- **Private key storage.** VB-FIT-06 asks for an encrypted PEM or a PKCS#11
  token. `mk-fit-key.sh` writes an unencrypted PEM with mode 0600 under
  `~/.gw-keys/fit/`, outside the repo. Moving to `mkimage -N pkcs11` is the
  documented upgrade and is open.

## Alternatives considered

- ECDSA P-256: smaller signatures and equally sound. RSA was chosen because
  more U-Boot boards and guides use it.
- Image-only signatures: rejected; they allow mix-and-match attacks.

## Consequences

- Rotation uses a second key node and `required-mode = "any"` during the
  transition; revocation is removing the key and reflashing the bootloader
  on the bench. There is no runtime revocation in U-Boot FIT.
- FIT has no anti-rollback; see `docs/threat-model.md`.
- Tests: T-UB-01 to T-UB-04 in the U-Boot sandbox and T-QEMU-03 are written,
  not yet run (the sandbox build has not completed). T-HIL-05 to T-HIL-07
  are pending hardware.

## References

- Spec 04, sections 5.5 (ADR-05) and 6.4; U-Boot 2026.10
  `doc/usage/fit/signature.rst`, `boot/image-fit-sig.c`, `dts/Kconfig`.
