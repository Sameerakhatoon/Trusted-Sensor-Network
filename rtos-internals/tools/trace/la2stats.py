#!/usr/bin/env python3
"""la2stats.py - turn a logic-analyzer capture of the trace pins into timing
statistics (spec 6.26, TA-TRC-06).

Channel map (spec 4.2): D0..D2 task ID (PE8..PE10), D3 ISR active (PE11),
D4 tick or wake (PE12), D5 marker (PE13). Convert a sigrok capture first:

    sigrok-cli -i captures/x.sr -O vcd > x.vcd
    python3 tools/trace/la2stats.py x.vcd --task 3

Reports, from the pins alone: share of time per task ID (ID 0 is idle, so
CPU load = 1 - share of ID 0), ISR count and durations, and for the task
whose job is bracketed by the marker: execution intervals and response time
from its release (the last tick edge at or before the marker rises) to the
marker falling.
"""
import argparse
import sys
from collections import defaultdict


def parse_vcd(text):
    """Return (timescale_s, {channel_index: [(t, value), ...]})."""
    scale = 1e-9
    ids = {}
    changes = defaultdict(list)
    t = 0
    lines = iter(text.splitlines())
    for line in lines:
        s = line.strip()
        if s.startswith("$timescale"):
            body = s.replace("$timescale", "").replace("$end", "").strip()
            if not body:
                body = next(lines).strip()
            num = "".join(ch for ch in body if ch.isdigit()) or "1"
            unit = body[len(num):].strip() if body.startswith(num) else body.lstrip("0123456789 ")
            scale = int(num) * {"s": 1, "ms": 1e-3, "us": 1e-6, "ns": 1e-9, "ps": 1e-12}[unit]
        elif s.startswith("$var"):
            parts = s.split()
            code, name = parts[3], parts[4]
            idx = int("".join(ch for ch in name if ch.isdigit()))
            ids[code] = idx
        elif s.startswith("#"):
            t = int(s[1:])
        elif s and s[0] in "01" and s[1:] in ids:
            changes[ids[s[1:]]].append((t, int(s[0])))
    changes[-1] = [(t, 0)]  # pseudo channel: the last timestamp is the capture end
    return scale, changes


def value_at(series, t):
    v = 0
    for ts, val in series:
        if ts > t:
            break
        v = val
    return v


def analyse(scale, ch, task=None):
    end = max((s[-1][0] for s in ch.values() if s), default=0)
    edges = sorted({t for c in (0, 1, 2) for t, _ in ch.get(c, [])} | {0, end})
    share = defaultdict(float)
    for a, b in zip(edges, edges[1:]):
        tid = sum(value_at(ch.get(c, []), a) << c for c in (0, 1, 2))
        share[tid] += (b - a)
    total = float(end) or 1.0
    out = {"duration_s": end * scale,
           "share": {k: v / total for k, v in sorted(share.items())}}
    out["cpu_load"] = 1.0 - out["share"].get(0, 0.0)
    isr = ch.get(3, [])
    durs, rise = [], None
    for t, v in isr:
        if v == 1:
            rise = t
        elif rise is not None:
            durs.append((t - rise) * scale)
            rise = None
    out["isr"] = {"count": len(durs), "max_s": max(durs, default=0.0),
                  "mean_s": sum(durs) / len(durs) if durs else 0.0}
    if task is not None:
        ticks = [t for t, v in ch.get(4, []) if v == 1]
        resp, rise = [], None
        for t, v in ch.get(5, []):
            if v == 1:
                rise = t
            elif rise is not None:
                rel = max((k for k in ticks if k <= rise), default=rise)
                resp.append((t - rel) * scale)
                rise = None
        out["response"] = {"jobs": len(resp), "max_s": max(resp, default=0.0),
                           "min_s": min(resp, default=0.0),
                           "mean_s": sum(resp) / len(resp) if resp else 0.0,
                           "histogram": histogram(resp)}
    return out


def histogram(xs, bins=10):
    if not xs:
        return []
    lo, hi = min(xs), max(xs)
    width = (hi - lo) / bins or 1e-9
    counts = [0] * bins
    for x in xs:
        counts[min(int((x - lo) / width), bins - 1)] += 1
    return [(lo + i * width, c) for i, c in enumerate(counts)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("vcd")
    ap.add_argument("--task", type=int, help="trace ID whose jobs the marker brackets")
    a = ap.parse_args()
    scale, ch = parse_vcd(open(a.vcd).read())
    r = analyse(scale, ch, a.task)
    print(f"capture {r['duration_s'] * 1e3:.3f} ms, CPU load {r['cpu_load'] * 100:.2f} percent")
    for tid, s in r["share"].items():
        print(f"  task ID {tid}: {s * 100:6.2f} percent")
    i = r["isr"]
    print(f"ISRs: {i['count']}, max {i['max_s'] * 1e6:.2f} us, mean {i['mean_s'] * 1e6:.2f} us")
    if "response" in r:
        p = r["response"]
        print(f"task {a.task}: {p['jobs']} jobs, response min {p['min_s'] * 1e3:.3f} ms, "
              f"mean {p['mean_s'] * 1e3:.3f} ms, max {p['max_s'] * 1e3:.3f} ms")
        for lo, c in p["histogram"]:
            print(f"  {lo * 1e3:9.3f} ms  {'#' * c}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
