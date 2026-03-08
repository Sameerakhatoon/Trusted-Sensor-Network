#!/usr/bin/env python3
"""Start one or more product nodes in Renode on a host vcan interface.

    tools/renode/node_vcan.py --vcan vcan0 --node 1
    tools/renode/node_vcan.py --vcan vcan1 --node 1 --node 2 --boot direct

Each node is its own Renode machine; all of them share one CAN hub and one
SocketCAN bridge to the interface (one bridge per interface: a second one
echoes frames forever). The node number comes from a CONFIG record in a boot
state store written by repo 2's tools/renode/make_store.py and loaded at S2
(0x08008000), so every node reads its number through lib/bootstate exactly as
on the bench.

--boot bootloader (default): repo 2's dev bootloader (tools/ci/repo2_boot.sh)
    in front of the signed slot A image, as in T-RENODE-03; updates over UDS
    work end to end.
--boot direct: the slot A ELF only, no bootloader (faster start; updates are
    refused at the trial step since nothing verifies the new slot).

Runs in the foreground until Ctrl-C, SIGTERM or --seconds of host time.
Each node's console goes to <log-dir>/node<N>.uart (decode with
tools/logdec); Renode's own log to <log-dir>/renode.log. Prints "READY" once
Renode has started.

Resetting one node while it runs (a machine reset: flash, so the slots and
the boot state store, is kept, like a power cycle of that node):
  - a line "reset N" on this script's standard input, or
  - write N to <log-dir>/reset and send SIGUSR1.
Each reset prints "RESET N" when Renode has been told.
"""
import argparse
import os
import select
import signal
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
APP = os.path.join(ROOT, "build", "stm32f407", "app")
BL = os.path.join(ROOT, "build", "repo2-fw-dev", "firmware")
R1 = os.path.join(ROOT, "third_party", "stm32-bare-metal")
R2 = os.path.join(ROOT, "third_party", "secure-bootloader")
PY = os.path.join(os.path.expanduser("~"), "embedded", ".venv", "bin", "python")


