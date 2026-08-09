# SPDX-License-Identifier: Apache-2.0
"""M15 Me: OTA delivery over hawkBit DDI into RAUC A/B, in QEMU (T-QEMU-OTA).

This is the gateway side of the OTA chain:

    hawkBit DDI (tools/ota/hawkbit-mock.py, on the host, over mTLS)
      -> rauc-hawkbit-updater (in the gateway image, polling /data config)
      -> RAUC A/B install, reboot into the new slot, gw-health confirm

The node leg (gateway -> STM32 node over CAN/UDS) is a separate hop, already
proven by the whole-system run (test/system) and the vcan tests; it is not
repeated here.

Two scenarios, each on its own boot (the emulated SD card is slow):

- install_and_confirm: the mock offers the image's own signed bundle. The
  gateway polls, pulls it over mTLS, RAUC installs it to the inactive slot,
  the gateway reboots into that slot and gw-health confirms it. The mock sees
  the updater's closed+success feedback.
- untrusted_bundle_rejected: the mock offers a bundle signed by a key the
  gateway keyring does not trust. RAUC refuses to install it, the active slot
  does not change, and the updater reports failure. This is the transport not
  being trusted to vouch for the bundle: only the RAUC keyring is.

The bundle offered in scenario 1 is the image's own gateway.raucb, the same
version as the running system. check-version.sh refuses only a strictly lower
version, so a same-version reinstall is the simplest honest A/B demonstration.

Needs a QEMU gateway image built with BR2_PACKAGE_RAUC_HAWKBIT_UPDATER=y and
the network PKI in ~/.gw-keys/pki (tools/pki). Skips cleanly otherwise.

    GW_QEMU_IMAGES=~/bsp-build/out/qemu_arm_gateway/images \
        pytest -m qemu test/qemu/test_ota_hawkbit.py
"""
import os
import pathlib
import socket
import subprocess
import time

import pytest

import gwqemu
from gwqemu import Gateway, copy_sd

pytestmark = [pytest.mark.qemu, pytest.mark.slow]

REPO = pathlib.Path(__file__).resolve().parents[2]
IMAGES = pathlib.Path(os.environ.get(
    "GW_QEMU_IMAGES", os.path.expanduser("~/bsp-build/out/qemu_arm_gateway/images")))
PKI = pathlib.Path(os.environ.get("GW_PKI_DIR", os.path.expanduser("~/.gw-keys/pki")))
CAPTURE_DIR = pathlib.Path(os.environ.get(
    "GW_OTA_CAPTURE_DIR", str(REPO / "docs/results/ota-captures")))
MOCK = REPO / "tools/ota/hawkbit-mock.py"
MK_CERTS = REPO / "tools/ota/mk-ota-certs.sh"
HOST_IP = "10.0.2.2"          # the host, as QEMU user networking presents it
PORT = int(os.environ.get("GW_OTA_PORT", "8443"))
CONTROLLER = "gw-0a7b1c2d"    # the gateway's hawkBit target id (also its mTLS CN)
PY = os.path.expanduser("~/embedded/.venv/bin/python")


def _skip_unless_ready():
    if not (IMAGES / "sdcard.img").exists():
        pytest.skip("no QEMU image built (GW_QEMU_IMAGES)")
    host = _host_rauc()
    if host is None:
        pytest.skip("no host rauc in the build output (host/bin/rauc)")
    if not (PKI / "mqtt-ca/mqtt-ca.crt").exists():
        pytest.skip("no MQTT CA in ~/.gw-keys/pki (tools/pki)")
    # the image must carry the updater binary; read it from the rootfs image
    r = subprocess.run(["grep", "-aqo", "rauc-hawkbit-updater", str(IMAGES / "rootfs.ext4")])
    if r.returncode != 0:
        pytest.skip("image has no rauc-hawkbit-updater (rebuild with the M15 defconfig)")


def _host_rauc():
    cand = IMAGES.parent / "host/bin/rauc"
    return cand if cand.exists() else None


def _mk_certs(work):
    out = work / "ota-certs"
    subprocess.run(["sh", str(MK_CERTS), str(PKI), str(out), CONTROLLER], check=True)
    return out


def _config(certs, download="/data/rauc-hawkbit-updater/bundle.raucb"):
    # Mutual TLS both ways: the gateway presents its client certificate (the
    # mock requires one that chains to the MQTT CA) and verifies the server
    # against the system trust store, which _provision_sd fills with the same
    # CA in the SD copy (rauc-hawkbit-updater 1.4 has no per-config CA key;
    # libcurl reads /etc/ssl/certs/ca-certificates.crt). RAUC still verifies
    # the bundle against its own keyring.
    return (
        "[client]\n"
        f"hawkbit_server = {HOST_IP}:{PORT}\n"
        "ssl = true\n"
        "ssl_verify = true\n"
        "tenant_id = DEFAULT\n"
        f"target_name = {CONTROLLER}\n"
        # rauc-hawkbit-updater names the client mTLS pair ssl_cert/ssl_key
        "ssl_cert = /data/rauc-hawkbit-updater/client.crt\n"
        "ssl_key = /data/rauc-hawkbit-updater/client.key\n"
        f"bundle_download_location = {download}\n"
        "retry_wait = 10\n"
        "connect_timeout = 20\n"
        "timeout = 60\n"
        "log_level = debug\n"
        "\n[device]\n"
        "product = trusted-sensor-network-gateway\n"
    )


