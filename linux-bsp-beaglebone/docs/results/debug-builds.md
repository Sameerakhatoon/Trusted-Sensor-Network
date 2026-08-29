# Debug builds: KASAN, lockdep, KFENCE and ftrace

Results for spec section 6.12 (DBG-K-01 to DBG-K-06). **Status: QEMU
captures done, board pending hardware.** The KASAN, lockdep and oops
captures from `bugdemo.ko` on `qemu_arm_gateway_debug_defconfig` (spec 8a,
M11 Me) are below, marked as QEMU, with the raw dmesg in
`debug-captures/`. The board captures (T-HIL-36 to T-HIL-39) follow when
the board is on the bench.

## The debug images

| Image | Defconfig | Kernel fragment |
|---|---|---|
| BeagleBone | `bbb_gateway_debug_defconfig` | `linux-base.fragment`, `linux-bbb.fragment`, `linux-debug.fragment` |
| QEMU | `qemu_arm_gateway_debug_defconfig` | `linux-base.fragment`, `linux-qemu.fragment`, `linux-debug.fragment` |

`linux-debug.fragment` enables generic KASAN with outline instrumentation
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
| heap out-of-bounds write | KASAN slab-out-of-bounds, naming the trigger | `debug-captures/qemu-kasan-oob.txt` | pending hardware |
| use after free | KASAN use-after-free with allocation and free stacks | `debug-captures/qemu-kasan-uaf.txt` | pending hardware |
| AB-BA lock inversion | lockdep "possible circular locking dependency" | `debug-captures/qemu-lockdep-abba.txt` | pending hardware |
| NULL dereference | oops, decoded in the next section | `debug-captures/qemu-oops-null.txt` | pending hardware |

### QEMU run (, `test/qemu/test_debug_bugdemo.py`)

**PASS** in 5633 s, of which the boot took most: KASAN plus lockdep under
QEMU TCG reaches the login prompt in roughly 45 to 75 minutes on the build
host.

How the test boots. The debug U-Boot counts down for 3 s. The test stops
the countdown and appends three arguments to `gw_board_args`, for this boot
only (nothing is saved). `gw_try` rebuilds `bootargs` from that variable, so
the kernel command line ends in
`console=ttyAMA0,115200 kasan_multi_shot kmemleak=off systemd.default_device_timeout_sec=3600`:

- `kasan_multi_shot`: without it, KASAN reports only the first bug of a
  boot, and both KASAN bugs are captured in one boot.
- `kmemleak=off`: kmemleak's scans slow the emulated boot, and the test
  does not check kmemleak.
- `systemd.default_device_timeout_sec=3600`: udev coldplug on this kernel
  under TCG took more than the 20 min device timeout of the QEMU overlay,
  and the boot then ended in emergency mode.

The test asserts all three on `/proc/cmdline`.

The order in the boot: clean checks first, then lockdep, then the two KASAN
bugs, and the oops last. lockdep turns itself off once a KASAN report taints
the kernel (`Tainted: B`), and the oops kills the writing task (the trigger
is written from a child `sh`, so the login shell survives).

What each report says and which lines matter:

- **AB-BA (lockdep).** `WARNING: possible circular locking dependency
  detected`. `sh/684 is trying to acquire lock: (lock_a) at:
  bugdemo_abba+0x5c/0x78 [bugdemo]` while `already holding lock: (lock_b)
  at: bugdemo_abba+0x48/0x78`. The dependency chain shows the earlier order
  (`lock_b` taken after `lock_a`, `bugdemo_abba+0x2c`), and the "Possible
  unsafe locking scenario" table spells out the deadlock. `take_ab()` and
  `take_ba()` are static and inlined, so the report names their caller,
  `bugdemo_abba()`. No deadlock happened: one thread took both orders one
  after the other, and lockdep reported the inversion from the order graph
  alone.
