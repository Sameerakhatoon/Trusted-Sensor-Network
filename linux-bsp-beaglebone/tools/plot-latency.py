#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Turn run-latency.sh results into the RT-LAT-05 table and histograms.

    plot-latency.py <results-dir>... [--md docs/results/latency.md] [--png out.png]

Each results dir holds cyclictest's histogram.txt (-h 1000: one line per
microsecond bucket, "<us> <count>", then "# Min/Avg/Max" and "# Histogram
Overflows"). Percentiles come from the histogram itself; the maximum is
cyclictest's own (it is exact even past the histogram range). A run with
overflows is flagged, because its percentiles above the range are unknown.
"""
import argparse
import pathlib
import re
import sys


def parse(path):
    hist, summary = [], {}
    for line in pathlib.Path(path).read_text().splitlines():
        m = re.match(r"^(\d+)\s+(\d+)$", line)
        if m:
            hist.append((int(m.group(1)), int(m.group(2))))
            continue
        m = re.match(r"^# (Min|Avg|Max) Latencies:\s+(\d+)", line)
        if m:
            summary[m.group(1).lower()] = int(m.group(2))
        m = re.match(r"^# Histogram Overflows:\s+(\d+)", line)
        if m:
            summary["overflows"] = int(m.group(1))
    return hist, summary


def percentile(hist, total, q):
    need, seen = q * total, 0
    for us, n in hist:
        seen += n
        if seen >= need:
            return us
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dirs", nargs="+")
    ap.add_argument("--md")
    ap.add_argument("--png")
    a = ap.parse_args()
    rows = ["| Kernel | Load | Run | Min (us) | Avg (us) | p99.9 (us) | p99.99 (us) | Max (us) | Overflows |",
            "|---|---|---|---|---|---|---|---|---|"]
    series = []
    for d in a.dirs:
        d = pathlib.Path(d)
        hist, s = parse(d / "histogram.txt")
        total = sum(n for _, n in hist) + s.get("overflows", 0)
        if total == 0:
            print("no samples in %s" % d, file=sys.stderr)
            continue
        kernel, load = d.name.split("-")[:2]
        p999, p9999 = percentile(hist, total, 0.999), percentile(hist, total, 0.9999)
        rows.append("| %s | %s | %s | %s | %s | %s | %s | %s | %s%s |" % (
            kernel, load, d.name, s.get("min"), s.get("avg"), p999, p9999, s.get("max"),
            s.get("overflows", 0), " (percentiles above range unknown)" if s.get("overflows") else ""))
        series.append((d.name, hist))
    table = "\n".join(rows)
    print(table)
    if a.md:
        md = pathlib.Path(a.md)
        text = md.read_text() if md.exists() else ""
        start, end = "<!-- latency-table -->", "<!-- /latency-table -->"
        if start in text and end in text:
            text = text[:text.index(start) + len(start)] + "\n" + table + "\n" + text[text.index(end):]
        else:
            text += "\n%s\n%s\n%s\n" % (start, table, end)
        md.write_text(text)
    if a.png:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        fig, ax = plt.subplots(figsize=(9, 5))
        for name, hist in series:
            ax.step([u for u, _ in hist], [max(n, 0.5) for _, n in hist], where="mid", label=name)
        ax.set_yscale("log")
        ax.set_xlabel("latency (us)")
        ax.set_ylabel("samples")
        ax.legend()
        fig.savefig(a.png, dpi=120)


if __name__ == "__main__":
    main()
