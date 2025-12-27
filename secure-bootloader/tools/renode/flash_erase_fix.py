# SPDX-License-Identifier: Apache-2.0
"""Correct the sector sizes of Renode 1.17's STM32F4 flash controller (RM0090 s3.3, table 5).

Found by EM-15, the first image long enough to cross into the upper half of sector 5: a sector
erase of SNB 4 cleared only 16 KB (sector 4 is 64 KB) and of SNB 5 only 64 KB (sector 5 is
128 KB); sectors 6 to 11 were right. Installed on writes to FLASH_CR, this erases the rest of the
sector when an erase of sector 4 or 5 starts; the controller model erases the part it knows about
as usual. Runs in Renode's IronPython (Python 2.7).
"""

SER = 1 << 1
STRT = 1 << 16
# sector: (first address the model misses, bytes it misses)
MISSED = {4: (0x08014000, 0xC000), 5: (0x08030000, 0x10000)}


def _bus():
    # Per-register hooks get only `self` (the peripheral), not `machine`; the tests run one
    # machine at a time, so take it from the emulation.
    from Antmicro.Renode.Core import EmulationManager

    for m in EmulationManager.Instance.CurrentEmulation.Machines:
        return m.SystemBus
    return None


def cr_write(value):
    if (value & STRT) and (value & SER):
        sector = (value >> 3) & 0xF
        if sector in MISSED:
            from System import Array, Byte

            start, n = MISSED[sector]
            bus = _bus()
            if bus is not None:
                bus.WriteBytes(Array[Byte]([0xFF] * n), start)
    return value