def machine(n, boot, store, uart):
    lines = [f'mach create "node{n}"',
             f"include @{R1}/tests/renode/models/bm_types.resc",
             f"machine LoadPlatformDescription @{R1}/tests/renode/bm-node.repl"]
    if boot == "bootloader":
        lines += ["sysbus Unregister sysbus.rom1", "sysbus Unregister sysbus.adc1",
                  'machine LoadPlatformDescriptionFromString "sysmem: Python.PythonPeripheral @ sysbus '
                  f'0x1FFF7800 {{ size: 0x240; initable: true; filename: \\"{R2}/tools/renode/sysmem.py\\" }}"',
                  'machine LoadPlatformDescriptionFromString "adc1: Python.PythonPeripheral @ sysbus '
                  f'0x40012000 {{ size: 0x400; initable: true; filename: \\"{R2}/tools/renode/adc_stub.py\\" }}"']
    lines += [f"include @{R1}/tests/renode/models/bm_models.resc"]
    if boot == "bootloader":
        lines += [f"include @{R2}/tools/renode/reset_macro.resc",
                  f"sysbus LoadELF @{BL}/bootloader.elf",
                  "cpu VectorTableOffset 0x08000000",
                  f"sysbus LoadBinary @{APP}/node_slotA.tsn 0x08020000",
                  f"sysbus LoadBinary @{BL}/golden.tsn 0x080E0000"]
    else:
        lines += [f"sysbus LoadELF @{APP}/node_slotA.elf", "cpu VectorTableOffset 0x08020200"]
    lines += [f"sysbus LoadBinary @{store} 0x08008000",
              f"sysbus.usart2 CreateFileBackend @{uart} true",
              "sysbus.i2c1.bme280 Temperature 25", "sysbus.i2c1.bme280 Humidity 60",
              "sysbus.i2c1.bme280 Pressure 101.325",
              "connector Connect sysbus.can1 canHub"]
    return lines


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--vcan", default="vcan0")
    ap.add_argument("--node", type=int, action="append", choices=range(1, 9), metavar="N",
                    help="node number 1 to 8; repeat for several nodes (default 1)")
    ap.add_argument("--boot", choices=("bootloader", "direct"), default="bootloader")
    ap.add_argument("--log-dir", default=None)
    ap.add_argument("--seconds", type=float, default=0, help="stop after this much host time")
    a = ap.parse_args()
    nodes = a.node or [1]
    if len(set(nodes)) != len(nodes):
        ap.error("node numbers must differ")
    if subprocess.run(["ip", "link", "show", a.vcan], capture_output=True).returncode != 0:
        sys.exit(f"{a.vcan} does not exist")
    need = [os.path.join(APP, "node_slotA.tsn" if a.boot == "bootloader" else "node_slotA.elf")]
    if a.boot == "bootloader":
        need += [os.path.join(BL, "bootloader.elf"), os.path.join(BL, "golden.tsn")]
    missing = [p for p in need if not os.path.exists(p)]
    if missing:
        sys.exit("missing (build stm32f407, and tools/ci/repo2_boot.sh for the bootloader): "
                 + ", ".join(missing))
    d = a.log_dir or tempfile.mkdtemp(prefix="ri-nodes-")
    os.makedirs(d, exist_ok=True)
    script = ["emulation CreateCANHub \"canHub\""]
    for n in nodes:
        store = os.path.join(d, f"store{n}.bin")
        subprocess.run([PY if os.path.exists(PY) else sys.executable,
                        os.path.join(R2, "tools", "renode", "make_store.py"),
                        "--slot-a", os.path.join(APP, "node_slotA.tsn"), "--golden",
                        "--node", str(n), "--out", store], check=True, capture_output=True)
        script += machine(n, a.boot, store, os.path.join(d, f"node{n}.uart"))
    script += [f'mach set "node{nodes[0]}"',
               f'machine CreateSocketCANBridge "canBridge" "{a.vcan}"',
               "connector Connect sysbus.canBridge canHub",
               "start"]
    resc = os.path.join(d, "nodes.resc")
    with open(resc, "w") as fh:
        fh.write("\n".join(script) + "\n")
    log = open(os.path.join(d, "renode.log"), "w")
    # an open stdin keeps Renode's --console alive
    p = subprocess.Popen(["renode", "--disable-xwt", "--console", "-e", f"include @{resc}"],
                         stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, cwd=R1)
    print(f"READY nodes {','.join(map(str, nodes))} on {a.vcan} ({a.boot}); logs in {d}", flush=True)
    stop = {"now": False, "usr1": False}
    signal.signal(signal.SIGTERM, lambda *_: stop.update(now=True))
    signal.signal(signal.SIGUSR1, lambda *_: stop.update(usr1=True))
    reset_file = os.path.join(d, "reset")

    def reset(arg):
        try:
            n = int(arg)
        except ValueError:
            print(f"ERROR reset: not a node number: {arg!r}", flush=True)
            return
        if n not in nodes:
            print(f"ERROR reset: no node {n}", flush=True)
            return
        # machine Reset keeps memory contents of flash; the reset macro of
        # repo 2 points VTOR at the bootloader again
        p.stdin.write(f'mach set "node{n}"\nmachine Reset\n'.encode())
        p.stdin.flush()
        print(f"RESET {n}", flush=True)

    stdin_open = not sys.stdin.isatty()
    try:
        end = time.time() + a.seconds if a.seconds else None
        while p.poll() is None and not stop["now"] and (end is None or time.time() < end):
            if stdin_open:
                r, _, _ = select.select([sys.stdin], [], [], 0.5)
                if r:
                    line = sys.stdin.readline()
                    if line == "":
                        stdin_open = False  # EOF: keep running, stop reading
                    elif line.split()[:1] == ["reset"] and len(line.split()) == 2:
                        reset(line.split()[1])
                    elif line.strip():
                        print(f"ERROR unknown command: {line.strip()!r}", flush=True)
            else:
                time.sleep(0.5)
            if stop["usr1"]:
                stop["usr1"] = False
                try:
                    with open(reset_file) as fh:
                        reset(fh.read().strip())
                except OSError as e:
                    print(f"ERROR reset: {e}", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(20)
            except subprocess.TimeoutExpired:
                p.kill()
    return 0 if p.returncode in (0, None, -15) else p.returncode


if __name__ == "__main__":
    sys.exit(main())
