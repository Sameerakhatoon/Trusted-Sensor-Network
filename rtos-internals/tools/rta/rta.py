#!/usr/bin/env python3
"""rta.py - deadline-monotonic priorities and response-time analysis.

Reads app/config/taskset.yaml (FW-ARC-01) and:
  * assigns priorities deadline-monotonically (Leung and Whitehead 1982),
    with `pin_top` tasks above everything;
  * runs response-time analysis per mode (Joseph and Pandya 1986; Audsley,
    Burns, Richardson, Tindell and Wellings 1993):
        R = C' + B + sum_{j in hp} ceil((R + J_j) / T_j) * C'_j
                   + sum_{isr} ceil(R / T_isr) * C_isr
    with C' = C * margin, iterated from R = C' + B until R stops changing or
    exceeds D (TA-RTA-03);
  * reports the Liu and Layland bound (TA-RTA-05);
  * analyses the CAN frames with the corrected analysis of Davis, Burns,
    Bril and Lukkien 2007 (FW-CAN-08);
  * writes app/generated/task_config.h and docs/timing/rta-report.md.

Exit status 1 when any task misses its deadline (CI gate T-SA-05) or, with
--check, when a generated file is stale (T-SA-06).
"""
import argparse
import math
import os
import sys

import yaml

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TASKSET = os.path.join(ROOT, "app", "config", "taskset.yaml")
CANIDS = os.path.join(ROOT, "app", "config", "can_ids.yaml")


# ----------------------------------------------------------------- theory

def ll_bound(n):
    """Liu and Layland utilisation bound for n tasks under RM."""
    return n * (2 ** (1.0 / n) - 1) if n > 0 else 1.0


def dm_order(tasks):
    """Highest priority first: pinned tasks, then shorter D, then name."""
    return sorted(tasks, key=lambda t: (0 if t.get("pin_top") else 1, t["d_us"], t["name"]))


def response_time(task, hp, isrs, margin=1.0, blocking=0.0, trace=None, limit=None):
    """Fixed-point iteration for one task. Returns (R, converged)."""
    c = task["c_us"] * margin
    r = c + blocking
    d = task["d_us"] if limit is None else limit
    while True:
        nxt = c + blocking
        for j in hp:
            nxt += math.ceil((r + j.get("j_us", 0)) / j["t_us"]) * j["c_us"] * margin
        for i in isrs:
            nxt += math.ceil(r / i["tmin_us"]) * i["c_us"]
        if trace is not None:
            trace.append(nxt)
        if abs(nxt - r) < 1e-9:
            return nxt, True
        if nxt > d:
            return nxt, False
        r = nxt


def analyse(cfg, mode):
    """RTA for every task active in `mode`. Returns rows highest first."""
    margin = cfg["margin"]
    tasks = [dict(t) for t in cfg["tasks"] if mode in t.get("modes", cfg["modes"])]
    for t in tasks:
        t["t_us"] = t["t_ms"] * 1000
        t["d_us"] = t["d_ms"] * 1000
        t["c_us"] = t.get("measured_c_us", t["c_us"])
        if mode == "download" and "download_c_us" in t:
            t["c_us"] = t.get("measured_download_c_us", t["download_c_us"])
            t["t_us"] = t.get("download_t_ms", t["t_ms"]) * 1000
    td = cfg["timer_daemon"]
    daemon = {"name": "timer_daemon", "t_us": td["t_ms"] * 1000, "c_us": td["c_us"], "j_us": 0}
    isrs = cfg["isr"]
    rows = []
    ordered = dm_order(tasks)
    for k, t in enumerate(ordered):
        hp = [daemon] + ordered[:k]
        b = t["b_us"]
        if mode == "download":
            b = max(b, cfg["download_blocking_us"])
        trace = []
        r, ok = response_time(t, hp, isrs, margin, b, trace)
        rows.append({"name": t["name"], "t_us": t["t_us"], "d_us": t["d_us"],
                     "c_us": t["c_us"], "b_us": b, "r_us": r, "ok": ok and r <= t["d_us"],
                     "trace": trace})
    return rows


def assign_priorities(cfg):
    """FreeRTOS priority per task: DM over all tasks in all modes."""
    tasks = [dict(t, d_us=t["d_ms"] * 1000) for t in cfg["tasks"]]
    top = cfg["freertos_prio_top_app"]
    out = {}
    for k, t in enumerate(dm_order(tasks)):
        out[t["name"]] = max(top - k, 1)
    return out


def utilisation(tasks, margin=1.0):
    return sum(t["c_us"] * margin / (t["t_ms"] * 1000) for t in tasks)


# ----------------------------------------------------------------- CAN (Davis et al. 2007)

def can_frame_us(bitrate, dlc=8):
    """Worst-case frame time with stuffing for an 11-bit ID (Davis 2007 eq. 1):
    (g + 8 s + 13 + floor((g + 8 s - 1) / 4)) bit times, g = 34."""
    g = 34
    bits = g + 8 * dlc + 13 + (g + 8 * dlc - 1) // 4
    return bits * 1e6 / bitrate