def _provision_sd(sd, certs, config_text):
    """Write the OTA config and client certificate into /data (partition 4)
    before boot, so the condition-gated service starts and polls on its own,
    and the test CA into the trust store of both root slots of this SD copy
    (the image ships an empty /etc/ssl/certs; the board gets its CA the same
    way at provisioning). The image itself is not changed."""
    work = sd.parent
    (work / "config.conf").write_text(config_text)
    cmds = ["mkdir rauc-hawkbit-updater",
            f"write {work}/config.conf rauc-hawkbit-updater/config.conf",
            f"write {certs}/client.crt rauc-hawkbit-updater/client.crt",
            f"write {certs}/client.key rauc-hawkbit-updater/client.key",
            f"write {certs}/ca.pem rauc-hawkbit-updater/ca.pem"]
    gwqemu.debugfs(sd, 4, cmds)
    trust = "/etc/ssl/certs/ca-certificates.crt"
    for part in (2, 3):
        gwqemu.debugfs(sd, part, [f"rm {trust}", f"write {certs}/ca.pem {trust}"])
    assert gwqemu.read_file(sd, 2, trust) == (certs / "ca.pem").read_bytes()
    assert gwqemu.read_file(sd, 4, "rauc-hawkbit-updater/config.conf").decode() == config_text


def _untrusted_bundle(work, rootfs):
    """A validly formatted RAUC bundle signed by a throwaway CA the gateway
    keyring does not trust."""
    host_rauc = _host_rauc()
    key = work / "rogue.key"
    crt = work / "rogue.crt"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:3072", "-keyout", str(key),
                    "-out", str(crt), "-days", "7", "-nodes", "-subj", "/CN=rogue-ota/O=not trusted",
                    "-addext", "keyUsage=critical,digitalSignature",
                    "-addext", "extendedKeyUsage=codeSigning,emailProtection"], check=True,
                   capture_output=True)
    bwork = work / "rogue-bundle"
    bwork.mkdir()
    (bwork / "rootfs.ext4").write_bytes(rootfs.read_bytes())
    compatible = (IMAGES / "gateway-compatible").read_text().strip()
    (bwork / "manifest.raucm").write_text(
        f"[update]\ncompatible={compatible}\nversion=9.9.9\n\n"
        "[bundle]\nformat=verity\n\n[image.rootfs]\nfilename=rootfs.ext4\n")
    out = work / "untrusted.raucb"
    subprocess.run([str(host_rauc), "bundle", f"--cert={crt}", f"--key={key}",
                    f"--keyring={crt}", str(bwork), str(out)], check=True, capture_output=True)
    return out


def _serve(bundle, certs, logpath, action_id=1):
    ready = certs / "mock.ready"                 # not in the capture directory
    ready.unlink(missing_ok=True)
    log = open(logpath, "w")
    p = subprocess.Popen(
        [PY, "-I", str(MOCK), "--bundle", str(bundle), "--controller", CONTROLLER,
         "--action-id", str(action_id), "--port", str(PORT),
         "--server-cert", str(certs / "server.crt"), "--server-key", str(certs / "server.key"),
         "--ca-cert", str(certs / "ca.pem"), "--ready-file", str(ready)],
        stdout=log, stderr=subprocess.STDOUT)
    for _ in range(100):
        if ready.exists():
            return p
        if p.poll() is not None:
            raise AssertionError(f"hawkbit mock exited early; see {logpath}")
        time.sleep(0.1)
    raise AssertionError("hawkbit mock did not become ready")


def _feedback_results(logpath, result=None):
    want = f"closed result={result}" if result else "closed result="
    return [l for l in logpath.read_text().splitlines() if want in l]


def _requests(logpath):
    """The mock's request lines: every one must carry the gateway's client
    certificate CN (mutual TLS seen from the server side)."""
    return [l for l in logpath.read_text().splitlines() if " GET " in l or " POST " in l]


def _booted_slot(gw):
    out = gw.ok("sed -n 's/.*rauc\\.slot=\\([AB]\\).*/\\1/p' /proc/cmdline")
    return out.strip().splitlines()[-1]


