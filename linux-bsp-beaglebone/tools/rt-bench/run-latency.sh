#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# One cyclictest run of the RT-LAT matrix (RT-LAT-04):
#   run-latency.sh <idle|load> <duration, e.g. 1h> [label]
# Results go to /data/rt/<kernel>-<load>-<date>/: the histogram, the
# summary, the kernel config and the governor, for tools/plot-latency.py.
# The governor is fixed to performance for every run.
set -eu
load=${1:?idle or load}
dur=${2:?duration}
label=${3:-}
kernel=$(uname -r)
case "$(uname -v)" in *PREEMPT_RT*) kind=rt ;; *PREEMPT*) kind=preempt ;; *) kind=stock ;; esac
out=/data/rt/${kind}-${load}-$(date +%Y%m%d-%H%M%S)${label:+-$label}
mkdir -p "$out"
for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
	[ -w "$g" ] && echo performance >"$g"
done
{ uname -a; cat /proc/cmdline; cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null; } >"$out/system.txt"
[ -r /proc/config.gz ] && zcat /proc/config.gz | grep -E "PREEMPT|HZ_|CPU_IDLE|CPU_FREQ" >"$out/config.txt" || true
[ "$load" = load ] && load-profile.sh start
trap '[ "$load" = load ] && load-profile.sh stop' EXIT
# -m lock memory, -p 95 SCHED_FIFO 95, -i 1000 us interval, -h 1000 us
# histogram (values beyond land in the overflow count, which is checked)
cyclictest -m -p 95 -i 1000 -h 1000 -q -D "$dur" >"$out/histogram.txt"
grep -E "^# (Min|Avg|Max|Histogram Overflows)" "$out/histogram.txt" | tee "$out/summary.txt"
echo "results in $out ($kind kernel $kernel)"
