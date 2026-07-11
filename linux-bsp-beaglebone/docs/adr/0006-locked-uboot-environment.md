# ADR-0006: Locked-down U-Boot environment

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-06, requirements VB-FIT-05, OTA-AB-04

## Context

The kernel command line is not covered by the FIT signature. Anyone who can
write the SD card can write the stored environment, and a stored `bootcmd`
or `bootargs` (for example with `init=/bin/sh`) would boot a perfectly
signed kernel into a root shell.

## Decision

Production U-Boot imports only three variables from storage; everything
else comes from the compiled-in default environment.

```
CONFIG_ENV_WRITEABLE_LIST=y
CONFIG_ENV_FLAGS_LIST_STATIC="slot:sw,upgrade_available:dw,bootcount:dw"
CONFIG_ENV_ACCESS_IGNORE_FORCE=y
CONFIG_BOOTDELAY=-2
```

- `CONFIG_ENV_WRITEABLE_LIST` filters only the import from storage, and it
  selects `CONFIG_ENV_APPEND`, so the import adds to the default
  environment. Scripts may still `setenv` at run time.
- `CONFIG_ENV_ACCESS_IGNORE_FORCE` stops `env set -f` from overriding the
  flags.
- `CONFIG_BOOTDELAY=-2`: boot at once without checking for a key; keyed
  autoboot is not set. There is no console path into U-Boot in production.
- The boot script (`board/common/uboot-env-common.txt`) builds `bootargs`
  from fixed strings, the slot's root `PARTUUID` and the board console on
  every boot.
- `board/common/uboot-debug.fragment` opens the environment and sets a 3 s
  delay for bring-up; only the debug defconfigs use it.

## Where the repo differs from the spec

- **`bootlimit` is not writeable.** The spec's list had four entries,
  including `bootlimit`. `bootcount_error()` triggers only when `bootlimit`
  is non-zero and exceeded, so a stored `bootlimit=0` would switch rollback
  off, and a large value would let a broken slot loop for a long time.
  Nothing legitimate changes it at run time. It is defined once, as
  `bootlimit=3` in the default environment
  (`board/common/uboot-env-common.txt`); `CONFIG_BOOTCOUNT_BOOTLIMIT` is
  left at its default 0, because with a custom default environment it would
  not reach the environment U-Boot actually reads, and `bootcount_error()`
  takes the limit from the environment variable at run time. `post-image.sh`
  writes a fresh card's environment with exactly the three listed variables.
- **`verify` is also outside the writeable list.** `bootm` honours
  `verify=n` and then checks no hash and no signature, so a stored
  `verify=n` would defeat verified boot. It is not in
  `CONFIG_ENV_FLAGS_LIST_STATIC`, so it can never be imported from storage;
  it is left unset and `bootm` defaults to verifying.
  `test_writeable_list_is_minimal` asserts neither `verify` nor `bootlimit`
  is writeable.
- **No keyed autoboot.** The spec allowed keyed autoboot with a hashed
  password or no delay. The repo chose no delay; there is no password to
  manage.
- **Option names** were checked against the U-Boot 2026.10 Kconfig, as the
  spec asked.

## Alternatives considered

- A signed boot script loaded from storage: still leaves the stored
  environment open unless the import is filtered.
- `CONFIG_ENV_IS_NOWHERE`: no stored environment at all, which would also
  remove the boot counter (ADR-0004).

## Consequences

- `fw_setenv` from Linux can still write any variable into storage; U-Boot
  ignores the unlisted ones at the next boot. T-HIL-08 tests that on the
  board (pending hardware).
- The environment can still choose the slot and start a trial. That cannot
  run unsigned code, but it can force a boot of the other signed slot. See
  `docs/threat-model.md`.
- Checks: `test_production_uboot_is_locked`, `test_writeable_list_is_minimal`,
  `test_debug_uboot_is_open` and `test_boot_script_builds_bootargs_from_fixed_strings`
  in `test/host/test_config_lint.py` (T-CI-13, Me passes on the host; no CI
  job exists yet).

## References

- Spec 04, sections 5.5 (ADR-06), 6.4 and 6.5.
- U-Boot 2026.10 `env/flags.c`, `doc/usage/environment.rst`.
