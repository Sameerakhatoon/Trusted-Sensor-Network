# ADR-0003: RAUC with a custom U-Boot backend, not SWUpdate

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-03, requirements OTA-AB-01 to OTA-AB-10

## Context

The gateway needs A/B root filesystem slots, signed bundles, and an
automatic return to the old slot when a new one does not prove healthy.

- RAUC is slot based by design, requires signed bundles (X.509 and CMS),
  keeps a keyring of trusted CA certificates, offers a D-Bus service and
  `rauc status mark-good`, and recommends its `verity` bundle format.
- SWUpdate is a general update agent with handlers, Lua hooks, signed images
  and a hawkBit client. Its general case is a single copy updated from an
  initrd, with dual copy as a configuration.

RAUC's documented U-Boot integration keeps its own variables (`BOOT_ORDER`,
`BOOT_A_LEFT`, `BOOT_B_LEFT`) and a script that decrements them. That is the
more common choice. The spec requires U-Boot's own counter (`bootcount`,
`bootlimit`, `altbootcmd`; ADR-0004), which many non-RAUC products use.

## Decision

RAUC 1.15.2 (the version Buildroot 2026.02.3 ships) with `bootloader=custom`
and `/usr/lib/rauc/uboot-backend.sh`, which maps RAUC's five calls onto the
three environment variables U-Boot imports:

| RAUC call | Environment action |
|---|---|
| `get-primary` | print `slot` (anything but `B` is `A`) |
| `set-primary X` | record X as the trial slot in `/data/rauc/uboot-backend.trial`, then `slot=X upgrade_available=1 bootcount=0` in one `fw_setenv -s` |
| `get-state X` | `bad` while X is primary and on trial, or when X is the recorded trial slot and no longer primary (rolled back); else `good` |
| `set-state X good` | only for the booted slot: `upgrade_available=0 bootcount=0`, and forget X as the trial slot |
| `set-state X bad` | if X is primary: `slot=<other> upgrade_available=0 bootcount=0` |
| `get-current` | `rauc.slot=` from `/proc/cmdline` |

One `fw_setenv -s` per change means the redundant environment is written
once, so a power cut leaves the old or the new values (OTA-AB-07).

The environment alone cannot tell a rolled-back slot from the old slot of a
successful update: after U-Boot's `altbootcmd` both read
`slot=<other> upgrade_available=0`. The trial record on `/data` is what lets
`rauc status` report the failed slot `bad` (T-HIL-11/12). It is written
before the environment, so a power cut between the two leaves a slot that
reads `bad`, the safe answer for an install that did not finish.

## Three findings fixed before the first boot

Reading the RAUC 1.15.2 source found three mistakes in the first draft, before
anything was committed. Commit, the first commit of the backend, the
version hook and `gw-health`, already has all three fixes; its message records
them:

1. `statusfile=per-slot` together with `data-directory` stops RAUC from
   starting. `system.conf.in` now sets only `data-directory=/data/rauc`.
2. `RAUC_MF_VERSION` is not passed to system handlers such as
   `pre-install`, so the version hook would have refused every bundle.
   `check-version.sh` now reads the version from the mounted bundle's
   manifest.
3. `gw-health` first marked every boot good. That wrote the environment on
   normal boots (against ADR-0004) and could reboot-loop a good slot with a
   sensor or CAN cable unplugged, because uncounted reboots never roll back.
   `gw-health` now judges only trial boots (`upgrade_available=1`).

## Other differences from the spec

- Slot devices are `/dev/mmcblk0p2` and `/dev/mmcblk0p3`; MBR has no part
  labels. That both boards name the SD card `mmcblk0` is an assumption to
  confirm on the BeagleBone (pending hardware).
- `check-crl=false` in `[keyring]`: the spec suggested short-lived leaf
  certificates plus a CRL. No CRL is published yet; revocation of a RAUC
  signing leaf is therefore by reissuing the keyring.
- `bundle-formats=-plain`: only `verity` bundles install.

## Alternatives considered

- RAUC's native U-Boot scheme with U-Boot's counter as an outer guard: the
  documented fallback if the custom backend had fought back. Not needed.
- SWUpdate: more general than this gateway needs, and its certificate model
  would not reuse the PKI tooling of `tools/pki/`.

## Consequences

- The backend is tested on the host against a fake `fw_setenv` that counts
  writes (T-HOST-30, Me passes). The whole flow in QEMU (T-QEMU-04, T-QEMU-05)
  is written, not yet run. On the board it is T-HIL-09 to T-HIL-13, pending
  hardware.
- See `docs/recovery.md` for the case where both slots are broken.

## References

- Spec 04, sections 5.5 (ADR-03) and 6.5; RAUC 1.15.2 `docs/integration.rst`.
- `br2-external/board/common/rauc/system.conf.in`,
  `rootfs-overlay/usr/lib/rauc/`, `rootfs-overlay/usr/libexec/gw-health`.
