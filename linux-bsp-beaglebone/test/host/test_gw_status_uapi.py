# SPDX-License-Identifier: Apache-2.0
"""T-HOST-40: gw_status.h compiles as C11 and C++17 with -Wall -Werror, and
the ioctl numbers decode to the expected direction, size, type and number
(asm-generic ioctl encoding: nr bits 0-7, type 8-15, size 16-29, dir 30-31).
"""
import pathlib
import re
import shutil
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
HDR = REPO / "kernel/drivers/gw-status"

PROBE = r"""
#include <stdio.h>
#include "gw_status.h"
int main(void)
{
	printf("%u %u %u %zu %zu\n", (unsigned)GW_STATUS_SET_PATTERN,
	       (unsigned)GW_STATUS_GET_STATE, (unsigned)GW_STATUS_CLEAR_STATS,
	       sizeof(struct gw_status_event), sizeof(struct gw_status_state));
	return 0;
}
"""


def decode(n):
    return {"nr": n & 0xFF, "type": (n >> 8) & 0xFF, "size": (n >> 16) & 0x3FFF,
            "dir": (n >> 30) & 3}


@pytest.mark.parametrize("lang,std,compiler", [("c", "c11", "gcc"), ("c++", "c++17", "g++")])
def test_compiles_and_decodes(tmp_path, lang, std, compiler):
    if not shutil.which(compiler):
        pytest.skip(f"{compiler} missing")
    src = tmp_path / ("probe.c" if lang == "c" else "probe.cpp")
    src.write_text(PROBE)
    exe = tmp_path / "probe"
    subprocess.run([compiler, f"-std={std}", "-Wall", "-Wextra", "-Werror", "-I", str(HDR),
                    str(src), "-o", str(exe)], check=True)
    set_p, get_s, clear, ev, st = map(int, subprocess.run([str(exe)], capture_output=True,
                                                         text=True, check=True).stdout.split())
    assert decode(set_p) == {"nr": 1, "type": ord("g"), "size": 4, "dir": 1}      # _IOW
    assert decode(get_s) == {"nr": 2, "type": ord("g"), "size": 16, "dir": 2}     # _IOR
    assert decode(clear) == {"nr": 3, "type": ord("g"), "size": 0, "dir": 0}      # _IO
    assert ev == 16 and st == 16   # no padding differences between 32 and 64 bit


def test_compiles_for_32bit_arm(tmp_path):
    cc = shutil.which("arm-linux-gnueabihf-gcc")
    if not cc:
        pytest.skip("no ARM cross compiler")
    src = tmp_path / "probe.c"
    src.write_text(PROBE.replace("printf", "(void)printf"))
    subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-I", str(HDR), "-c", str(src),
                    "-o", str(tmp_path / "probe.o")], check=True)


def test_driver_avoids_the_deprecated_system_wq():
    """Linux 7.3 marks system_wq deprecated (__WQ_DEPRECATED warns on first
    use): the driver queues on system_dfl_wq or system_percpu_wq instead."""
    src = (HDR / "gw_status.c").read_text()
    code = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    code = re.sub(r"//[^\n]*", "", code)
    assert not re.search(r"\bsystem_wq\b", code)
    assert "system_dfl_wq" in code
