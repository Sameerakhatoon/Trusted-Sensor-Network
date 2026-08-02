# SPDX-License-Identifier: Apache-2.0
"""Static checks of the systemd units and drop-ins the images ship.

systemd ignores a key in the wrong section with only a log warning, so a
misplaced key fails silently on the target. gw-health.service had
FailureAction=reboot under [Service]: an unhealthy trial boot never
rebooted into U-Boot's fallback (OTA-AB-05).
"""
import pathlib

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


def test_gw_health_reboots_on_failure():
    unit = REPO / "gatewayd/systemd/gw-health.service"
    assert ("Unit", "FailureAction") in {(s, k) for s, k, _ in sections(unit)}
    assert "FailureAction=reboot" in unit.read_text()
