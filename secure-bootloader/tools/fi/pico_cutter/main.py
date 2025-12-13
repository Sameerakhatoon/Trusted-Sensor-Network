# SPDX-License-Identifier: Apache-2.0
# FI-04 power-cut harness, MicroPython on a Raspberry Pi Pico (spec s6.19.2 level 4).
#
# Wiring:
#   GP2  <- TP_FLASHOP (PE7) through a 1 k resistor (3.3 V logic on both sides)
#   GP3  -> gate of a logic-level N-MOSFET (or a load switch) in the board's 5 V supply;
#           high = board powered. Also to the analyser's AUX channel for LA-04.
#   GND  -- board GND
#
# Commands, one per line over USB serial, each answered with "OK ..." or "ERR ...":
#   PWR 0|1                         switch the board off or on
#   ARM <n> <delay_us> <off_ms>     cut on the n-th rising edge of TP_FLASHOP, delay_us after
#                                   it, for off_ms, then power on again; "OK CUT" when done
#   RAND <min_us> <max_us> <off_ms> cut once at a uniformly random time after the next rising
#                                   edge (FI-04 campaign); reports the chosen delay
#   COUNT <ms>                      count TP_FLASHOP rising edges for ms (calibration)
import sys
import time

import machine
import urandom

tp = machine.Pin(2, machine.Pin.IN, machine.Pin.PULL_DOWN)
gate = machine.Pin(3, machine.Pin.OUT, value=1)


def wait_rising(timeout_ms):
    end = time.ticks_add(time.ticks_ms(), timeout_ms)
    while tp.value():
        if time.ticks_diff(end, time.ticks_ms()) <= 0:
            return False
    while not tp.value():
        if time.ticks_diff(end, time.ticks_ms()) <= 0:
            return False
    return True


def cut(delay_us, off_ms):
    if delay_us:
        time.sleep_us(delay_us)
    gate.value(0)
    time.sleep_ms(off_ms)
    gate.value(1)


def main():
    while True:
        line = sys.stdin.readline().strip()
        if not line:
            continue
        parts = line.split()
        cmd, args = parts[0].upper(), [int(x) for x in parts[1:]]
        try:
            if cmd == "PWR":
                gate.value(1 if args[0] else 0)
                print("OK PWR", args[0])
            elif cmd == "ARM":
                n, delay_us, off_ms = args
                for _ in range(n):
                    if not wait_rising(30000):
                        raise RuntimeError("no TP_FLASHOP edge")
                cut(delay_us, off_ms)
                print("OK CUT", n, delay_us)
            elif cmd == "RAND":
                lo, hi, off_ms = args
                d = lo + urandom.getrandbits(24) % max(1, hi - lo)
                if not wait_rising(30000):
                    raise RuntimeError("no TP_FLASHOP edge")
                cut(d, off_ms)
                print("OK CUT", d)
            elif cmd == "COUNT":
                end = time.ticks_add(time.ticks_ms(), args[0])
                n = 0
                last = tp.value()
                while time.ticks_diff(end, time.ticks_ms()) > 0:
                    v = tp.value()
                    if v and not last:
                        n += 1
                    last = v
                print("OK COUNT", n)
            else:
                print("ERR unknown", cmd)
        except Exception as e:  # report and keep serving
            gate.value(1)
            print("ERR", e)


main()
