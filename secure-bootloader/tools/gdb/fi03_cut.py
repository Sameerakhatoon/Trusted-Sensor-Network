# SPDX-License-Identifier: Apache-2.0
"""FI-03: debugger-driven power-cut sweep (spec s6.19.2 level 3), a GDB Python script.

A breakpoint sits on the instruction after the write that starts a flash operation (STRT for an
erase, the first word write for a program) in hal_flash.c, found by symbol. At hit number N the
script issues `monitor reset run` through OpenOCD (SRST). On silicon the flash controller keeps
erasing while the core is halted, so the reset lands mid-erase; a word program (about 16 us)
completes first, so for programs this is an "after" cut.

Usage (one cut per invocation; test/hil/test_fi_board.py loops over N):
  arm-none-eabi-gdb -batch -x tools/gdb/fi03_cut.py -ex "fi03 N" build/fw-dev/firmware/bootloader.elf
with OpenOCD running (`openocd -f board/stm32f4discovery.cfg`).
"""

import gdb  # type: ignore[import-not-found]

OP_SYMBOLS = ("hal_flash_erase_started", "hal_flash_prog_started")


class Fi03(gdb.Command):
    """fi03 N: reset the target at the N-th flash operation (0-based), then detach."""

    def __init__(self) -> None:
        super().__init__("fi03", gdb.COMMAND_USER)

    def invoke(self, arg: str, from_tty: bool) -> None:
        target = int(arg)
        gdb.execute("target extended-remote :3333")
        gdb.execute("monitor reset halt")
        bps = []
        for sym in OP_SYMBOLS:
            try:
                bps.append(gdb.Breakpoint(sym, internal=True))
            except gdb.error as e:
                raise gdb.GdbError(f"{sym} not in the ELF (fw-hil marks the op starts): {e}") from e
        hits = 0
        while True:
            gdb.execute("continue")
            hits += 1
            if hits - 1 == target:
                pc = int(gdb.parse_and_eval("$pc"))
                gdb.write(f"FI03 cut at op {target} pc=0x{pc:08x}\n")
                for b in bps:
                    b.delete()
                gdb.execute("monitor reset run")
                gdb.execute("detach")
                return


Fi03()
