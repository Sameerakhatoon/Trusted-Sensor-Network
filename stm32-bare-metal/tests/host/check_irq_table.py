# SPDX-License-Identifier: Apache-2.0
"""UT-IRQ-01: every interrupt this repo enables takes its level from the one
priority table in bsp/board/irq_prio.h (BM-IRQ-02).

Scans drivers, services and apps for bm_nvic_enable, bm_nvic_enable_rtos,
bm_exti_irq_enable and bm_dma_irq_enable calls and checks that the level
argument is a BM_PRIO_ name defined in the table. A numeric literal or an
unknown name fails. Run directly or under pytest.
"""
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CALL = re.compile(r"\b(bm_nvic_enable_rtos|bm_nvic_enable|bm_exti_irq_enable|bm_dma_irq_enable)\s*\(([^;]*?)\)\s*[;)]",
                  re.S)


def table():
    text = open(os.path.join(ROOT, "bsp", "board", "irq_prio.h")).read()
    return set(re.findall(r"#define\s+(BM_PRIO_\w+)\s", text))


def calls():
    for layer in ("drivers", "services", "apps"):
        for dirpath, _dirs, files in os.walk(os.path.join(ROOT, layer)):
            for fn in files:
                if not fn.endswith(".c"):
                    continue
                path = os.path.join(dirpath, fn)
                src = open(path).read()
                for m in CALL.finditer(src):
                    if "{" in m.group(0) or "uint8_t" in m.group(2):
                        continue  # a definition or declaration, not a call
                    args = [a.strip() for a in m.group(2).split(",")]
                    line = src[:m.start()].count("\n") + 1
                    yield os.path.relpath(path, ROOT), line, m.group(1), args


def problems():
    names = table()
    out = []
    seen = 0
    for path, line, fn, args in calls():
        if path.startswith(os.path.join("drivers", "nvic")):
            continue  # the definitions and internal forwarding
        level = args[-1]
        seen += 1
        if fn == "bm_nvic_enable" and level in ("level",):
            continue  # forwarding wrappers (bm_exti_irq_enable, bm_dma_irq_enable)
        if level not in names:
            out.append(f"{path}:{line}: {fn} level '{level}' is not a BM_PRIO_ name from irq_prio.h")
    return out, seen


def test_UT_IRQ_01_every_enable_uses_the_table():
    out, seen = problems()
    assert seen > 0, "no interrupt enables found"
    assert not out, "\n".join(out)


if __name__ == "__main__":
    out, seen = problems()
    for o in out:
        print(o)
    print(f"check_irq_table: {seen} enable calls, {len(out)} problems")
    sys.exit(1 if out else 0)
