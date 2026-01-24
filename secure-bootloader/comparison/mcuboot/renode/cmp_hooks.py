# SPDX-License-Identifier: Apache-2.0
"""Renode hooks for the M10 comparison measurements (comparison/mcuboot/renode).

Runs in Renode's IronPython (Python 2.7): no f-strings.

mark()   is a CPU execution hook: it appends "<tag> <executed instructions>" to
         a log, so a hook at the bootloader's Reset_Handler and one at the
         application's entry give the instructions spent in the bootloader on
         every boot, the same quantity for both bootloaders.
erases() is chained into the FLASH_CR write hook: it appends one line for
         every sector erase (STRT with SER) and does no I/O on other writes,
         because MCUboot programs this flash one byte at a time and writes
         FLASH_CR twice per byte.
"""

STRT = 1 << 16
SER = 1 << 1


def mark(cpu, tag, path):
    with open(path, "a") as f:
        f.write("%s %d\n" % (tag, cpu.ExecutedInstructions))


def erases(value, path):
    """FLASH_CR hook body that records sector erases only.
    Chained after flash_erase_fix.cr_write() on the one hook Renode allows per register."""
    if (value & STRT) and (value & SER):
        with open(path, "a") as f:
            f.write("ERASE sector=%d cr=0x%08x\n" % ((value >> 3) & 0xF, value))
    return value
