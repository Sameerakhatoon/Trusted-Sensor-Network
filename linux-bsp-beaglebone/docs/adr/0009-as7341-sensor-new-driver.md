# ADR-0009: The sensor on I2C2 is the ams AS7341, with a new upstream-style driver

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-09, requirements IIO-AS-01 to IIO-AS-15

## Context

The project brief asks for a sensor with no mainline driver, so that the
driver is original work that could be sent to `linux-iio`. The spec's
search of mainline `drivers/iio`, `drivers/hwmon` and the IIO bindings, and
of the `linux-iio` patchwork, gave this shortlist:

| Candidate | Mainline | Pending series | Verdict |
|---|---|---|---|
| ams AS7341, 11-channel spectral | no | none found | chosen |
| Melexis MLX90393 | no | yes, posted 2026 | rejected: someone else is upstreaming it |
| ST STHS34PF80 | no | none | rejected: vendor out-of-tree IIO driver exists |
| Goertek SPL06-001 | no | none | rejected: likely a new compatible in `dps310.c` |
| ST STTS22H | no | none | rejected: too simple for a triggered buffer |
| Sensirion SHT4x and several others | yes | n/a | rejected |

The AS7341 has 11 photodiode groups but six ADCs routed by a programmable
switch matrix (SMUX), so a full spectrum needs two configured integrations.
That makes the buffer, the locking and the ABI non-trivial. It also has an
interrupt pin and threshold interrupts, usable as an enclosure tamper alarm.

## Decision

Write an IIO driver for the AS7341 as a patch series against Linux v7.3.4,
in `kernel/patches/as7341/`:

1. the dt-schema binding `ams,as7341.yaml`;
2. the driver: regmap, SMUX phases, direct reads, `scale` and
   `integration_time` through the IIO gain-time-scale helpers;
3. a triggered buffer with the device's own data-ready trigger;
4. threshold events on the Clear channel;
5. runtime PM with autosuspend and configuration restored from the cache;
6. a KUnit suite for the conversion helpers.

The cover letter asks three ABI questions: labels (`F4_515nm`) instead of a
wavelength attribute for F1 to F8, how to report saturation, and the shared
data-ready and threshold interrupt.

## How one source of truth is kept

The series is developed in a kernel worktree and exported by
`tools/kernel-series.sh` with fixed `format-patch` options (no signature,
zero commit hash, full index) and a cover letter dated like the last patch,
so the output is byte-identical between runs. The same patches are copied,
numbered, into `br2-external/patches/linux/`, so the image ships the
in-tree build. `kernel-series.sh --check` fails when either copy differs
(T-CI-12). `package/as7341` builds the same files out of tree for fast
edit-load cycles only.

## Status of the series

- Every patch builds with `W=1` and passes `checkpatch --strict` and
  `kernel-doc` on its own.
- `sparse` has not run: Ubuntu's 0.6.4 is too old for 7.3.
- `dt_binding_check` has no recorded run.
- The KUnit suite and the `i2c-stub` test (T-QEMU-06) are written, not yet
  run.
- The series has not been sent. The spec requires the mainline and
  patchwork search to be repeated on the day the RFC is sent, and the cover
  letter to say so.

## Alternatives considered

- A BME280 reimplementation compared with mainline `bmp280-*.c`: the
  fallback if the breakout cannot be sourced (spec section 11).

## Consequences

- Hardware behaviour (real light, saturation, SMUX timing, interrupt line)
  is proven only on the board: T-HIL-18 to T-HIL-23 and T-HIL-43, pending
  hardware. `i2c-stub` has no SMUX; the guest test emulates SMUXEN and
  AVALID with a shell loop (`docs/emulator-vs-hardware.md`).

## References

- Spec 04, sections 5.5 (ADR-09) and 6.7; ams AS7341 datasheet.
- `kernel/patches/as7341/`, `kernel/drivers/as7341/`, `tools/kernel-series.sh`.
