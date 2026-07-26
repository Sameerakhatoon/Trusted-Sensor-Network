# Open for stage 2: review findings

Found while writing the book's chapters for stage 1 (tag v0.9.0) by reading
the code and tests against each other. Nothing here is fixed yet unless it
says so. The runs that are open (KASAN and lockdep, the RT and debug board
images, the clean rebuild and CVE rerun, T-QEMU-11, labgrid on QEMU, M13e
round 17, the 24 h soak) are listed in the README.

## A/B updates and RAUC (book chapter 18)

- `uboot-backend.sh get-state` reports a rolled-back slot as `good`; it says
  `bad` only while the slot is primary and on trial. T-HIL-11/12 expect the
  failed slot to be reported bad (they do not assert it).
- QEMU T-FI-04 cuts power 10 to 90 s after start, before gw-health can run on
  the slow emulated card; after three cuts the board rolls back, which the
  assertion accepts though the docstring does not. T-FI-01 cuts 1 to 30 s
  into an install that takes minutes. Both windows need sizing for the
  emulator.
- Docstrings promise more than the tests check: T-FI-05 (the newest sample
  within about a second of the cut), T-HIL-13 (downgrade with the /run
  flag); HIL T-FI-02 to T-FI-04 assert nothing.
- `setvars` in `uboot-backend.sh` leaves its temp file behind if `fw_setenv`
  fails (`set -eu` exits before the cleanup).
- `tools/pki/mkca.sh` keeps an existing `signing.crt`, so a key directory
  made before the emailProtection fix keeps the old certificate.
- ADR-0003 cites as "the first version" with the mistakes, but that
  commit already has the fixes.

## RT (chapter 20)

- No `CONFIG_PREEMPT` kernel variant: RT-LAT-01 and T-HIL-33 need three.
- `strategy.boot_image()` (T-HIL-32 to 35) does not exist in
  `GatewayStrategy`; T-HIL-33's docstring says nine result directories, the
  plan has six; T-HIL-34/35 assert little.
- `linux-rt.fragment` also changes the default cpufreq governor, against
  RT-LAT-01's "differ only in preemption model".
- `rt.cfg` hard-codes the BBB fragment; there is no QEMU RT defconfig.
- The P8.14 trace pin is muxed but never driven; gatewayd's unit allows only
  `char-iio` devices.
- `load-profile.sh`'s IIO job conflicts with gatewayd holding the buffer.

## Updater (chapter 28)

- Fixed: `rolled_back` only when the old slot was seen running in
  application mode after the reset; a silent node or one in recovery is
  `failed` with a reason that says which.
- Fixed: the session-lost restart goes back to READ_MODE, so 0xFD10
  and 0xFD00 are read again and the inactive slot and build chosen again.
- Fixed: a stage 1 rejection is stored as a finished `rejected`
  row, and every row now carries its reason (store schema 2).
- Fixed: all eight branches are tested; a refused commit reset is
  now sent again (at most 3 more times) instead of ending the update.

## gw-status, debug builds, labgrid (chapters 19, 21, 24)

- `test/hil/labgrid/qemu.yaml` cannot work as written: `!template` is inside
  a quoted string, and labgrid substitutes only `BASE` and `LG_*` variables;
  the prompt pattern needs a character before `#`; the 900 s timeout is short
  for a 10 to 15 minute boot.
- HIL tests call strategy methods that do not exist (`light()`,
  `press_button()`, `capture_la()`, `boot_image()`); `USBSDWireDriver` is
  declared and unused; T-HIL-27 runs a `gw_status_stress.py` that is not in
  the repo.
- T-HIL-36 to 39 trigger two KASAN reports in one boot; 7.3.4 reports once
  per boot without `kasan_multi_shot` on the command line.
- Fixed: the debug U-Boot's `CONFIG_BOOTDELAY=3` now takes effect.
  `bootdelay` was removed from the shared default environment, so
  `bootdelay_process()` falls back to each image's `CONFIG_BOOTDELAY`
  (production -2, debug 3 s), instead of the environment pinning -2 for all.
- The eMMC image cannot boot without an SD card: `gw_mmcdev=0`,
  `CONFIG_SYS_MMC_ENV_DEV=0` and `fw_env.config` all name MMC 0 (the SD
  slot), so a cardless eMMC boot reads its environment and slots from the
  empty SD slot. The promised eMMC variant (gw_mmcdev=1, env and
  `fw_env.config` on MMC 1, its own defconfig) is not built yet; the
  misleading "selected by the eMMC variant of this file" comment in
  `board/bbb/uboot-env-board.txt` has been corrected to say so.
- `gw_status.c` queues on `system_wq`, which Linux 7.3 logs as deprecated.
- T-QEMU-07's docstring claims a uevent check and an ioctl GET it does not
  do; T-HIL-25/26 docstring and assertion disagree (100 against 101).
- `docs/requirements.md` (KUI-ST rows) and ADR-0010 still say T-QEMU-07 has
  not run; it passes.
- Fixed in stage 1: bugdemo was also selected by the production QEMU
  fragment; only the debug fragments select it now.

## Hardware coverage (chapter 32)

- Rows 10 (watchdog) and 14 (Ethernet PHY) of
  `docs/emulator-vs-hardware.md` have no dedicated test in `test/hil/`;
  row 13 (the clock after a power cut) is partly covered.
- T-QEMU-11 does not skip time synchronisation: the uplink starts once
  timesyncd has synchronised through QEMU's user networking.
