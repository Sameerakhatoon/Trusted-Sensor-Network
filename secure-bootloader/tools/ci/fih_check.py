# SPDX-License-Identifier: Apache-2.0
"""CI-07: check that fault-injection hardening survives the compiler (spec s6.8.5, SB-CRY-07).

FIH is source-level intent; the optimiser is entitled to merge, reorder or delete what it sees as
redundant. This script disassembles the bootloader ELF and checks the compiled code still has:

  1. fih_eq_success as a real function (not inlined into one compare) with at least two
     comparisons and both FIH constants in its literal pool;
  2. a call to fih_delay between its two comparisons, so one glitch at a fixed offset cannot hit
     both (the first version failed this at -Os: the compiler scheduled the first comparison
     after the second delay);
  3. callers in image_verify (hash and signature) and in main (the re-check before the jump);
  4. the control-flow expected sums for boot and install in image_verify's literal pool.

Usage: fih_check.py build/fw-prod/firmware/bootloader.elf   (exit 1 on any failure)
"""

from __future__ import annotations

import re
import shutil
import subprocess
import sys

FIH_SUCCESS = 0x3CA5965A
FIH_FAILURE = 0xC35A69A5
CF = [0x00010003, 0x00020005, 0x00040009, 0x00080011, 0x00100021, 0x00200041, 0x00400081,
      0x00800101, 0x01000201]
CF_TAIL = 0x02000401
CF_BOOT = sum(CF) & 0xFFFFFFFF
CF_INSTALL = (CF_BOOT + CF_TAIL) & 0xFFFFFFFF


def disassemble(elf: str) -> dict[str, list[str]]:
    objdump = shutil.which("arm-none-eabi-objdump") or "objdump"
    out = subprocess.run([objdump, "-d", "--no-show-raw-insn", elf], capture_output=True, text=True,
                         check=True).stdout
    funcs: dict[str, list[str]] = {}
    cur = None
    for line in out.splitlines():
        m = re.match(r"^[0-9a-f]+ <([^>]+)>:$", line)
        if m:
            cur = m.group(1)
            funcs[cur] = []
        elif cur and line.strip():
            funcs[cur].append(line)
    return funcs


def words(body: list[str]) -> set[int]:
    return {int(m.group(1), 16) for ln in body if (m := re.search(r"\.word\s+0x([0-9a-f]+)", ln))}


def check(elf: str) -> list[str]:
    f = disassemble(elf)
    errors: list[str] = []
    body = f.get("fih_eq_success")
    if body is None:
        return ["fih_eq_success is not a function in the image (inlined or removed)"]
    seq = [("cmp" if re.search(r"\tcmp\s", ln) else "delay") for ln in body
           if re.search(r"\tcmp\s", ln) or "<fih_delay>" in ln]
    if seq.count("cmp") < 2:
        errors.append(f"fih_eq_success has {seq.count('cmp')} comparison(s), need 2")
    if not {FIH_SUCCESS, FIH_FAILURE} <= words(body):
        errors.append("fih_eq_success literal pool lacks FIH_SUCCESS or FIH_FAILURE")
    cmps = [i for i, s in enumerate(seq) if s == "cmp"]
    delays = [i for i, s in enumerate(seq) if s == "delay"]
    if len(cmps) >= 2 and not any(cmps[0] < d < cmps[-1] for d in delays):
        errors.append("no fih_delay between the two comparisons in fih_eq_success "
                      f"(order seen: {' '.join(seq)})")
    callers = {name for name, b in f.items() if any("<fih_eq_success>" in ln and "\tbl" in ln for ln in b)}
    for need in ("image_verify", "main"):
        if need not in callers:
            errors.append(f"{need} does not call fih_eq_success (callers: {sorted(callers)})")
    iv = f.get("image_verify", [])
    text = "\n".join(iv)
    for val in (CF_BOOT, CF_INSTALL):
        if val not in words(iv) and f"0x{val:x}" not in text:
            errors.append(f"image_verify does not contain the control-flow sum 0x{val:08x}")
    return errors


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    errors = check(sys.argv[1])
    for e in errors:
        print(f"CI-07 FAIL: {e}")
    if not errors:
        print("CI-07 OK: two separated comparisons, callers in image_verify and main, "
              "control-flow sums present")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
