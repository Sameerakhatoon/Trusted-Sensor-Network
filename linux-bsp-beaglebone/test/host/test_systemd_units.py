# SPDX-License-Identifier: Apache-2.0
"""Static checks of the systemd units, drop-ins and scripts the images ship.

systemd ignores most keys in the wrong section with only a log warning, so
a misplaced key fails silently on the target. (gw-health.service had
FailureAction= under [Service]; systemd 258 still reads that spelling for
compatibility, so it worked, but it now sits in [Unit] where it is
documented.)

Every tracked file with a shebang must be executable in git: the rootfs
overlay keeps the mode, and gw-health stored as 100644 failed
with 203/EXEC on every boot, and its FailureAction=reboot rebooted the
gateway right after login.
"""
import pathlib
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
SUFFIXES = (".service", ".socket", ".timer", ".mount", ".target", ".path")

# keys systemd accepts only in [Unit] (systemd.unit(5))
UNIT_ONLY = {
    "Description", "Documentation", "Wants", "Requires", "Requisite", "BindsTo",
    "PartOf", "Upholds", "Conflicts", "Before", "After", "OnFailure", "OnSuccess",
    "PropagatesReloadTo", "ReloadPropagatedFrom", "JoinsNamespaceOf",
    "RequiresMountsFor", "DefaultDependencies", "StopWhenUnneeded",
    "RefuseManualStart", "RefuseManualStop", "AllowIsolate", "JobTimeoutSec",
    "JobRunningTimeoutSec", "JobTimeoutAction", "StartLimitIntervalSec",
    "StartLimitBurst", "StartLimitAction", "FailureAction", "SuccessAction",
    "FailureActionExitStatus", "SuccessActionExitStatus", "RebootArgument",
}
# keys systemd accepts only in [Service] (systemd.service(5)); a few common ones
SERVICE_ONLY = {
    "Type", "ExecStart", "ExecStartPre", "ExecStartPost", "ExecStop", "ExecReload",
    "Restart", "RestartSec", "TimeoutStartSec", "TimeoutStopSec", "TimeoutSec",
    "RemainAfterExit", "WatchdogSec", "PIDFile", "NotifyAccess",
}


def unit_files():
    out = []
    for p in REPO.rglob("*"):
        if p.is_symlink() or not p.is_file() or ".git" in p.parts:
            continue
        rel = p.relative_to(REPO)
        if rel.parts[0] in ("test", "build", "docs"):
            continue
        dropin = p.suffix == ".conf" and any(p.parent.name.endswith(s + ".d") for s in SUFFIXES)
        if p.suffix in SUFFIXES or dropin:
            out.append(p)
    return sorted(out)


def sections(path):
    """[(section, key, line number)] of a unit file, continuation lines joined."""
    out, sec = [], None
    for n, line in enumerate(path.read_text().splitlines(), 1):
        s = line.strip()
        if not s or s[0] in "#;":
            continue
        if s.startswith("[") and s.endswith("]"):
            sec = s[1:-1]
            continue
        if "=" in s:
            out.append((sec, s.split("=", 1)[0].strip(), n))
    return out


def test_units_found():
    names = {p.name for p in unit_files()}
    assert {"gw-health.service", "gatewayd.service", "gw-can@.service"} <= names, names


@pytest.mark.parametrize("path", unit_files(), ids=lambda p: str(p.relative_to(REPO)))
def test_keys_in_their_section(path):
    bad = []
    for sec, key, n in sections(path):
        if key in UNIT_ONLY and sec != "Unit":
            bad.append(f"line {n}: {key} under [{sec}], belongs in [Unit]")
        if key in SERVICE_ONLY and sec != "Service":
            bad.append(f"line {n}: {key} under [{sec}], belongs in [Service]")
    assert not bad, bad


def test_scripts_executable_in_git():
    out = subprocess.run(["git", "ls-files", "-s"], cwd=REPO, capture_output=True,
                         text=True, check=True).stdout
    bad = []
    for line in out.splitlines():
        meta, path = line.split("\t", 1)
        p = REPO / path
        if meta.split()[0] == "100644" and p.is_file() and p.read_bytes()[:2] == b"#!":
            bad.append(path)
    assert not bad, f"shebang but mode 100644 (git update-index --chmod=+x): {bad}"


def test_dhcp_interface_keeps_its_kernel_name():
    """Buildroot writes eth0.network ([Match] Name=eth0) from BR2_SYSTEM_DHCP;
    udev's 99-default.link would rename the NIC (enp0s2 for QEMU's virtio,
    end0 for the cpsw), so nothing matched and the gateway had no address.
    The overlay masks 99-default.link so the kernel name stays."""
    cfg = (REPO / "br2-external/configs/fragments/common.cfg").read_text()
    assert 'BR2_SYSTEM_DHCP="eth0"' in cfg
    link = REPO / "br2-external/board/common/rootfs-overlay/etc/systemd/network/99-default.link"
    assert link.is_symlink() and str(link.readlink()) == "/dev/null"


def test_gw_health_reboots_on_failure():
    unit = REPO / "gatewayd/systemd/gw-health.service"
    assert ("Unit", "FailureAction") in {(s, k) for s, k, _ in sections(unit)}
    assert "FailureAction=reboot" in unit.read_text()