- **Out of bounds (KASAN).** `BUG: KASAN: slab-out-of-bounds in
  bugdemo_oob+0x40/0x60 [bugdemo]`, `Write of size 1 at addr c889bd90`.
  `The buggy address is located 0 bytes to the right of allocated 16-byte
  region [c889bd80, c889bd90)`. That is `p[16]` on `kmalloc(16)`, and the
  "Allocated by task" stack names `bugdemo_oob+0x28`.
- **Use after free (KASAN, second report of the boot).** `BUG: KASAN:
  slab-use-after-free in bugdemo_uaf+0x44/0x64 [bugdemo]`, `Read of size 1`,
  `located 4 bytes inside of` the freed 32-byte object (`p[4]`). It has both
  stacks: "Allocated by task 692" at `bugdemo_uaf+0x28` and "Freed by task
  692" at `bugdemo_uaf+0x34`. It appears only because of `kasan_multi_shot`.
- **NULL dereference (oops).** With outline KASAN the store is checked
  first: `BUG: KASAN: null-ptr-deref in bugdemo_oops+0x20/0x30`, `Write of
  size 4 at addr 00000000`. The store itself then faults: `Unable to handle
  kernel NULL pointer dereference at virtual address 00000000 when write`,
  `Internal error: Oops: 805 [#1] SMP ARM`, `PC is at
  bugdemo_oops+0x24/0x30 [bugdemo]`. `PANIC_ON_OOPS` is off, so the system
  stays up and only the writing `sh` is killed.

Clean code is silent. The boot ran gatewayd and every driver probe, and
the AS7341 driver exercise ran after it. The kernel log of the whole boot
(`journalctl -k -b`, because the stub clears the ring buffer) had no KASAN
or lockdep report before the planted bugs (`qemu-clean-boot-dmesg.txt`).

The AS7341 stub (T-QEMU-06) result on this image is **informational only**
(`qemu-clean-as7341.txt`). Steps 1 (wrong ID rejected) and 2 (probe,
channels, labels, defaults) passed. Step 3 failed with `SMUX command timed
out`: the driver's 100 ms SMUX timeout is shorter than this kernel's
emulated response time. This image predates the `as7341_emu.py` helper
(), and T-QEMU-06 itself is checked on the production image.

Problems found and fixed on the way:

- The debug U-Boot stopped at `=>` with no bootcmd, because the stored
  environment held only the three state variables while the debug
  fragment imports it whole. post-image now stores the full default
  environment for the debug images.
- Inline KASAN made the kernel text about 45 MB, too large for ARM `BL`
  branches: ftrace failed to patch call sites at boot (`ftrace bug`,
  `__arm_gen_branch` warning). The fragment now uses outline KASAN. The
  zImage went from 20 MB to 14.6 MB, and ftrace initialises cleanly
  (`ftrace: allocating 42799 entries`).
- Once, on the inline image, systemd froze at start-up with `Failed to fork
  off sandboxing environment for executing generators: Protocol error`. A
  second boot of the same image with systemd debug logging did not repeat
  it. It was not seen on the outline image.

## Oops decoding (DBG-K-06; T-HIL-39)

QEMU, partial. The report names the function and offset (`PC is at
bugdemo_oops+0x24/0x30`), which maps to the `*p = 1` store in
`bugdemo_oops()`. The `bugdemo.ko` of this build has no DWARF line table
(`addr2line` gives `bugdemo.c:?`), so `scripts/decode_stacktrace.sh`
cannot add source lines yet. The module needs to be built with debug
information to complete DBG-K-06. Board decoding is pending hardware.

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
  A KASAN report also turns it off (the kernel is tainted), so lockdep
  checks go first in a boot.
- KASAN reports only the first bug of a boot unless `kasan_multi_shot` is
  on the kernel command line.
- Debug and production kernels are never compared for latency.
- KASAN raises stack use on ARM; the AS7341 scan buffer lives in the state
  structure for that reason.
