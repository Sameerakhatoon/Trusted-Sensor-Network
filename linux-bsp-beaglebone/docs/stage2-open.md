# Stage 2: review findings and what the runs found

The first part was found while writing the book's chapters for stage 1
(tag v0.9.0) by reading the code and tests against each other; every item
says how it was fixed and which test covers it. The last section lists what
the stage 2 runs in QEMU found that the review did not. Stage 2 is tagged
v0.9.1; the README has the run results and what is still open.

## A/B updates and RAUC (book chapter 18)

- Fixed: `set-primary` records the trial slot on /data before the
  environment write, and `get-state` reports a recorded slot that is no
  longer primary (rolled back) as `bad`; T-HOST-30 covers it, and T-HIL-11/12
  now assert it ( pending hardware).
- Fixed: QEMU T-FI-01 cuts within the measured length of one
  install; T-FI-04 starts each run from a fresh trial, cuts within the
  measured mark-good window after gw-health's "healthy" line, and requires B
  pending or marked good and the next boot to finish the trial. Both pass in
  QEMU: T-FI-01, 10 cuts in a 202 s install, primary A after 8 and B on
  trial after 2; T-FI-04, 10 cuts in a 5.03 s window, 9 marked good and 1
  pending, each completed by the next boot (after fixed how the test
  timed mark-good). `write_env` is host-tested.
- Fixed (): QEMU and HIL T-FI-05 compare the newest sample
  with the clock at the cut; T-HIL-13 installs with the /run flag; HIL
  T-FI-02 to T-FI-04 assert slot, environment and bootcount (pending
  hardware). QEMU T-FI-05: open. Five runs failed, first on the test itself (no sqlite3
  module in the image's python3, busybox `date` without `%N`, a `\r` before
  the line end;), then on the product: the newest
  stored sample read 288, 1035 and 1842 s after boot against a wall-clock
  cut, because the samples did not share one clock (the timestamp entry
  under "Found by the stage 2 runs"). The integrity check after each cut
  was "ok" in every run that reached it., the last of the clock
  fixes, has passed its host tests but has not run in QEMU: the work was
  stopped while an outside process held the Windows host at 100 % CPU.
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

- Fixed: `test/hil/labgrid/qemu.yaml` is a real `!template` with
  `${BASE}`, `${LG_SD}` and `${LG_IMAGES}`, the prompt is `(?<!#)[#$] `, and
  the timeouts are 1800 s. labgrid drives QEMU: 2 passed (
  `docs/results/labgrid-captures/`).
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
  for a short press) and GET_STATE, and passes in QEMU; T-HIL-25/26 says
  101 and checks the long event, the uevent and gw-recovery.
- Fixed: the KUI-ST rows and ADR-0010 say T-QEMU-07 passes.
- Fixed in stage 1: bugdemo was also selected by the production QEMU
  fragment; only the debug fragments select it now.

## Hardware coverage (chapter 32)

- Fixed: T-HIL-44 (watchdog, row 10) and T-HIL-45 (Ethernet PHY,
  row 14) in `test/hil/test_watchdog_and_phy.py`; pending hardware to run.
  Row 13 (the clock after a power cut) stays partly covered.
- T-QEMU-11 passes ( `docs/results/mqtt-captures/`). The test adds a
  test-only drop-in with `GATEWAYD_SKIP_TIMESYNC=1` to its SD copy for an
  offline build host; in the recorded run timesyncd synchronised anyway.

## Found by the stage 2 runs

Every QEMU run before these fixes either rebooted after login, had no
network, or never reached its test step; none of this showed in host tests.

- Fixed: `/usr/libexec/gw-health` was stored as 100644 since
 , so every image failed gw-health with 203/EXEC after login and
  `FailureAction=reboot` rebooted it. Ten other scripts had lost the bit the
  same way (among them `uboot-backend.sh`, the rt-bench and OTA scripts).
  `test_systemd_units.py` now fails on any tracked file with a shebang and
  mode 100644. (moved `FailureAction=` to `[Unit]`, where it is
  documented; systemd 258 still reads the `[Service]` spelling.)
- Fixed: Buildroot's `eth0.network` (from `BR2_SYSTEM_DHCP`) never
  matched, because udev renamed the NIC (`enp0s2` in QEMU, `end0` expected
  for the cpsw): no address, so no MQTT and no OTA. The overlay masks
  `99-default.link`; `test_systemd_units.py` checks it.
- Fixed: the OTA client configuration used `client_cert` and
  `client_key`, which rauc-hawkbit-updater 1.4 does not read (it reads
  `ssl_cert` and `ssl_key`), and the drop-in dropped `-s` although the
  upstream unit sets `WatchdogSec=5m`. T-QEMU-OTA passes.
- Fixed: the debug images (no `CONFIG_ENV_WRITEABLE_LIST`) import
  the stored environment whole, and it held only three variables, so they
  stopped at `=>`. post-image now stores the full default environment for
  them.
- Fixed: `run-latency.sh` ended under `set -e` where cpufreq is
  absent (QEMU virt) before cyclictest started; `test_run_latency.py` runs it
  under dash, bash and busybox.
- Fixed: inline KASAN made the debug kernel text 45 MB, past the
  reach of an ARM BL, so dynamic ftrace refused its mcount sites; outline
  KASAN brings it to 21.5 MB.
- Fixed (): the stored sample times did not
  share one clock. The gateway's own samples (node 0: CAN state and IIO,
  queued every second) were stamped with monotonic time, which T-FI-05 read
  as the newest sample (288 s, 1035 s, 1842 s after boot, against a
  wall-clock cut), while the nodes' samples carried the kernel's wall-clock
  `SO_TIMESTAMP`. The same frame timestamp also fed liveness, which
  `nodes_tick()` compares with monotonic time, so where `SO_TIMESTAMP`
  arrives no node would have gone stale or offline. Now liveness takes the
  monotonic receive time (`nodes_rx_at()`, host test
  `test_liveness_and_sample_clocks`) and every stored sample takes
  `CLOCK_REALTIME`. ('s message says the kernel timestamp is not
  wall time on QEMU; that was a misreading of the node 0 rows.)
- Fixed (): files written from the Windows side lose their
  exec bit; the host test above catches it.
- Fixed (): T-QEMU-06 failed at random with "SMUX command
  timed out": its shell loop playing the AS7341 was slower under TCG than
  the driver's 100 ms SMUX timeout. `as7341_emu.py` plays it through the
  SMBus ioctl every 1 ms and the stub reads only once it runs; T-QEMU-06
  passes. The driver is unchanged.
- Fixed (): the rewritten T-FI-04 and T-FI-05 had
  never run; their first QEMU runs failed on the tests themselves (a unit
  matched by name instead of its Description, python3 without its sqlite3
  module, busybox `date` without `%N`, a `\r` before the line end).
- Open: the debug kernel under TCG takes more than 20 min of udev coldplug,
  past the emulator's device timeout. The bugdemo test boots it with
  `kmemleak=off systemd.default_device_timeout_sec=3600`; the board is not
  affected.
- Open: `bugdemo.ko` has no DWARF line table, so the oops decodes to
  `bugdemo_oops+0x24/0x30` but not to a source line (DBG-K-06 partly met).
- Open, seen once: on one of two boots of the old inline-KASAN debug image
  systemd failed to fork its generator sandbox ("Protocol error") and froze.
  No kernel or config cause was found, and it did not recur.
- Open: an overridden package's SBOM `version` field still shows Buildroot's
  own version; the CPE carries the built one, so cve-check is right
  (`docs/results/cve-rerun.md`).