def can_rta(frames, bitrate):
    """frames: list of dicts name, id, t_us, j_us. Lower ID wins. Returns rows."""
    c = can_frame_us(bitrate)
    tau = 1e6 / bitrate
    frames = sorted(frames, key=lambda f: f["id"])
    rows = []
    for m, f in enumerate(frames):
        hp = frames[:m]
        lp = frames[m + 1:]
        b = c if lp else 0.0  # one lower-priority frame already on the wire
        # busy period at level m
        t = c
        while True:
            nxt = b + sum(math.ceil((t + h["j_us"]) / h["t_us"]) * c for h in hp + [f])
            if nxt == t:
                break
            t = nxt
            if t > 10 * f["t_us"]:
                break
        q_max = math.ceil((t + f["j_us"]) / f["t_us"])
        worst = 0.0
        for q in range(q_max):
            w = b + q * c
            while True:
                nxt = b + q * c + sum(math.ceil((w + h["j_us"] + tau) / h["t_us"]) * c for h in hp)
                if nxt == w:
                    break
                w = nxt
                if w > 10 * f["t_us"]:
                    break
            worst = max(worst, f["j_us"] + w - q * f["t_us"] + c)
        rows.append({"name": f["name"], "id": f["id"], "t_us": f["t_us"], "r_us": worst,
                     "ok": worst <= f["t_us"]})
    return rows


def can_frames_from_contract():
    with open(CANIDS) as fh:
        c = yaml.safe_load(fh)
    frames = []
    for fr in c["frames"]:
        period = fr["period_ms"] or fr.get("inhibit_ms", 1000)
        nodes = range(c["bus"]["node_min"], c["bus"]["node_max"] + 1) if fr["per_node"] else [0]
        for n in nodes:
            frames.append({"name": f"{fr['name']}+{n}" if fr["per_node"] else fr["name"],
                           "id": fr["id"] + n, "t_us": period * 1000, "j_us": 2000})
    return frames, c["bus"]["bitrate"]


# ----------------------------------------------------------------- outputs

def gen_header(cfg, prios):
    L = ["/* task_config.h - GENERATED by tools/rta/rta.py from app/config/taskset.yaml.",
         " * Priorities are deadline monotonic (ADR-002). Do not edit. */",
         "#ifndef TASK_CONFIG_H", "#define TASK_CONFIG_H", "",
         f"#define TASKSET_TICK_HZ {cfg['tick_hz']}u",
         f"#define TASKSET_PRIO_TIMER {cfg['freertos_prio_timer']}u",
         f"#define TASKSET_STOP_THRESHOLD_MS {cfg['stop_threshold_ms']}u",
         f"#define TASKSET_COUNT {len(cfg['tasks'])}u", ""]
    L.append("typedef enum {")
    for i, t in enumerate(cfg["tasks"]):
        L.append(f"    TASK_{t['name'].upper()} = {i},")
    L.append("} task_id_t;")
    L.append("")
    for t in cfg["tasks"]:
        n = t["name"].upper()
        w = t.get("wdg", {})
        L += [f"#define TASK_{n}_PRIO {prios[t['name']]}u",
              f"#define TASK_{n}_PERIOD_MS {t['t_ms']}u",
              f"#define TASK_{n}_DEADLINE_MS {t['d_ms']}u",
              f"#define TASK_{n}_BUDGET_US {t.get('measured_c_us', t['c_us'])}u",
              f"#define TASK_{n}_STACK_WORDS {t['stack_words']}u",
              f"#define TASK_{n}_TRACE_ID {t['trace_id']}u",
              f"#define TASK_{n}_WDG_WINDOW_MS {w.get('window_ms', 0)}u",
              f"#define TASK_{n}_WDG_EXEMPT_IDLE {1 if w.get('exempt_when_idle') else 0}u"]
        if "download_c_us" in t:
            L.append(f"#define TASK_{n}_DOWNLOAD_BUDGET_US "
                     f"{t.get('measured_download_c_us', t['download_c_us'])}u")
    L.append("")
    L.append("/* One row per task, in task_id_t order, for the monitors and DID 0xFD20. */")
    L.append("#define TASKSET_TABLE(X) \\")
    for t in cfg["tasks"]:
        n = t["name"].upper()
        L.append(f"    X(TASK_{n}, \"{t['name']}\", TASK_{n}_PRIO, TASK_{n}_PERIOD_MS, "
                 f"TASK_{n}_DEADLINE_MS, TASK_{n}_BUDGET_US, TASK_{n}_STACK_WORDS, "
                 f"TASK_{n}_TRACE_ID, TASK_{n}_WDG_WINDOW_MS, TASK_{n}_WDG_EXEMPT_IDLE) \\")
    L.append("")
    L += ["", "#endif /* TASK_CONFIG_H */", ""]
    return "\n".join(L)


def fmt_ms(us):
    return f"{us / 1000:.3f}"


