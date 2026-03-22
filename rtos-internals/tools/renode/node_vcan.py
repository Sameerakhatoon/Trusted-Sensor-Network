#!/usr/bin/env python3
"""Start one or more product nodes in Renode on a host vcan interface.

    tools/renode/node_vcan.py --vcan vcan0 --node 1
    tools/renode/node_vcan.py --vcan vcan1 --node 1 --node 2 --boot direct

Each node runs in its own Renode process, with its own CAN hub and one
SocketCAN bridge to the interface; frames between nodes cross the host
interface exactly as the gateway's do. One process per node keeps each node
running at its own speed (several machines on one hub in one process advance
in lockstep and ran about 30 times slower than real time) and keeps a crash
of one Renode from taking the others down. Each process has its .NET heap
capped (--mem-mb, default 1536) so that one runaway emulation cannot exhaust
the host.

The node number comes from a CONFIG record in a boot state store written by
repo 2's tools/renode/make_store.py and loaded at S2 (0x08008000), so every
node reads its number through lib/bootstate exactly as on the bench.

--boot bootloader (default): repo 2's dev bootloader (tools/ci/repo2_boot.sh)
    in front of the signed slot A image, as in T-RENODE-03; updates over UDS
    work end to end.
--boot direct: the slot A ELF only, no bootloader (faster start; updates are
    refused at the trial step since nothing verifies the new slot).

Runs in the foreground until Ctrl-C, SIGTERM or --seconds of host time.
Prints "READY" once every node's Renode has started. Each node's console goes
to <log-dir>/node<N>.uart (decode with tools/logdec), its Renode log to
<log-dir>/renode<N>.log. If a node's Renode exits on its own, the launcher
prints "EXITED N <code>", stops the others and exits non-zero.

Resetting one node while it runs (a machine reset: flash, so the slots and
the boot state store, is kept, like a power cycle of that node):
  - a line "reset N" on this script's standard input, or
  - write N to <log-dir>/reset and send SIGUSR1.
Each reset prints "RESET N" when Renode has been told.

A line "can-edge N" makes the falling edge on EXTI 0 that a CAN frame's start
gives through the transceiver on the board, for waking node N from Stop
(quiet mode): in Renode 1.17 a frame does not reach EXTI 0 through PD0. It
prints "CAN-EDGE N". PD0 itself is held recessive (high), as on the board.
A line "motion N" likewise makes the rising edge the accelerometer's motion
interrupt (INT2, PE1) gives on EXTI 1, which the Renode model does not
produce; it prints "MOTION N".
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


def node_script(n, boot, store, uart, vcan):
    lines = [# The node shares a bus with programs on host time (the gateway in
             # QEMU): an idle node must not skip ahead in virtual time, or its
             # UDS session timer (S3, 5 s) expires between two requests a
             # second apart on the host. Found in M13e: the programming
             # session dropped twice in one download.
             "emulation SetGlobalAdvanceImmediately false",
             f'mach create "node{n}"',
             f"include @{R1}/tests/renode/models/bm_types.resc",
             f"machine LoadPlatformDescription @{R1}/tests/renode/bm-node.repl"]
    if boot == "bootloader":
        lines += ["sysbus Unregister sysbus.rom1", "sysbus Unregister sysbus.adc1",
                  'machine LoadPlatformDescriptionFromString "sysmem: Python.PythonPeripheral @ sysbus '
                  f'0x1FFF7800 {{ size: 0x240; initable: true; filename: \\"{R2}/tools/renode/sysmem.py\\" }}"',
                  'machine LoadPlatformDescriptionFromString "adc1: Python.PythonPeripheral @ sysbus '
                  f'0x40012000 {{ size: 0x400; initable: true; filename: \\"{R2}/tools/renode/adc_stub.py\\" }}"']
    lines += [f"include @{R1}/tests/renode/models/bm_models.resc",
              # Renode 1.17 erases only part of sectors 4 and 5 (slot A starts
              # in sector 5): repo 2's hook erases the rest
              'sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x10 "import sys; '
              f"sys.path.insert(0, '{R2}/tools/renode'); import flash_erase_fix; "
              'value = flash_erase_fix.cr_write(value)"']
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
              # CAN1 RX (PD0) recessive, as the transceiver holds it on the
              # board: repo 1's Stop reports a dominant RX as a CAN wake at once
              "sysbus.gpioPortD OnGPIO 0 true",
              "sysbus.i2c1.bme280 Temperature 25", "sysbus.i2c1.bme280 Humidity 60",
              "sysbus.i2c1.bme280 Pressure 101.325",
              'emulation CreateCANHub "canHub"',
              "connector Connect sysbus.can1 canHub",
              f'machine CreateSocketCANBridge "canBridge" "{vcan}"',
              "connector Connect sysbus.canBridge canHub",
              "start"]
    return lines


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--vcan", default="vcan0")
    ap.add_argument("--node", type=int, action="append", choices=range(1, 9), metavar="N",
                    help="node number 1 to 8; repeat for several nodes (default 1)")
    ap.add_argument("--boot", choices=("bootloader", "direct"), default="bootloader")
    ap.add_argument("--log-dir", default=None)
    ap.add_argument("--seconds", type=float, default=0, help="stop after this much host time")
    ap.add_argument("--mem-mb", type=int, default=1536, help=".NET heap cap per Renode process")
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
    env = dict(os.environ, DOTNET_GCHeapHardLimit=hex(a.mem_mb * 1024 * 1024))
    procs = {}
    for n in nodes:
        store = os.path.join(d, f"store{n}.bin")
        subprocess.run([PY if os.path.exists(PY) else sys.executable,
                        os.path.join(R2, "tools", "renode", "make_store.py"),
                        "--slot-a", os.path.join(APP, "node_slotA.tsn"), "--golden",
                        "--node", str(n), "--out", store], check=True, capture_output=True)
        resc = os.path.join(d, f"node{n}.resc")
        with open(resc, "w") as fh:
            fh.write("\n".join(node_script(n, a.boot, store, os.path.join(d, f"node{n}.uart"),
                                           a.vcan)) + "\n")
        log = open(os.path.join(d, f"renode{n}.log"), "w")
        # an open stdin keeps Renode's --console alive, and carries the reset
        procs[n] = subprocess.Popen(["renode", "--disable-xwt", "--console", "-e", f"include @{resc}"],
                                    stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT,
                                    cwd=R1, env=env)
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
        if n not in procs:
            print(f"ERROR reset: no node {n}", flush=True)
            return
        # machine Reset keeps memory contents of flash; the reset macro of
        # repo 2 points VTOR at the bootloader again
        procs[n].stdin.write(b"machine Reset\n")
        procs[n].stdin.flush()
        print(f"RESET {n}", flush=True)

    def can_edge(arg):
        """Renode only: a CAN frame does not reach EXTI 0 through PD0 in
        Renode 1.17 (repo 1's difference 31), so the falling edge the
        transceiver's RX line gives on the board is made on the EXTI line."""
        try:
            n = int(arg)
        except ValueError:
            print(f"ERROR can-edge: not a node number: {arg!r}", flush=True)
            return
        if n not in procs:
            print(f"ERROR can-edge: no node {n}", flush=True)
            return
        procs[n].stdin.write(b"sysbus.exti OnGPIO 0 true\nsysbus.exti OnGPIO 0 false\n")
        procs[n].stdin.flush()
        print(f"CAN-EDGE {n}", flush=True)

    def motion(arg):
        """Renode only: the LIS3DSH model does not run the motion state
        machine and its INT2 is not wired, so the rising edge INT2 (PE1)
        gives on EXTI 1 when the board moves is made on the EXTI line."""
        try:
            n = int(arg)
        except ValueError:
            print(f"ERROR motion: not a node number: {arg!r}", flush=True)
            return
        if n not in procs:
            print(f"ERROR motion: no node {n}", flush=True)
            return
        procs[n].stdin.write(b"sysbus.exti OnGPIO 1 false\nsysbus.exti OnGPIO 1 true\n"
                             b"sysbus.exti OnGPIO 1 false\n")
        procs[n].stdin.flush()
        print(f"MOTION {n}", flush=True)

    def exited():
        return [(n, p.returncode) for n, p in procs.items() if p.poll() is not None]

    stdin_open = not sys.stdin.isatty()
    failed = []
    try:
        end = time.time() + a.seconds if a.seconds else None
        while not stop["now"] and (end is None or time.time() < end):
            failed = exited()
            if failed:
                for n, rc in failed:
                    print(f"EXITED {n} {rc}", flush=True)
                break
            if stdin_open:
                r, _, _ = select.select([sys.stdin], [], [], 0.5)
                if r:
                    line = sys.stdin.readline()
                    if line == "":
                        stdin_open = False  # EOF: keep running, stop reading
                    elif line.split()[:1] == ["reset"] and len(line.split()) == 2:
                        reset(line.split()[1])
                    elif line.split()[:1] == ["can-edge"] and len(line.split()) == 2:
                        can_edge(line.split()[1])
                    elif line.split()[:1] == ["motion"] and len(line.split()) == 2:
                        motion(line.split()[1])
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
        for p in procs.values():
            if p.poll() is None:
                p.terminate()
        for p in procs.values():
            try:
                p.wait(20)
            except subprocess.TimeoutExpired:
                p.kill()
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
