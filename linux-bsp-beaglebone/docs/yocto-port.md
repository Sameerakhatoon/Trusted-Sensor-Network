# Porting the external tree to Yocto

ADR-0002 chose Buildroot. This page maps each piece of `br2-external/` to
its Yocto Project (OpenEmbedded) equivalent, so the design can be explained
in Yocto terms and ported if a product team required it (spec section 5.5,
ADR-02). It is a mapping, not a tested port: no Yocto build exists.

Layer names below are the usual community ones: `meta-arm` and `meta-ti`
for the SoC (or `meta-yocto-bsp`'s `beaglebone-yocto` machine), and
`meta-rauc` for RAUC. Check each against the Yocto release you use.

## Layer structure

A port would be one layer, `meta-gateway`, with this layout:

```
meta-gateway/
  conf/layer.conf
  conf/machine/bbb-gateway.conf  conf/machine/qemuarm-gateway.conf
  conf/distro/gateway.conf
  recipes-bsp/u-boot/            u-boot_%.bbappend, files/*.cfg, env
  recipes-kernel/linux/          linux-yocto_%.bbappend (or a linux-mainline recipe), *.cfg, patches
  recipes-core/images/           gateway-image.bb
  recipes-core/bundles/          gateway-bundle.bb (meta-rauc bundle class)
  recipes-gateway/               gatewayd, gw-status, as7341, bugdemo, rt-bench, gw-test-tools
  classes/gateway-fit.bbclass    (only if kernel-fitimage is not enough)
  wic/gateway-sd.wks  wic/gateway-emmc.wks
```

## Piece by piece

| Buildroot piece | Yocto equivalent | Notes |
|---|---|---|
| `external.desc`, `Config.in`, `external.mk` | `conf/layer.conf` and the layer's recipes | layer priority and `LAYERSERIES_COMPAT` replace the external tree's name |
| `configs/fragments/common.cfg` | `conf/distro/gateway.conf` | `DISTRO_FEATURES` (systemd), `INIT_MANAGER = "systemd"`, `IMAGE_FEATURES` (read-only-rootfs), security flags |
| `configs/fragments/bbb.cfg`, `qemu.cfg` | `conf/machine/bbb-gateway.conf`, `qemuarm-gateway.conf` | `UBOOT_MACHINE = "am335x_evm_defconfig"`, `KERNEL_DEVICETREE`, `SERIAL_CONSOLES`, `MACHINE_FEATURES` |
| `rt.cfg`, `debug-*.cfg` variants | separate machine or distro variants, or `KERNEL_FEATURES` and a `local.conf` multiconfig | Yocto usually expresses these as multiconfig builds |
| `tools/gen-defconfigs.sh` | not needed | Yocto composes configuration from layers natively |
| `BR2_TOOLCHAIN_EXTERNAL_BOOTLIN` | the Yocto-built toolchain, or an external toolchain layer | the toolchain changes; glibc version must still cover gatewayd |
| `board/common/linux-base.fragment`, `bbb/linux-bbb.fragment`, `qemu/linux-qemu.fragment` | `SRC_URI += "file://*.cfg"` in `linux-*.bbappend` | kernel config fragments work the same way |
| `linux-rt.fragment`, `linux-debug.fragment` | `.cfg` fragments selected per variant | `linux-yocto` also offers `-rt` kernel types; with mainline 7.3 a fragment is simpler |
| `patches/linux/0001` to `0006`, `0101` | `SRC_URI += "file://0001-...patch"` in the kernel bbappend | the AS7341 series and the gateway DTS patch apply unchanged |
| `patches/linux/linux.hash`, `patches/uboot/uboot.hash` | `SRC_URI[sha256sum]` in the recipes | |
| `board/common/uboot.fragment`, `bbb/uboot-bbb.fragment` | `SRC_URI += "file://*.cfg"` in `u-boot_%.bbappend` | U-Boot recipes accept config fragments |
| `board/*/uboot-env*.txt` (default environment) | `UBOOT_ENV`-style files, or `CONFIG_ENV_SOURCE_FILE` set from a fragment | the boot logic lives in the compiled-in environment either way |
| `external.mk` hook copying `gw-fit-pubkey.dtsi` into U-Boot | `do_configure:prepend` in the U-Boot bbappend, or `UBOOT_SIGN_ENABLE` with `UBOOT_MKIMAGE_DTCOPTS` | Yocto's `uboot-sign` class can also inject the key while building, which removes the chicken-and-egg workaround |
| `board/bbb/fit/gateway.its` and the signing in `post-build.sh` | `KERNEL_CLASSES += "kernel-fitimage"`, `UBOOT_SIGN_ENABLE = "1"`, `UBOOT_SIGN_KEYDIR`, `UBOOT_SIGN_KEYNAME`, `FIT_SIGN_ALG = "rsa3072"`, `FIT_HASH_ALG = "sha256"` | `kernel-fitimage` generates its own `.its`; overlays go in through `KERNEL_DEVICETREE` (`.dtbo`); confirm it signs configurations with the overlay list |
| `fit_check_sign` in `post-build.sh` | a `do_deploy:append` or image post-process command | |
| `post-build.sh` (os-release, fstab, `fw_env.config`, RAUC config) | `os-release` bbappend, `base-files` bbappend, `libubootenv` or `u-boot-fw-utils` config, `rauc-conf` bbappend | |
| `rootfs-overlay/` | small recipes per component, or `ROOTFS_POSTPROCESS_COMMAND` | Yocto discourages one big overlay; each unit and script belongs to the recipe that owns it |
| `users.table` | `inherit useradd` with `USERADD_PARAM` and `GROUPADD_PARAM` | `gatewayd` user, `gwadmin` group |
| `genimage-sd.cfg`, `genimage-emmc.cfg` (`post-image.sh`) | `wic` kickstart files (`gateway-sd.wks`, `gateway-emmc.wks`) | raw offsets for the environment and the second `MLO` copy need `part --no-table --offset` entries; the MBR disk signature is set with `bootloader --ptable msdos` plus a `--diskid` option where supported |
| `mkenvimage` call in `post-image.sh` | `u-boot-env` image or a wic raw part fed by `mkenvimage` | |
| RAUC `system.conf.in`, keyring, `uboot-backend.sh`, `check-version.sh` | `rauc-conf.bbappend` with `system.conf`, `ca.cert.pem`, and the scripts | `meta-rauc` supports `bootloader=custom` the same way |
| RAUC bundle in `post-image.sh` | a bundle recipe with `inherit bundle`, `RAUC_BUNDLE_FORMAT = "verity"`, `RAUC_BUNDLE_SLOTS = "rootfs"`, `RAUC_KEY_FILE`, `RAUC_CERT_FILE` | the bundle version comes from `RAUC_BUNDLE_VERSION` |
| `package/gatewayd` (CMake) | `gatewayd_git.bb` with `inherit cmake systemd useradd` | `DEPENDS = "openssl sqlite3 mosquitto"` |
| `package/gw-status`, `as7341`, `bugdemo` (out-of-tree modules) | recipes with `inherit module` | the in-tree AS7341 build comes from the kernel patches; the module recipe is for development only |
| `package/rt-bench`, `gw-test-tools` | plain recipes; `gw-test-tools` only in a test image | |
| `BR2_REPRODUCIBLE`, `BR2_DOWNLOAD_FORCE_CHECK_HASHES` | reproducible builds are default in recent Yocto; `SRC_URI` checksums are mandatory | Yocto's own `reproducible` QA test compares two builds |
| `make legal-info` | `INHERIT += "archiver"`, the `license` class output | |
| `make show-info` and `utils/generate-cyclonedx` | `INHERIT += "create-spdx"` (SPDX, not CycloneDX) | convert if CycloneDX is required |
| `support/scripts/cve-check` | `INHERIT += "cve-check"` | same NVD-based matching through CPE identifiers |
| `tools/br-make.sh` (keys from the environment) | `local.conf` or `site.conf` variables pointing at the key directory; `BB_ENV_PASSTHROUGH_ADDITIONS` | keys stay outside the layer |

## What would change in the design

- The FIT signing step moves from a shell script into the kernel and U-Boot
  recipes. The key handling rule stays: keys outside the repo, the build
  fails without them.
- Yocto's `uboot-sign` class can build U-Boot after the key is known, so
  the committed public `.dtsi` (ADR-0005) becomes optional.
- The rootfs overlay splits into per-recipe files, which makes ownership
  clearer but the tree larger.
- Package feeds would exist but would not be used on the target: updates
  stay whole-rootfs RAUC bundles (ADR-0003).
