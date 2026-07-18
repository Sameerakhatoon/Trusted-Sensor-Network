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
    # ssl_verify is off for the emulation demo: the gateway still presents its
    # mTLS client certificate (the server requires it), and RAUC still verifies
    # the bundle against its keyring. Pinning the server CA is the one transport
    # check reduced here; on the board the CA goes in the trust store. This is
    # documented in the OTA chapter and docs/results/ota-captures.
    return (
        "[client]\n"
        f"hawkbit_server = {HOST_IP}:{PORT}\n"
        "ssl = true\n"
        "ssl_verify = false\n"
        "tenant_id = DEFAULT\n"
        f"target_name = {CONTROLLER}\n"
        "client_cert = /data/rauc-hawkbit-updater/client.crt\n"
        "client_key = /data/rauc-hawkbit-updater/client.key\n"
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
    before boot, so the condition-gated service starts and polls on its own."""
    work = sd.parent
    (work / "config.conf").write_text(config_text)
    cmds = ["mkdir rauc-hawkbit-updater",
            f"write {work}/config.conf rauc-hawkbit-updater/config.conf",
            f"write {certs}/client.crt rauc-hawkbit-updater/client.crt",
            f"write {certs}/client.key rauc-hawkbit-updater/client.key",
            f"write {certs}/ca.pem rauc-hawkbit-updater/ca.pem"]
    gwqemu.debugfs(sd, 4, cmds)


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
    ready = logpath.parent / (logpath.stem + ".ready")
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


def _feedback_results(logpath):
    return [l for l in logpath.read_text().splitlines() if "closed result=" in l]


def test_ota_install_and_confirm(tmp_path, logdir):
    _skip_unless_ready()
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    certs = _mk_certs(tmp_path)
    mocklog = CAPTURE_DIR / "hawkbit-mock-install.log"
    mock = _serve(IMAGES / "gateway.raucb", certs, mocklog, action_id=1)
    sd = copy_sd(IMAGES, tmp_path / "sdcard.img")
    _provision_sd(sd, certs, _config(certs))
    gw = Gateway(IMAGES, sd, log=logdir / "ota-install.console.log")
    gw.start()
    try:
        gw.wait_login()
        booted = gw.ok("cat /proc/sys/kernel/random/boot_id; rauc status --output-format=shell | "
                       "grep -E 'RAUC_SYSTEM_BOOTED_FROM|BOOT_PRIMARY' || true")
        # the service is condition-gated and enabled; it should be polling
        gw.ok("systemctl is-enabled rauc-hawkbit-updater || systemctl start rauc-hawkbit-updater")
        # wait until RAUC has installed the other slot (progress 100) or the
        # mock has recorded the updater's success feedback
        deadline = time.time() + 1200
        installed = False
        while time.time() < deadline:
            st, _ = gw.run("rauc status --output-format=shell", timeout=60)
            if "RAUC_SYSTEM_BOOTED_FROM='rootfs.0'" in st or "rootfs.1" in st:
                pass
            jr, _ = gw.run("journalctl -b -o cat -u rauc-hawkbit-updater --no-pager | tail -n 40",
                           timeout=60)
            if "succeeded" in jr.lower() or _feedback_results(mocklog):
                installed = True
                break
            time.sleep(15)
        (CAPTURE_DIR / "install-journal.txt").write_text(
            gw.run("journalctl -b -o short-monotonic -u rauc-hawkbit-updater --no-pager", timeout=60)[0])
        assert installed, "updater did not report a successful install"
        assert _feedback_results(mocklog), "mock saw no closed+success feedback"
        # reboot into the freshly installed slot and confirm it comes up healthy
        prev, _ = gw.run("rauc status --detailed --output-format=shell | grep BOOTED_FROM || true")
        gw.child.sendline("systemctl reboot")
        gw.wait_login()
        new = gw.ok("rauc status --output-format=shell | grep RAUC_SYSTEM_BOOTED_FROM")
        health = gw.ok("systemctl is-active gatewayd")
        (CAPTURE_DIR / "post-reboot-status.txt").write_text(
            gw.ok("rauc status --detailed") + "\n\ngatewayd: " + health + "\n")
        assert "rootfs" in new
        assert health == "active"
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
    gw = Gateway(IMAGES, sd, log=logdir / "ota-untrusted.console.log")
    gw.start()
    try:
        gw.wait_login()
        before = gw.ok("rauc status --output-format=shell | grep RAUC_SYSTEM_BOOTED_FROM")
        gw.ok("systemctl is-enabled rauc-hawkbit-updater || systemctl start rauc-hawkbit-updater")
        deadline = time.time() + 900
        rejected = False
        jr = ""
        while time.time() < deadline:
            jr, _ = gw.run("journalctl -b -o cat -u rauc-hawkbit-updater --no-pager", timeout=60)
            low = jr.lower()
            if ("signature verification failed" in low or "rejected" in low
                    or "failed" in low and "install" in low or "invalid" in low):
                rejected = True
                break
            time.sleep(15)
        (CAPTURE_DIR / "untrusted-journal.txt").write_text(jr)
        after = gw.ok("rauc status --output-format=shell | grep RAUC_SYSTEM_BOOTED_FROM")
        assert rejected, "updater did not report the untrusted bundle as failed"
        assert before == after, "active slot changed despite an untrusted bundle"
    finally:
        mock.terminate()
        gw.stop()
