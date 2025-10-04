# SPDX-License-Identifier: Apache-2.0
"""TEST_RUN name table: bmtool's protocol.TR against the firmware.

The firmware's TEST_RUN ids are the BM_TR_ enums in apps/test_agent
(test_cmds.h, periph_cmds.h, bench_cmds.h). Each TR name must map to the id
of the enum with the same name (BM_TR_ plus the name in upper case), every
enum must have its TR name, and no id may be used twice. Every name a HIL
test passes to Board.tr() must be in TR. Also checks that bmtool's GET_INFO
parser takes the appended dbgmcu_cr field and still reads the older, shorter
reply. Run directly or under pytest.
"""
import os
import re
import struct
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "bmtool"))

from bmtool import info, protocol  # noqa: E402

HEADERS = ["test_cmds.h", "periph_cmds.h", "bench_cmds.h"]
ENUM = re.compile(r"\bBM_TR_(\w+)\s*=\s*(\d+)\s*,")
HIL_CALL = re.compile(r"""\.tr\(\s*["'](\w+)["']""")


def firmware_ids():
    out = {}
    for h in HEADERS:
        text = open(os.path.join(ROOT, "apps", "test_agent", h)).read()
        for name, value in ENUM.findall(text):
            assert name.lower() not in out, f"BM_TR_{name} defined twice"
            out[name.lower()] = int(value)
    return out


def problems():
    fw = firmware_ids()
    out = []
    for name, tid in sorted(protocol.TR.items(), key=lambda kv: kv[1]):
        if name not in fw:
            out.append(f"TR['{name}'] = {tid}: no BM_TR_{name.upper()} in apps/test_agent")
        elif fw[name] != tid:
            out.append(f"TR['{name}'] = {tid} but BM_TR_{name.upper()} = {fw[name]}")
    for name, tid in sorted(fw.items(), key=lambda kv: kv[1]):
        if name not in protocol.TR:
            out.append(f"BM_TR_{name.upper()} = {tid} has no TR entry in bmtool")
    seen = {}
    for name, tid in fw.items():
        if tid in seen:
            out.append(f"id {tid} used by BM_TR_{seen[tid].upper()} and BM_TR_{name.upper()}")
        seen[tid] = name
    hil = os.path.join(ROOT, "tests", "hil")
    for fn in sorted(os.listdir(hil)):
        if fn.endswith(".py"):
            for name in HIL_CALL.findall(open(os.path.join(hil, fn)).read()):
                if name not in protocol.TR:
                    out.append(f"tests/hil/{fn}: board.tr('{name}') is not in TR")
    return out, len(fw)


def test_tr_matches_firmware_enums():
    out, n = problems()
    assert n > 0, "no BM_TR_ enums found"
    assert not out, "\n".join(out)


def _info_body(extra=b""):
    version = b"v0.9.2"
    body = bytes([1, len(version)]) + version + bytes(range(20))
    body += struct.pack("<IBIBIBBBIIBBI", 0x10076413, 1, 0x0C000000, 0, 1234, 0, 1, 2, 3, 4, 3, 0, 0)
    return body + extra


def test_info_reads_dbgmcu_cr_when_present():
    old = info.parse_info(_info_body())
    assert "dbgmcu_cr" not in old
    assert old["css_events"] == 0 and old["boot_count"] == 4 and old["dev_id"] == 0x413
    new = info.parse_info(_info_body(struct.pack("<I", 0x00000007)))
    assert new["dbgmcu_cr"] == 7
    assert {k: v for k, v in new.items() if k != "dbgmcu_cr"} == old


if __name__ == "__main__":
    found, count = problems()
    for p in found:
        print(p)
    print(f"check_tr_table: {count} firmware ids, {len(protocol.TR)} TR names, {len(found)} problems")
    sys.exit(1 if found else 0)
