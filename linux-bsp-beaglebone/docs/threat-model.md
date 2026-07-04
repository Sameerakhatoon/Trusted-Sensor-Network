# Threat model

The STRIDE summary of spec section 5.6, updated to what the repo implements
as of. Each mitigation names the file that implements it and
the test that proves it, with that test's status (see
`docs/requirements.md`). Nothing here has been tested on the board yet.

## Assets

| Asset | Where it lives |
|---|---|
| Gateway boot chain: SPL, U-Boot, kernel FIT | SD card p1 and each slot's `/boot/fitImage`; eMMC raw area |
| Root filesystem slots A and B | p2 and p3, ext4, read-only at runtime |
| Telemetry and update history | `/data/gatewayd/telemetry.db` (p4) |
| Node images in transit | gatewayd memory, then the CAN bus |
| FIT signing key `gw-fit-2026` (RSA-3072) | developer machine, `~/.gw-keys/fit/` |
| RAUC CA and signing leaf (ECDSA P-256) | developer machine, `~/.gw-keys/pki/` |
| Offline root CA (ECDSA P-384) | developer machine, meant for offline storage |
| MQTT device key (ECDSA P-256) | `/data/gatewayd/mqtt.key`, mode 0600 |
| Node root public keys | `/etc/gatewayd/node-keys/root0.pub` to `root2.pub` |

## Trust boundaries

1. Physical access to the board, its SD card and its headers.
2. The CAN bus (any device can transmit any identifier).
3. Ethernet: SSH, MQTT, bundle download.
4. The developer machine, which holds every private key.

## STRIDE table

