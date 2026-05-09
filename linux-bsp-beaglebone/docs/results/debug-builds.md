# Debug builds: KASAN, lockdep, KFENCE and ftrace

Results for spec section 6.12 (DBG-K-01 to DBG-K-06). **Status: pending
hardware.** Nothing below has been captured yet. The QEMU KASAN and lockdep
captures from `bugdemo.ko` on `qemu_arm_gateway_debug_defconfig` (spec 8a,
M11 Me) will be added here first, marked as QEMU; the board captures
(T-HIL-36 to T-HIL-39) follow when the board is on the bench.

## The debug images

| Image | Defconfig | Kernel fragment |
|---|---|---|
| BeagleBone | `bbb_gateway_debug_defconfig` | `linux-base.fragment`, `linux-bbb.fragment`, `linux-debug.fragment` |
| QEMU | `qemu_arm_gateway_debug_defconfig` | `linux-base.fragment`, `linux-qemu.fragment`, `linux-debug.fragment` |

`linux-debug.fragment` enables generic KASAN with inline instrumentation
and `KASAN_VMALLOC` (only the generic mode exists on 32-bit ARM), KFENCE,
`PROVE_LOCKING`, `DEBUG_ATOMIC_SLEEP`, `DEBUG_OBJECTS`, kmemleak with
automatic scans, the function and function-graph tracers with dynamic
ftrace, kprobe events, and DWARF5 debug information. `PANIC_ON_OOPS` is
off so a planted oops can be decoded on a running system.

Debug images announce themselves: `post-build.sh` appends a "DEBUG KERNEL"
line to `/etc/issue` and creates `/etc/gateway-debug-image`. They also use
the open U-Boot fragment (`uboot-debug.fragment`, 3 s boot delay).

## Cost of the debug kernel (DBG-K-02; T-HIL-36)

| Measure | Production | Debug | Notes |
|---|---|---|---|
| Boot time to gatewayd ready (s) | pending hardware | pending hardware | bootstage report plus `systemd-analyze` |
| Free memory after boot (MB) | pending hardware | pending hardware | KASAN's shadow takes one eighth of the covered memory |
| AS7341 buffer throughput (scans/s) | pending hardware | pending hardware | |
| Kernel image size (bytes) | from the build | from the build | to be filled when both images are built |

## Planted bugs (DBG-K-03; T-HIL-37)

`bugdemo.ko` (`kernel/drivers/bugdemo/`) exposes debugfs triggers for a
one-byte heap overflow and a use after free (KASAN), the two orders of an
AB-BA lock pair taken one after the other so lockdep reports the inversion
without deadlocking, and a NULL dereference (oops). Each trigger is
`noinline` so the report names it. It is built only into debug and QEMU
images.

| Bug | Expected report | QEMU capture | Board capture |
|---|---|---|---|
| heap out-of-bounds write | KASAN slab-out-of-bounds, naming the trigger | to be added | pending hardware |
| use after free | KASAN use-after-free with allocation and free stacks | to be added | pending hardware |
| AB-BA lock inversion | lockdep "possible circular locking dependency" | to be added | pending hardware |
| NULL dereference | oops, decoded in the next section | to be added | pending hardware |

Each capture is committed with an annotation: what the report says, which
lines matter, and how it maps to the planted code.

## Oops decoding (DBG-K-06; T-HIL-39)

Pending. Decode the `bugdemo` oops with
`scripts/decode_stacktrace.sh vmlinux <kernel tree> <module dir>` using the
`vmlinux` from the same build, and record the source line it points to.

## Own drivers on the debug kernel (DBG-K-04; T-HIL-23, T-HIL-27)

| Test | KASAN | lockdep | KFENCE | might_sleep | kmemleak |
|---|---|---|---|---|---|
| AS7341: 100 unbind and rebind cycles during buffer capture (T-HIL-23) | pending hardware | | | | |
| gw-status: two processes, 1,000 open, read, poll, ioctl and close cycles (T-HIL-27) | pending hardware | | | | |

The pass condition is zero reports in every column. The gw-status driver's
reference-counted state (ADR-0010) is the part these runs are meant to
stress.

## ftrace of one buffered AS7341 scan (DBG-K-05; T-HIL-38)

Pending hardware. Capture with `trace-cmd record -p function_graph`
limited to the AS7341 IRQ thread and `iio_push_to_buffers_with_ts`, and
explain the time spent in each step. Function-graph tracing slows the IRQ
path, so no latency conclusion is drawn from it (see `latency.md`).

## Known limits

- Lockdep reports the first problem and then disables itself; fix and rerun.
- Debug and production kernels are never compared for latency.
- KASAN raises stack use on ARM; the AS7341 scan buffer lives in the state
  structure for that reason.
