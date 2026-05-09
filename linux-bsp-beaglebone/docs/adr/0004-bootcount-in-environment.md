# ADR-0004: Boot counter in the U-Boot environment, not the RTC scratch register

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-04, requirements OTA-AB-04 and OTA-AB-07

## Context

U-Boot offers two boot count backends that fit the AM335x:

- `CONFIG_BOOTCOUNT_AM33XX` keeps the count in RTC scratch register 2.
- `CONFIG_BOOTCOUNT_ENV` keeps it in the environment.

The BeagleBone Black has no RTC backup battery, so the scratch register
does not survive a power cut. A new slot that fails only on cold boot would
have its count reset on every power cycle and never reach `bootlimit`.
Clearing an RTC register from Linux would also need a custom tool, while
`fw_setenv` already handles the environment.

## Decision

`CONFIG_BOOTCOUNT_LIMIT=y`, `CONFIG_BOOTCOUNT_ENV=y` and
`CONFIG_BOOTCOUNT_BOOTLIMIT=3`, with a redundant environment of two 128 KiB
copies at raw offsets 0x260000 and 0x280000 of the SD card
(`board/common/uboot.fragment`). `bootlimit=3` is also in the compiled-in
default environment.

## Checked in the U-Boot 2026.10 source

The spec asked to confirm that `bootcount_env` writes the environment only
while `upgrade_available` is set. In `drivers/bootcount/bootcount_env.c`,
`bootcount_store()` sets and saves `bootcount` only when
`upgrade_available` is non-zero, and `bootcount_load()` returns 0 otherwise.
`bootcount_error()` triggers when `bootlimit` is non-zero and the count is
greater than it, so a new slot gets three counted boots and the fourth runs
`altbootcmd`.

## Where the repo differs from the spec

- **Option name.** The spec names `CONFIG_SYS_REDUNDAND_ENVIRONMENT`. In
  2026.10 the option is `CONFIG_ENV_REDUNDANT`. The fragment uses the new
  name and says so in a comment.
- **Normal boots write nothing.** With `gw-health` judging only trial boots
  (ADR-0003, finding 3), a normal boot neither saves `bootcount` in U-Boot
  nor calls `mark-good` from Linux, so the environment is written only
  during an update and a rollback.
- **`fw_env.config` must match.** `/dev/mmcblk0` at 0x260000 and 0x280000,
  size 0x20000. The host lint test (`test_fw_env_matches_uboot`, recorded
  as T-HOST-31 in the test file) checks that the two files agree and that
  genimage places `uboot-env.bin` at the same offset.

## Alternatives considered

- RTC scratch register: rejected for the power-cut reason above.
- RAUC's own counters (`BOOT_A_LEFT`): see ADR-0003.

## Consequences

- The environment must be power safe: two copies, a CRC32 each and a flag
  byte that orders them. A torn write damages only the copy being written.
- If both copies are corrupt, U-Boot falls back to the compiled-in default
  (slot A, no trial). This can boot an older slot A after B was marked good;
  it needs two independent failures of the raw environment area. Recorded
  as a residual in `docs/threat-model.md`.
- Power-cut tests: T-FI-01 to T-FI-04 as emulated cuts in QEMU (written, not
  yet run) and with the USB relay on a real SD card (pending hardware).

## References

- Spec 04, sections 5.5 (ADR-04) and 6.5.
- U-Boot 2026.10 `drivers/bootcount/bootcount_env.c`, `include/bootcount.h`,
  `env/common.c` (`env_check_redund()`).