| Threat | Example | Mitigation as implemented | Evidence and status | Residual risk |
|---|---|---|---|---|
| Spoofing | a rogue device on CAN sends frames as node 3 | none at CAN level; repo 3's E2E byte (4-bit counter, CRC-8 over identifier and data) catches stale, repeated and corrupted frames; unknown identifiers and wrong DLCs are counted per node (`nodes.c`, `decode.c`) | T-HOST-02 to T-HOST-05 pass on the host | E2E is not authentication: anyone who knows the CRC can forge frames. No explicit identifier-collision or rate-anomaly detector exists yet. SecOC-style MACs are a stretch goal shared with repos 2 and 3 |
| Spoofing | a second tester on the bus answers or interferes with an update | responses that do not match the request in flight are counted as unexpected; the update aborts on a wrong bsc after retries | T-HOST-15, T-HOST-16 pass | the node accepts any tester; repo 2's optional 0x27 SecurityAccess is the fix on the node side |
| Spoofing | a fake broker, or a fake gateway on MQTT | mutual TLS through libmosquitto, broker verified against the private MQTT CA only, client certificate presented (`uplink.c`); `sign-csr.sh` enforces the certificate policy | T-HOST-23 passes; T-QEMU-11 not started; T-HIL-40 to T-HIL-42 pending hardware | MQTT CA key compromise |
| Tampering | replaced kernel, DTB or overlay set on the SD card | signed FIT, configuration signed with `sha256,rsa3072`, `required = "conf"`, no legacy or raw boot commands (ADR-0005) | `fit_check_sign` in every build; T-UB-01 to T-UB-04 and T-QEMU-03 written, not yet run; T-HIL-05 to T-HIL-07 pending hardware | SPL and `u-boot.img` are not verified (GP device, ADR-0011); a changed overlay byte removes that overlay instead of stopping the boot (`docs/boot-chain.md`) |
| Tampering | control DTB built without the key | a DTB without `/signature` would accept unsigned FITs; `post-build.sh` fails the build if the FIT does not verify against the built `u-boot.dtb` | T-CI-06 not started as a CI job | a hand-built U-Boot can drop the key; physical access defeats this anyway on GP |
| Tampering | edited U-Boot environment (`bootargs`, `bootcmd`) | writeable list of `slot`, `upgrade_available`, `bootcount` only; `bootlimit` fixed; `BOOTDELAY=-2`; `bootargs` rebuilt from fixed strings (ADR-0006) | T-CI-13 passes on the host; T-HIL-08 pending hardware | the stored environment can still pick the other signed slot or start a trial; a debug U-Boot is open by design |
| Tampering | files changed inside a rootfs slot with the card in a PC | rootfs mounted read-only; RAUC verifies bundles at install time | none at boot | no dm-verity (stretch goal S2): a modified `/usr/bin/gatewayd` boots |
| Tampering | a malicious node image pushed through the gateway | two-stage verification before any traffic, with repo 2's own `image_verify()` and OpenSSL Ed25519; anti-rollback against the node's floors read from DID 0xFD00; the node verifies again (`imgverify.c`, `docs/uds-tester.md`) | T-HOST-18 to T-HOST-22 pass; T-QEMU-09 written, not yet run; T-HIL-14 pending hardware | repo 2's key handling; the hardware revision check uses a configured value, not one read from the node |
| Tampering | a malicious RAUC bundle | CMS signature chained to the RAUC CA in `/etc/rauc/keyring.pem`; `compatible` must be `gateway-bbb`; `verity` format only | T-QEMU-04 written, not yet run; T-HIL-10 pending hardware | RAUC signing key compromise; `check-crl=false`, so a leaked leaf is revoked only by shipping a new keyring |
| Repudiation | who installed which bundle, which node image | RAUC logs to journald; gatewayd stores each node update with image SHA-256, version, security counter, result and last NRC in the `updates` table and logs `UPDATE_START` and `UPDATE_RESULT`; an MQTT event per result when the uplink is on | T-HOST-06, T-HOST-11 pass | logs live on the device and can be erased with physical access |
| Information disclosure | MQTT private key read from the SD card | key generated on the device by `gwctl`, stored in `/data/gatewayd` with mode 0600 under `umask 077`, owned by the `gatewayd` user | code review only | no hardware key store on the BBB; physical access reads the card |
| Information disclosure | private signing keys leak from the repo or the image | keys live in `~/.gw-keys`, never in the repo; builds read them from the environment and fail without them; only the public `.dtsi` is committed | T-SA-06 (secret scan) not started | the FIT key is an unencrypted PEM (mode 0600), not on a PKCS#11 token as VB-FIT-06 asks |
| Denial of service | CAN flooding, bus-off | `restart-ms 100` and `berr-reporting on` (`gw-can-up`); error frames update the controller state and counters (`can_port.c`); the store keeps a bounded RAM ring; other functions keep running | T-HOST-05 passes; T-FI-07 and T-HIL-16, T-HIL-17 pending hardware | a physical bus attack stops the link |
| Denial of service | a node that answers NRC 0x78 forever | pending total capped at 60 s, then abort and reset (`uds_client.c`) | T-HOST-12 passes | none significant |
| Denial of service | a good slot reboot-loops because a cable is unplugged | `gw-health` judges only trial boots; a normal boot never reboots on a failed check | T-HOST-30 covers the backend, not `gw-health`; T-HIL-12 pending hardware | a degraded good slot keeps running degraded, by design |
| Denial of service | both environment copies corrupt | U-Boot falls back to slot A, no trial | analysis only | if A is older than the good B, the board boots the older A; recovery card if A is broken (`docs/recovery.md`) |
| Elevation of privilege | gatewayd compromised by crafted CAN, ISO-TP or JSON input | runs as user `gatewayd`; `ProtectSystem=strict`, `NoNewPrivileges`, `CapabilityBoundingSet=CAP_NET_RAW`, address families restricted, system call filter (`gatewayd.service`); control socket peers checked with `SO_PEERCRED` against root, `gatewayd` and `gwadmin`; parsers bounds-checked | host suite passes under ASan and UBSan (T-HOST-09); fuzzing (T-HOST-10) not started; `systemd-analyze security` score (T-HIL-30) pending hardware | kernel bugs; the parsers are not yet fuzzed |
| Elevation of privilege | a debug image is installed in the field | the debug kernel announces itself in `/etc/issue` and `/etc/gateway-debug-image`; `gw-health` refuses to mark a debug image good when `/etc/rauc/keyring-production` exists | not tested | nothing in the repo creates `/etc/rauc/keyring-production`, so the guard never fires yet; production keyring images must create that marker |
| Elevation of privilege | serial or console access to a fielded gateway logs in as root | production BeagleBone images (`bbb_gateway`, `bbb_gateway_rt`) lock the root account (`BR2_TARGET_GENERIC_ROOT_PASSWD="*"`, `common.cfg`), so no password logs in; the QEMU test images and the debug board image keep an empty password for the pexpect harness and bring-up console, and are never shipped | `test_production_root_login_is_locked` (`test_config_lint.py`) passes | no interactive recovery on a locked production image: re-flash from the recovery card (`docs/recovery.md`); a key-based `dropbear` or a signed recovery shell is a possible later addition |
| Rollback | an old, validly signed rootfs with a known bug | RAUC `compatible` check plus `check-version.sh`, which reads the version from the bundle's manifest and refuses downgrades unless `/run/gateway-allow-downgrade` exists (tmpfs, gone at reboot) | `test_check_version.py` passes on the host; T-HIL-13 pending hardware | FIT has no anti-rollback: an attacker with a valid old FIT and physical access can write it directly |
| Rollback | an old node image with a known bug | gatewayd refuses an image below the node's application security floor and key serial floor; the node checks again | T-HOST-21 passes | none beyond repo 2's floors |

## Emulator-only weaknesses

The QEMU stand-in passes U-Boot's control DTB with `-dtb`, so whoever starts
QEMU chooses the FIT key. QEMU images also carry `bugdemo`, the node
simulator and a test node key (`TEST-KEY-ONLY`). None of this is in the
BeagleBone images; the QEMU images are never a product.

## Open actions

1. Create `/etc/rauc/keyring-production` in production images (or change
   the guard) so the debug-image check works.
2. Move the FIT key to a PKCS#11 token (`mkimage -N pkcs11`) or at least an
   encrypted PEM.
3. Publish a RAUC CRL and set `check-crl=true`, or document the keyring
   reissue procedure as the revocation path.
4. Add libFuzzer targets for `decode_frame`, the UDS response parser and
   `image_parse` (T-HOST-10).
5. Decide ADR-0011 (SPL signature) once SPL is measured.

## References

- Spec 04, sections 5.6, 6.4, 6.5, 6.9, 6.10 and 6.13.
- `docs/boot-chain.md`, `docs/uds-tester.md`, ADR-0003 to ADR-0006.
