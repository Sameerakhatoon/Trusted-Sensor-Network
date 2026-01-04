# SPDX-License-Identifier: Apache-2.0
"""FI-02 power-cut hook for Renode (spec s6.19.2 level 2).

Installed with `sysbus SetHookBeforePeripheralWrite sysbus.flash_controller` (Renode 1.17 has no
after-write hook on the system bus). One flash operation is a write to FLASH_CR (offset 0x10) that
sets STRT (an erase starts) or that raises PG from 0 to 1 (a program call starts; both flash drivers
set PG once per call, so a boot state record is two operations: words 0 to 14, then the CRC word).

At operation number `target` the machine reset is requested:
  "before"  STRT and PG are cleared from the value being written, so the operation does not start;
  "after"   the value is written unchanged, so the operation starts (Renode completes erases and
            programs instantly) and the reset follows.
The reset is requested, not immediate: the CPU may run to the end of its current block, so a cut
can let a few word writes of a program call through, which leaves a record without its CRC word.

Each run passes its own run id; the counter restarts when it changes. The operation count is
written to `count_path` after every operation so the Robot suite can read it, and the cut itself
to `count_path + ".cut"`.

Runs inside Renode's IronPython, which is Python 2.7: no f-strings (ruff's UP rules are off for
this file, see ruff.toml).
"""

CR_OFFSET = 0x10
PG = 1 << 0
STRT = 1 << 16

_s = {"run": None, "n": 0, "last_cr": 0, "fired": False}


def _target(target):
    """An int, or "file:<path>" to read it at each operation (FI-05 arms the cut after the boot's
    own flash writes, once it knows how many there were); -1 while the file is absent."""
    if isinstance(target, str) and target.startswith("file:"):
        try:
            with open(target[5:]) as f:
                return int(f.read().strip())
        except (IOError, ValueError):
            return -1
    return target


def before(machine, offset, value, run, target, phase, count_path):
    """Before-write hook body; returns the value to write."""
    if _s["run"] != run:
        _s.update(run=run, n=0, last_cr=0, fired=False)
    if offset != CR_OFFSET:
        return value
    target = _target(target)
    is_op = (value & STRT) != 0 or ((value & PG) != 0 and (_s["last_cr"] & PG) == 0)
    if is_op and not _s["fired"]:
        index = _s["n"]
        _s["n"] = index + 1
        with open(count_path, "w") as f:
            f.write(str(_s["n"]))
        if phase == "trace":  # record every operation, cut nothing
            with open(count_path + ".trace", "a") as f:
                f.write("%d cr=0x%08x\n" % (index, value))
        if index == target and phase in ("before", "after"):
            _s["fired"] = True
            with open(count_path + ".cut", "w") as f:
                f.write("%d %s cr=0x%08x\n" % (index, phase, value))
            if phase == "before":
                value = value & ~(PG | STRT)
            machine.RequestReset()
    _s["last_cr"] = value
    return value
