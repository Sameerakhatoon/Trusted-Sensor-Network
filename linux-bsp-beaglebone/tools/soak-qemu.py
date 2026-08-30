#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Emulated soak of the QEMU gateway (spec 8a, the emulated soak).

Boots the production QEMU image once and then, for GW_SOAK_HOURS hours:

- runs node telemetry continuously: one node_sim feeds node 1 and node 2
  telemetry on can1 (and answers UDS), so gatewayd decodes and stores to
  SQLite the whole run;
- applies periodic load: a stress-ng cycle every GW_SOAK_LOAD_EVERY_MIN min;
- pushes a signed-image update every GW_SOAK_UPDATE_EVERY_MIN min with gwctl
  against that same node_sim (the in-image /usr/share/gw-test/images node);
- samples health every GW_SOAK_SAMPLE_MIN min: gatewayd RSS, the telemetry
  row count (samples table), free memory, systemd NRestarts (a non-zero
  value means the watchdog or a crash restarted it), and any
  oom/watchdog/BUG/use-after-free line in dmesg.

The point is leak and reset detection: RSS and the SQLite file should grow
only with retained telemetry (bounded by retention), gatewayd must never be
killed by its watchdog, and the loop must keep up. Every sample is a log
line; an anomaly is flagged but never stops the soak (a reset is exactly
what we want recorded).

    GW_QEMU_IMAGES=~/bsp-build/out/qemu_arm_gateway/images \
    GW_SOAK_HOURS=1.5 GW_SOAK_LOG=~/bsp-build/stage2-logs/soak.log \
    python3 tools/soak-qemu.py

This is an emulator soak: QEMU runs one TCG core, so timing is the host's,
not the board's. The board soak is a separate, pending-hardware run.
"""
import datetime
import os
import pathlib
import sys
import time
import traceback

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO / "test/qemu"))
from gwqemu import Gateway, copy_sd  # noqa: E402

IMAGES = pathlib.Path(os.environ.get(
    "GW_QEMU_IMAGES", os.path.expanduser("~/bsp-build/out/qemu_arm_gateway/images")))
LOG = pathlib.Path(os.environ.get("GW_SOAK_LOG", str(IMAGES / "soak.log")))
HOURS = float(os.environ.get("GW_SOAK_HOURS", "24"))
SAMPLE_MIN = float(os.environ.get("GW_SOAK_SAMPLE_MIN", "5"))
LOAD_EVERY_MIN = float(os.environ.get("GW_SOAK_LOAD_EVERY_MIN", "30"))
UPDATE_EVERY_MIN = float(os.environ.get("GW_SOAK_UPDATE_EVERY_MIN", "180"))
IMG = "/usr/share/gw-test/images"


def log(msg):
    line = f"{datetime.datetime.utcnow().isoformat()}Z {msg}"
    with open(LOG, "a") as f:
        f.write(line + "\n")
    print(line, flush=True)


def sample(gw, baseline):
    flags = []
    active, _ = gw.run("systemctl is-active gatewayd", timeout=60)
    if active.strip() != "active":
        flags.append(f"gatewayd={active.strip()}")
    nrestarts, _ = gw.run("systemctl show -p NRestarts --value gatewayd", timeout=60)
    nrestarts = nrestarts.strip()
    if nrestarts not in ("0", ""):
        flags.append(f"NRestarts={nrestarts}")
    rss, _ = gw.run("awk '/VmRSS/{print $2}' /proc/$(pidof gatewayd)/status 2>/dev/null", timeout=60)
    rss = rss.strip() or "?"
    rows, _ = gw.run("sqlite3 /data/gatewayd/telemetry.db "
                     "'select count(*) from samples' 2>/dev/null", timeout=60)
    rows = rows.strip() or "?"
    memfree, _ = gw.run("awk '/MemAvailable/{print $2}' /proc/meminfo", timeout=60)
    status, _ = gw.run("gwctl status 2>/dev/null | head -c 300", timeout=60)
    bad, _ = gw.run("dmesg | grep -iE 'Out of memory|watchdog|BUG:|Oops|use-after-free' | tail -3",
                    timeout=60)
    if bad.strip():
        flags.append("dmesg:" + bad.strip().replace("\n", " | ")[:120])
    if baseline is None:
        baseline = rss
    log(f"SAMPLE rss_kb={rss} base_kb={baseline} rows={rows} memavail_kb={memfree.strip()} "
        f"nrestart={nrestarts} status={status.strip()[:140]} "
        + (("FLAGS " + "; ".join(flags)) if flags else "ok"))
    return baseline


def update_cycle(gw):
    gw.run(f"gwctl update --node 1 {IMG}/v130-a.simg {IMG}/v130-b.simg", timeout=120)
    for _ in range(180):
        r, _ = gw.run("gwctl progress --node 1 2>/dev/null", timeout=60)
        if any(s in r for s in ('"state":"DONE"', '"state":"FAILED"', '"state":"REJECTED"')):
            return r.strip()[:200]
        time.sleep(5)
    return "timeout"


def main():
    LOG.parent.mkdir(parents=True, exist_ok=True)
    if not (IMAGES / "sdcard.img").exists():
        log(f"ABORT: no image at {IMAGES}")
        return 2
    sd = copy_sd(IMAGES, IMAGES.parent / "soak-sdcard.img")
    log(f"SOAK start image={IMAGES} hours={HOURS} sd={sd}")
    gw = Gateway(IMAGES, sd, log=str(LOG) + ".console.log")
    gw.start()
    gw.wait_login()
    log(f"booted boot_state={getattr(gw, 'boot_state', '?')}")
    gw.run("nohup python3 /usr/libexec/gw-test/node_sim.py --iface can1 --nodes 1,2 "
           "--confirm-after 4 >/data/soak-nodesim.log 2>&1 &", timeout=60)
    time.sleep(15)
    baseline = None
    end = time.time() + HOURS * 3600
    last_load = last_update = 0.0
    n = 0
    while time.time() < end:
        n += 1
        try:
            baseline = sample(gw, baseline)
            now = time.time()
            if now - last_load >= LOAD_EVERY_MIN * 60:
                gw.run("nohup sh -c 'stress-ng --cpu 1 --vm 1 --vm-bytes 64M -t 120s' "
                       ">/dev/null 2>&1 &", timeout=60)
                log("LOAD stress-ng 120s started")
                last_load = now
            if now - last_update >= UPDATE_EVERY_MIN * 60:
                log("UPDATE cycle: " + update_cycle(gw))
                last_update = now
        except Exception as e:
            log(f"SAMPLE-ERROR {type(e).__name__}: {e}")
            try:
                gw.child.sendline("")
                gw.child.expect_exact("GWTEST# ", timeout=120)
            except Exception:
                log("console lost; re-login (guest may have reset)")
                try:
                    gw.wait_login(settle=False)
                    log("RE-LOGIN ok")
                except Exception:
                    log("RE-LOGIN failed; ending soak\n" + traceback.format_exc())
                    break
        time.sleep(SAMPLE_MIN * 60)
    log(f"SOAK end after {n} samples")
    gw.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
