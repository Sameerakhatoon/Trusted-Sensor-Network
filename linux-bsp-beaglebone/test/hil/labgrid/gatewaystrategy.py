# SPDX-License-Identifier: Apache-2.0
"""labgrid strategy for the gateway, used for both places (K9, M14):

- QEMU (qemu.yaml): the console is an ExternalConsoleDriver running
  run-qemu.sh, so "power on" is starting QEMU and "power cut" is killing it.
  No power driver is bound.
- The bench (bench.yaml): a USB relay is the PowerProtocol, the BBB's UART0
  is the console, and the SD mux switches the card between host and board.

States: off and shell. power_cut() is the fault injection used by the T-FI
tests; it never shuts anything down cleanly. The bench-only methods (SD
mux, relays, logic analyzer, boot_image) are in gatewaybench.py.
"""
import enum
import os
import sys
import time

import attr
from labgrid.factory import target_factory
from labgrid.step import step
from labgrid.strategy import Strategy, StrategyError
from pexpect import TIMEOUT

# labgrid loads this file by path from the environment's imports list
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gatewaybench import GatewayBenchMixin  # noqa: E402


class Status(enum.Enum):
    unknown = 0
    off = 1
    shell = 2


@target_factory.reg_driver
@attr.s(eq=False)
class GatewayStrategy(GatewayBenchMixin, Strategy):
    bindings = {
        "power": {"PowerProtocol", None},
        "console": "ConsoleProtocol",
        "shell": "ShellDriver",
    }

    status = attr.ib(default=Status.unknown)
    boot_timeout = attr.ib(default=900, validator=attr.validators.instance_of(int))

    def _power_off(self):
        if self.power:
            self.target.activate(self.power)
            self.power.off()
        self.target.deactivate(self.console)   # for QEMU this kills the process

    def _power_on(self):
        self.target.activate(self.console)    # for QEMU this starts it
        if self.power:
            self.power.on()

    @step(args=["status"])
    def transition(self, status, *, step):  # pylint: disable=redefined-outer-name
        if not isinstance(status, Status):
            status = Status[status]
        if status == self.status:
            step.skip("nothing to do")
            return
        if status == Status.off:
            self.target.deactivate(self.shell)
            self._power_off()
        elif status == Status.shell:
            self.transition(Status.off)
            self._power_on()
            self.shell.login_timeout = self.boot_timeout
            # On the emulator the getty comes up minutes before the boot has
            # finished, and systemd's status lines on the same console can
            # land between ShellDriver's echo marker and the prompt, so one
            # prompt check times out. Try again: the shell is logged in by
            # then and the next check sees a clean prompt.
            self._retry(lambda: self.target.activate(self.shell))
            self._retry(lambda: self.shell.run("systemctl is-system-running --wait",
                                               timeout=self.boot_timeout))
        else:
            raise StrategyError(f"no transition to {status}")
        self.status = status

    @staticmethod
    def _retry(fn, attempts=3):
        for i in range(attempts):
            try:
                return fn()
            except TIMEOUT:
                if i == attempts - 1:
                    raise
        return None

    def power_cut(self, after_s=0.0):
        """The emulated or relay power cut: no shutdown, no sync."""
        if after_s:
            time.sleep(after_s)
        self.target.deactivate(self.shell)
        self._power_off()
        self.status = Status.off

    def reboot(self):
        self.shell.run("systemctl reboot")
        self.target.deactivate(self.shell)
        self.status = Status.unknown
        self.target.activate(self.shell)
        self.status = Status.shell