def test_ota_install_and_confirm(tmp_path, logdir):
    _skip_unless_ready()
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    certs = _mk_certs(tmp_path)
    mocklog = CAPTURE_DIR / "hawkbit-mock-install.log"
    mock = _serve(IMAGES / "gateway.raucb", certs, mocklog, action_id=1)
    sd = copy_sd(IMAGES, tmp_path / "sdcard.img")
    _provision_sd(sd, certs, _config(certs))
    console = logdir / "ota-install.console.log"
    console.write_text("")                       # this run only
    gw = Gateway(IMAGES, sd, log=console)
    gw.start()
    try:
        gw.wait_login()
        before = _booted_slot(gw)
        assert gw.ok("fw_printenv -n upgrade_available").splitlines()[-1] == "0"
        # the service is condition-gated on the /data config and enabled
        gw.ok("systemctl is-enabled rauc-hawkbit-updater")
        # wait until the mock has recorded the updater's closed feedback
        deadline = time.time() + 1500
        while time.time() < deadline and not _feedback_results(mocklog):
            time.sleep(15)
        jr = gw.run("journalctl -b -o short-monotonic -u rauc-hawkbit-updater -u rauc "
                    "--no-pager", timeout=120)[0]
        (CAPTURE_DIR / "install-journal.txt").write_text(jr + "\n")
        assert _feedback_results(mocklog, "success"), \
            f"mock saw no closed+success feedback: {_feedback_results(mocklog)}"
        reqs = _requests(mocklog)
        assert reqs and all(f"client={CONTROLLER}" in l for l in reqs), reqs[:5]
        assert any("served bundle" in l for l in mocklog.read_text().splitlines())
        # RAUC wrote the other slot and armed a trial boot of it
        env = gw.ok("fw_printenv slot upgrade_available")
        other = "B" if before == "A" else "A"
        assert f"slot={other}" in env and "upgrade_available=1" in env, env
        # reboot into the freshly installed slot; gw-health must confirm it
        gw.child.sendline("systemctl reboot")
        gw.wait_login()
        after = _booted_slot(gw)
        end = time.time() + 300
        while time.time() < end and "upgrade_available=0" not in gw.ok("fw_printenv upgrade_available"):
            time.sleep(10)
        health = gw.run("systemctl is-active gatewayd gw-health")[0]
        env2 = gw.ok("fw_printenv slot upgrade_available")
        (CAPTURE_DIR / "post-reboot-status.txt").write_text(
            f"booted before: {before}\nbooted after: {after}\n\n"
            + gw.ok("rauc status --detailed") + "\n\nsystemctl is-active gatewayd gw-health:\n"
            + health + "\n\nfw_printenv:\n" + env2 + "\n\n"
            + gw.run("journalctl -b -o cat -u gw-health --no-pager")[0] + "\n")
        assert after == other, (before, after)
        assert health.split() == ["active", "active"], health
        assert "upgrade_available=0" in env2, env2       # gw-health marked it good
    finally:
        mock.terminate()
        gw.stop()


def test_ota_untrusted_bundle_rejected(tmp_path, logdir):
    _skip_unless_ready()
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    certs = _mk_certs(tmp_path)
    untrusted = _untrusted_bundle(tmp_path, IMAGES / "rootfs.ext4")
    mocklog = CAPTURE_DIR / "hawkbit-mock-untrusted.log"
    mock = _serve(untrusted, certs, mocklog, action_id=2)
    sd = copy_sd(IMAGES, tmp_path / "sdcard.img")
    _provision_sd(sd, certs, _config(certs))
    console = logdir / "ota-untrusted.console.log"
    console.write_text("")                       # this run only
    gw = Gateway(IMAGES, sd, log=console)
    gw.start()
    try:
        gw.wait_login()
        before = _booted_slot(gw)
        env_before = gw.ok("fw_printenv slot upgrade_available")
        gw.ok("systemctl is-enabled rauc-hawkbit-updater")
        deadline = time.time() + 1500
        while time.time() < deadline and not _feedback_results(mocklog):
            time.sleep(15)
        jr = gw.run("journalctl -b -o short-monotonic -u rauc-hawkbit-updater -u rauc "
                    "--no-pager", timeout=120)[0]
        (CAPTURE_DIR / "untrusted-journal.txt").write_text(jr + "\n")
        after = _booted_slot(gw)
        env_after = gw.ok("fw_printenv slot upgrade_available")
        # the transport delivered it (mutual TLS, bundle served) ...
        reqs = _requests(mocklog)
        assert reqs and all(f"client={CONTROLLER}" in l for l in reqs), reqs[:5]
        assert any("served bundle" in l for l in mocklog.read_text().splitlines())
        # ... and RAUC refused it: failure feedback, nothing armed
        assert _feedback_results(mocklog, "failure"), \
            f"mock saw no closed+failure feedback: {_feedback_results(mocklog)}"
        low = jr.lower()
        assert "signature" in low or "verif" in low or "keyring" in low or "certificate" in low, \
            jr[-2000:]
        assert before == after and env_before == env_after, (before, after, env_before, env_after)
        assert "upgrade_available=0" in env_after, env_after
    finally:
        mock.terminate()
        gw.stop()
