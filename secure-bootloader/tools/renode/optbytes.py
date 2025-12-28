# SPDX-License-Identifier: Apache-2.0
"""Option-byte model for Renode's STM32F4 flash controller (M9; RM0090 s3.6.4, s3.7, s3.9).

Renode maps the option bytes but enforces nothing. This model sits on the flash controller's
per-register hooks and gives the behaviour the bootloader relies on:

  OPTKEYR (0x08)  OPTKEY1 0x08192A3B then OPTKEY2 0x4C5D6E7F clears OPTLOCK; any other write
                  while locked locks FLASH_OPTCR until the next reset (RM0090 s3.6.2: "a wrong
                  sequence ... locks the register until the next reset"), which is what
                  protect_lock_until_reset() does on purpose.
  OPTCR (0x14)    reads return the model's value; writes while unlocked update it; OPTSTRT
                  commits it (it persists across machine resets, as option bytes do); setting
                  OPTLOCK locks it again.
  CR (0x10)       a sector erase (SER + STRT) of a write-protected sector (nWRPi = 0) is
                  suppressed and WRPERR is reported in SR (0x0C) until cleared.
  SR (0x0C)       reads show WRPERR after a refused erase, until it is written back as 1.

A machine reset ends the lock-until-reset state: tools/renode/reset_macro.resc bumps
sys.tsn_resets, the same way repo 1's reset model hands RCC_CSR over through sys.

Runs in Renode's IronPython (Python 2.7): no f-strings. Wiring (test/renode/em14_protection.robot):
    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x08 "...; value = optbytes.keyr(value, INIT)"
    ... AddBeforeWriteDoubleWordHook 0x14 "...optcr_write(value, INIT)"
    ... AddAfterReadDoubleWordHook 0x14 "...optcr_read(value, INIT)"
    ... AddBeforeWriteDoubleWordHook 0x10 "...cr_write(value, INIT)"
    ... AddBeforeWriteDoubleWordHook 0x0C "...sr_write(value, INIT)"
    ... AddAfterReadDoubleWordHook 0x0C "...sr_read(value, INIT)"
INIT is the initial FLASH_OPTCR value (the "factory" option bytes) for this machine.
"""

OPTKEY1 = 0x08192A3B
OPTKEY2 = 0x4C5D6E7F
OPTLOCK = 1 << 0
OPTSTRT = 1 << 1
SER = 1 << 1
STRT = 1 << 16
WRPERR = 1 << 4
MUTABLE = 0x0FFFFFEC  # nWRP 27:16, RDP 15:8, nRST_STDBY/STOP 7:6, WDG_SW 5, BOR_LEV 3:2

_m = {}


def _state(init):
    import sys

    gen = getattr(sys, "tsn_resets", 0)
    if _m.get("init") != init:
        _m.clear()
        _m.update(init=init, ob=init & ~(OPTLOCK | OPTSTRT), locked=True, hard=False, key1=False,
                  pending=init & ~(OPTLOCK | OPTSTRT), wrperr=False, gen=gen)
    if _m["gen"] != gen:  # a machine reset since the last access
        _m.update(locked=True, hard=False, key1=False, pending=_m["ob"], wrperr=False, gen=gen)
    return _m


def keyr(value, init):
    s = _state(init)
    if s["hard"] or not s["locked"]:
        return value  # locked until reset (every write ignored), or already unlocked
    if not s["key1"] and value == OPTKEY1:
        s["key1"] = True
    elif s["key1"] and value == OPTKEY2:
        s["locked"] = False
        s["key1"] = False
    else:
        s["hard"] = True  # wrong sequence: locked until the next reset
        s["key1"] = False
    return value


def optcr_write(value, init):
    s = _state(init)
    if s["locked"]:
        return value
    s["pending"] = value & MUTABLE
    if value & OPTSTRT:
        s["ob"] = s["pending"]  # programmed; the real part reloads them at the next reset
    if value & OPTLOCK:
        s["locked"] = True
    return value


def optcr_read(value, init):
    s = _state(init)
    shown = s["ob"] if s["locked"] else s["pending"]
    return (shown & MUTABLE) | (OPTLOCK if s["locked"] else 0)


def cr_write(value, init):
    s = _state(init)
    if (value & STRT) and (value & SER):
        sector = (value >> 3) & 0xF
        if sector < 12 and not ((s["ob"] >> (16 + sector)) & 1):
            s["wrperr"] = True
            return value & ~STRT  # the erase does not start
    return value


def sr_write(value, init):
    s = _state(init)
    if value & WRPERR:
        s["wrperr"] = False
    return value


def sr_read(value, init):
    s = _state(init)
    return value | (WRPERR if s["wrperr"] else 0)