def gen_report(cfg, prios, results, set_b, can_rows):
    L = ["# Response-time analysis (generated)", "",
         "Generated by `tools/rta/rta.py` from `app/config/taskset.yaml`. **Every C here is a",
         "budget (estimate), not a measurement**, until the hardware stress run (T-HIL-09)",
         "fills `measured_c_us`. Emulator timings are never used. Margin factor:",
         f"{cfg['margin']}.", ""]
    for mode, rows in results.items():
        u = sum(r["c_us"] * cfg["margin"] / r["t_us"] for r in rows)
        L += [f"## Mode: {mode}", "",
              f"Utilisation with margin: {u * 100:.1f} percent; Liu and Layland bound for "
              f"{len(rows)} tasks: {ll_bound(len(rows)) * 100:.1f} percent.", "",
              "| Task | Prio | T (ms) | D (ms) | C budget (ms) | B (ms) | R (ms) | R <= D |",
              "|---|---|---|---|---|---|---|---|"]
        for r in rows:
            L.append(f"| {r['name']} | {prios[r['name']]} | {fmt_ms(r['t_us'])} | {fmt_ms(r['d_us'])} | "
                     f"{fmt_ms(r['c_us'])} | {fmt_ms(r['b_us'])} | {fmt_ms(r['r_us'])} | "
                     f"{'yes' if r['ok'] else 'NO'} |")
        L.append("")
        env = next((r for r in rows if r["name"] == "env_task"), None)
        if env:
            L.append("Iteration for env_task (ms): " + " -> ".join(fmt_ms(x) for x in env["trace"]))
            L.append("")
    L += ["## Why the utilisation bound is only sufficient (TA-RTA-05)", "",
          "| Task | T (ms) | D (ms) | C (ms) |", "|---|---|---|---|"]
    for t in set_b["tasks"]:
        L.append(f"| {t['name']} | {t['t_ms']} | {t['d_ms']} | {t['c_us'] / 1000} |")
    L += ["", f"U = {set_b['u'] * 100:.1f} percent exceeds the bound {set_b['bound'] * 100:.1f} "
          f"percent, so the bound cannot say the set is schedulable. RTA gives the lowest "
          f"priority task R = {fmt_ms(set_b['r'])} ms against D = {fmt_ms(set_b['d'])} ms: "
          "schedulable.", "",
          "## CAN bus: worst-case response of the node frames (FW-CAN-08)", "",
          f"Worst-case frame time with bit stuffing: {can_frame_us(500000):.0f} us at 500 kbit/s "
          "(Davis et al. 2007, eq. 1); queuing jitter 2 ms; 8 nodes.", "",
          "| Frame | ID | Period (ms) | R (ms) |", "|---|---|---|---|"]
    shown = [r for r in can_rows if r["name"].endswith("+8") or "+" not in r["name"]]
    for r in shown:
        L.append(f"| {r['name']} | 0x{r['id']:03X} | {fmt_ms(r['t_us'])} | {fmt_ms(r['r_us'])} |")
    L += ["", "Rows show node 8, the lowest priority instance of each frame.", ""]
    return "\n".join(L)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    with open(TASKSET) as fh:
        cfg = yaml.safe_load(fh)
    prios = assign_priorities(cfg)
    results = {m: analyse(cfg, m) for m in cfg["modes"]}
    sb = [dict(t, t_us=t["t_ms"] * 1000, d_us=t["d_ms"] * 1000) for t in cfg["example_set_b"]]
    order = dm_order(sb)
    r_low, _ = response_time(order[-1], order[:-1], [], 1.0, 0.0)
    set_b = {"tasks": cfg["example_set_b"], "u": utilisation(cfg["example_set_b"]),
             "bound": ll_bound(len(sb)), "r": r_low, "d": order[-1]["d_us"]}
    frames, bitrate = can_frames_from_contract()
    can_rows = can_rta(frames, bitrate)

    outs = {"app/generated/task_config.h": gen_header(cfg, prios),
            "docs/timing/rta-report.md": gen_report(cfg, prios, results, set_b, can_rows)}
    stale = []
    for rel, text in outs.items():
        path = os.path.join(ROOT, rel)
        old = open(path).read() if os.path.exists(path) else None
        if old != text:
            stale.append(rel)
            if not args.check:
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", newline="\n") as fh:
                    fh.write(text)
    bad = [(m, r["name"]) for m, rows in results.items() for r in rows if not r["ok"]]
    bad += [("can", r["name"]) for r in can_rows if not r["ok"]]
    if args.verbose or bad:
        for m, rows in results.items():
            for r in rows:
                print(f"{m:9s} {r['name']:12s} R={r['r_us'] / 1000:8.3f} ms D={r['d_us'] / 1000:8.1f} ms "
                      f"{'ok' if r['ok'] else 'MISS'}")
    if bad:
        print("UNSCHEDULABLE: " + ", ".join(f"{m}:{n}" for m, n in bad))
        return 1
    if args.check and stale:
        print("stale generated files: " + ", ".join(stale))
        return 1
    print("schedulable; " + ("up to date" if not stale else "wrote " + ", ".join(stale)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
