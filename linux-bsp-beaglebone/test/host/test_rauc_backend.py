# SPDX-License-Identifier: Apache-2.0
"""T-HOST-30: the RAUC custom backend against a fake U-Boot environment.

fw_printenv and fw_setenv are replaced by small scripts that keep the
environment in a text file and count writes, so the tests can check both
the mapping (spec 6.5 table) and that every change is one write of the
redundant environment.
"""
import os
import pathlib
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
BACKEND = REPO / "br2-external/board/common/rootfs-overlay/usr/lib/rauc/uboot-backend.sh"


@pytest.fixture
def env(tmp_path):
    store = tmp_path / "env.txt"
    writes = tmp_path / "writes"
    store.write_text("slot=A\nupgrade_available=0\nbootcount=0\n")
    writes.write_text("0")
    printenv = tmp_path / "fw_printenv"
    printenv.write_text(f"""#!/bin/sh
[ "$1" = -n ] || exit 2
v=$(grep "^$2=" {store} | head -n1 | cut -d= -f2-)
[ -n "$v" ] || exit 1
echo "$v"
""")
    setenv = tmp_path / "fw_setenv"
    setenv.write_text(f"""#!/bin/sh
[ "$1" = -s ] || exit 2
n=$(cat {writes}); echo $((n + 1)) > {writes}
while read -r k v; do
	grep -v "^$k=" {store} > {store}.tmp || true
	echo "$k=$v" >> {store}.tmp
	mv {store}.tmp {store}
done < "$2"
""")
    for f in (printenv, setenv):
        f.chmod(0o755)
    cmdline = tmp_path / "cmdline"
    cmdline.write_text("root=PARTUUID=4757a7e5-02 ro rootwait rauc.slot=A console=ttyS0\n")
    trial = tmp_path / "data/rauc/uboot-backend.trial"
    tmpdir = tmp_path / "tmp"
    tmpdir.mkdir()

    class Env:
        fail_setenv = False

        def run(self, *args, check=True):
            e = dict(os.environ, FW_PRINTENV=str(printenv), FW_SETENV=str(setenv),
                     PROC_CMDLINE=str(cmdline), TRIAL_FILE=str(trial), TMPDIR=str(tmpdir))
            if self.fail_setenv:
                e["FW_SETENV"] = "false"
            r = subprocess.run(["sh", str(BACKEND), *args], env=e, capture_output=True,
                               text=True, check=False)
            if check:
                assert r.returncode == 0, r.stderr
            return r

        def get(self, k):
            for line in store.read_text().splitlines():
                if line.startswith(k + "="):
                    return line.split("=", 1)[1]
            return None

        def set(self, **kv):
            lines = [l for l in store.read_text().splitlines()
                     if l.split("=")[0] not in kv]
            lines += [f"{k}={v}" for k, v in kv.items()]
            store.write_text("\n".join(lines) + "\n")

        def writes(self):
            return int(writes.read_text())

        def booted(self, slot):
            cmdline.write_text(f"root=x ro rauc.slot={slot}\n")

        def altbootcmd(self):
            """What U-Boot's altbootcmd does once bootcount passes bootlimit."""
            other = "A" if self.get("slot") == "B" else "B"
            self.set(slot=other, upgrade_available="0", bootcount="0")
            self.booted(other)

        def trial(self):
            return trial.read_text().strip() if trial.exists() else None

        def leftovers(self):
            return sorted(p.name for p in tmpdir.iterdir())

    return Env()


def test_get_primary_and_current(env):
    assert env.run("get-primary").stdout.strip() == "A"
    assert env.run("get-current").stdout.strip() == "A"
    env.set(slot="garbage")   # U-Boot boots A for anything but B
    assert env.run("get-primary").stdout.strip() == "A"


def test_set_primary_is_one_write(env):
    env.run("set-primary", "B")
    assert (env.get("slot"), env.get("upgrade_available"), env.get("bootcount")) == ("B", "1", "0")
    assert env.writes() == 1


def test_trial_slot_reports_bad_until_marked_good(env):
    env.run("set-primary", "B")
    assert env.run("get-state", "B").stdout.strip() == "bad"
    assert env.run("get-state", "A").stdout.strip() == "good"
    # before reboot, RAUC marking B good must not end the trial: A is running
    env.run("set-state", "B", "good")
    assert env.get("upgrade_available") == "1"
    # after the reboot into B, gw-health marks it good
    env.booted("B")
    env.set(bootcount="2")
    env.run("set-state", "B", "good")
    assert (env.get("upgrade_available"), env.get("bootcount")) == ("0", "0")
    assert env.run("get-state", "B").stdout.strip() == "good"


def test_set_state_bad_falls_back(env):
    env.run("set-primary", "B")
    env.run("set-state", "B", "bad")
    assert (env.get("slot"), env.get("upgrade_available"), env.get("bootcount")) == ("A", "0", "0")
    # marking the non-primary slot bad changes nothing
    w = env.writes()
    env.run("set-state", "B", "bad")
    assert env.writes() == w


def test_rolled_back_slot_reports_bad(env):
    """T-HIL-11/12 expect rauc status to report the failed slot bad after
    altbootcmd returned to the old one."""
    env.run("set-primary", "B")
    assert env.trial() == "B"
    env.altbootcmd()           # three failed trial boots of B
    assert env.run("get-primary").stdout.strip() == "A"
    assert env.run("get-state", "B").stdout.strip() == "bad"
    assert env.run("get-state", "A").stdout.strip() == "good"
    # marking the running old slot good does not clear B's record
    env.run("set-state", "A", "good")
    assert env.run("get-state", "B").stdout.strip() == "bad"
    # a new install into B starts a new trial, and a good trial clears it
    env.run("set-primary", "B")
    env.booted("B")
    env.run("set-state", "B", "good")
    assert env.trial() is None
    assert env.run("get-state", "A").stdout.strip() == "good"
    assert env.run("get-state", "B").stdout.strip() == "good"


def test_set_state_bad_slot_stays_bad(env):
    env.run("set-primary", "B")
    env.run("set-state", "B", "bad")
    assert env.run("get-state", "B").stdout.strip() == "bad"


def test_old_slot_of_a_good_update_is_good(env):
    env.run("set-primary", "B")
    env.booted("B")
    env.run("set-state", "B", "good")
    assert env.run("get-state", "A").stdout.strip() == "good"


def test_failed_setenv_removes_its_temp_file(env):
    env.fail_setenv = True
    r = env.run("set-primary", "B", check=False)
    assert r.returncode != 0
    assert env.leftovers() == []
    assert env.get("slot") == "A"
    env.fail_setenv = False
    env.run("set-primary", "B")
    assert env.leftovers() == []


def test_rejects_unknown_slots_and_states(env):
    assert env.run("set-primary", "C", check=False).returncode != 0
    assert env.run("set-state", "A", "maybe", check=False).returncode != 0
    assert env.run("frobnicate", check=False).returncode != 0
    assert env.get("slot") == "A"


def test_get_current_without_rauc_slot_fails(env, tmp_path):
    (tmp_path / "cmdline").write_text("root=/dev/mmcblk0p2 ro\n")
    assert env.run("get-current", check=False).returncode != 0
