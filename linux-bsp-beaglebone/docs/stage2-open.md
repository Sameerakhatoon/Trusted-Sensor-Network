# Open for stage 2: review findings

Found while writing the book's chapters for stage 1 (tag v0.9.0) by reading
the code and tests against each other. Nothing here is fixed yet unless it
says so. The runs that are open (KASAN and lockdep, the RT and debug board
images, the clean rebuild and CVE rerun, T-QEMU-11, labgrid on QEMU, M13e
round 17, the 24 h soak) are listed in the README.

## A/B updates and RAUC (book chapter 18)

- Fixed: `set-primary` records the trial slot on /data before the
  environment write, and `get-state` reports a recorded slot that is no
  longer primary (rolled back) as `bad`; T-HOST-30 covers it, and T-HIL-11/12
  now assert it ( pending hardware).
- Fixed: QEMU T-FI-01 cuts within the measured length of one
  install; T-FI-04 starts each run from a fresh trial, cuts within the
  measured mark-good window after gw-health's "healthy" line, and requires B
  pending or marked good and the next boot to finish the trial. Not run in
  QEMU yet (no boots on the loaded machine); `write_env` is host-tested.
- Fixed (): QEMU and HIL T-FI-05 compare the newest sample
  with the clock at the cut; T-HIL-13 installs with the /run flag; HIL
  T-FI-02 to T-FI-04 assert slot, environment and bootcount (pending
  hardware, and QEMU T-FI-05 not run yet).
- Fixed: `setvars` keeps the `fw_setenv` status and always
  removes its temp file; T-HOST-30 tests a failing `fw_setenv`.
- Fixed ( mode restored): `mkca.sh` reissues a
  `signing.crt` whose extended key usage lacks emailProtection
  (`test_mkca.py`).
- Fixed: ADR-0003 says the three mistakes were caught before the
  first commit already has the fixes.

## RT (chapter 20)

- Fixed: `bbb_gateway_preempt_defconfig` (`linux-preempt.fragment`)
  is the third kernel; `test_config_lint.py` checks it. Not built yet.
- Fixed: `boot_image()` and the other bench methods exist
  (`gatewaybench.py`, skipping as pending hardware without the part);
  T-HIL-33 says and checks six directories; T-HIL-34/35 check overflow, the
  maximum and the break trace. Pending hardware to run.
- Fixed: `linux-rt.fragment` no longer sets the governor; the lint
  checks the latency kernels differ only in preemption symbols.
- Fixed: `qemu_arm_gateway_rt_defconfig` (`rt-qemu.cfg`) is the
  QEMU RT variant; `rt.cfg` stays the BeagleBone variant.
- Fixed: stage 3. The P8.14 pad stays muxed and reserved;
  latency.md, pinmux.md, the T-LA-05 plan and RT-LAT-07 say nothing drives
  it until gatewayd gets the option, the code and a `gpiochip` grant.
- Fixed: `load-profile.sh` leaves the buffer to gatewayd when it
  runs and otherwise reads the AS7341 found by name (`test_load_profile.py`).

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
- Fixed (): every strategy method the HIL tests call exists
  (`test_hil_strategy.py` checks it), the SD mux is used by `boot_from()` and
  `boot_image()`, and `test/guest/gw_status_stress.py` exists and is in the
  BeagleBone debug image. Pending hardware to run.
- Fixed: T-HIL-36 to 39 trigger each bugdemo bug on a fresh boot
  and check the trace and the decoded oops. Pending hardware to run.
- Fixed: the debug U-Boot's `CONFIG_BOOTDELAY=3` now takes effect.
  `bootdelay` was removed from the shared default environment, so
  `bootdelay_process()` falls back to each image's `CONFIG_BOOTDELAY`
  (production -2, debug 3 s), instead of the environment pinning -2 for all.
- Pending hardware: an eMMC variant (gw_mmcdev=1, environment and slots on
  MMC 1) cannot be checked without flashing and booting a board without its
  card; the misleading comment was corrected. The finding:
  the eMMC image cannot boot without an SD card: `gw_mmcdev=0`,
  `CONFIG_SYS_MMC_ENV_DEV=0` and `fw_env.config` all name MMC 0 (the SD
  slot), so a cardless eMMC boot reads its environment and slots from the
  empty SD slot. The promised eMMC variant (gw_mmcdev=1, env and
  `fw_env.config` on MMC 1, its own defconfig) is not built yet; the
  misleading "selected by the eMMC variant of this file" comment in
  `board/bbb/uboot-env-board.txt` has been corrected to say so.
- Fixed: the debounce work goes to `system_dfl_wq`; the module
  builds with W=1 against 7.3.4 and `test_gw_status_uapi.py` checks it.
- Fixed (): T-QEMU-07 checks the long-press uevent (and none
  for a short press) and GET_STATE (not rerun in QEMU yet); T-HIL-25/26 says
  101 and checks the long event, the uevent and gw-recovery.
- Fixed: the KUI-ST rows and ADR-0010 say T-QEMU-07 passes.
- Fixed in stage 1: bugdemo was also selected by the production QEMU
  fragment; only the debug fragments select it now.

## Hardware coverage (chapter 32)

- Fixed: T-HIL-44 (watchdog, row 10) and T-HIL-45 (Ethernet PHY,
  row 14) in `test/hil/test_watchdog_and_phy.py`; pending hardware to run.
  Row 13 (the clock after a power cut) stays partly covered.
- T-QEMU-11 does not skip time synchronisation: the uplink starts once
  timesyncd has synchronised through QEMU's user networking.
