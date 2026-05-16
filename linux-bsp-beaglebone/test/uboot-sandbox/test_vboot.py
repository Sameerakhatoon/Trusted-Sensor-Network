# SPDX-License-Identifier: Apache-2.0
"""T-UB-01 to T-UB-04: U-Boot's own FIT verification code, run as the sandbox
program on the PC, against FITs signed with the gateway's key and layout.

The control DTB is the sandbox's own DTB with the gateway's public key node
added by mkimage -K, exactly as in tools/pki/mk-fit-key.sh, so the
required = "conf" policy under test is the one the boards get. Images are
built for the sandbox architecture so bootm gets past verification.

Needs the sandbox built by build-sandbox.sh into $GW_UB_SANDBOX (default
~/bsp-build/uboot-sandbox) and the FIT key in $GW_FIT_KEY_DIR (default
~/.gw-keys/fit); otherwise the tests are skipped.
"""
import os
import pathlib
import re
import shutil
import subprocess

import pytest

pytestmark = pytest.mark.uboot

SANDBOX = pathlib.Path(os.environ.get("GW_UB_SANDBOX", os.path.expanduser("~/bsp-build/uboot-sandbox")))
KEYDIR = pathlib.Path(os.environ.get("GW_FIT_KEY_DIR", os.path.expanduser("~/.gw-keys/fit")))
KEY = os.environ.get("GW_FIT_KEY_NAME", "gw-fit-2026")
MKIMAGE = shutil.which("mkimage") or str(SANDBOX / "tools/mkimage")

ITS = """/dts-v1/;
/ {
	description = "gateway test FIT";
	#address-cells = <1>;
	images {
		kernel-1 {
			data = /incbin/("kernel.bin");
			type = "kernel"; arch = "sandbox"; os = "linux";
			compression = "none"; load = <0x1000000>; entry = <0x1000000>;
			hash-1 { algo = "sha256"; };
		};
		fdt-base {
			data = /incbin/("base.dtb");
			type = "flat_dt"; arch = "sandbox"; compression = "none";
			hash-1 { algo = "sha256"; };
		};
	};
	configurations {
		default = "conf-gateway";
		conf-gateway {
			kernel = "kernel-1";
			fdt = "fdt-base";
			%(confsig)s
		};
	};
};
"""

CONF_SIG = """signature-1 {
				algo = "sha256,rsa3072";
				key-name-hint = "%s";
				sign-images = "kernel", "fdt";
			};""" % KEY


def have_all():
    return (SANDBOX / "u-boot").exists() and (KEYDIR / (KEY + ".key")).exists()


@pytest.fixture
def work(tmp_path):
    if not have_all():
        pytest.skip("sandbox or FIT key not available")
    (tmp_path / "kernel.bin").write_bytes(b"\x00" * 4096)
    subprocess.run(["dtc", "-I", "dts", "-O", "dtb", "-o", str(tmp_path / "base.dtb"), "-"],
                   input=b"/dts-v1/; / { model = \"gateway-test\"; };", check=True)
    shutil.copy(SANDBOX / "u-boot.dtb", tmp_path / "control.dtb")
    return tmp_path


def make_fit(work, name, confsig=CONF_SIG, keydir=KEYDIR, add_key_to_control=False, image_sig=False):
    its = ITS % {"confsig": confsig}
    if image_sig:
        its = its.replace('hash-1 { algo = "sha256"; };',
                          'signature-1 { algo = "sha256,rsa3072"; key-name-hint = "%s"; };' % KEY)
    (work / (name + ".its")).write_text(its)
    cmd = [MKIMAGE, "-q", "-f", name + ".its"]
    if confsig or image_sig:
        cmd += ["-k", str(keydir)]
        if add_key_to_control:
            cmd += ["-K", "control.dtb", "-r"]
    cmd.append(name + ".itb")
    subprocess.run(cmd, cwd=work, check=True)
    return work / (name + ".itb")


def boot(work, itb):
    script = ("host load hostfs - 0x100000 %s; bootm 0x100000#conf-gateway" % itb.name)
    r = subprocess.run([str(SANDBOX / "u-boot"), "-T", "-d", str(work / "control.dtb"), "-c", script],
                       capture_output=True, text=True, timeout=60, cwd=work)
    return r.stdout + r.stderr


# bootm's refusal; 2026.10 puts the error code in it ("ERROR -2: ...: can't
# get kernel image!"), older releases do not
REFUSED = re.compile(r"ERROR.*can't get kernel image!")


def test_ub01_signed_fit_verifies(work):
    itb = make_fit(work, "good", add_key_to_control=True)
    out = boot(work, itb)
    assert "sha256,rsa3072:%s+" % KEY in out, out
    assert "Bad" not in out and "Failed to verify" not in out, out


def test_ub02_modified_kernel_byte_refused(work):
    itb = make_fit(work, "good", add_key_to_control=True)
    data = bytearray(itb.read_bytes())
    i = data.find(b"\x00" * 4096)
    assert i > 0
    data[i + 100] ^= 0xFF
    itb.write_bytes(bytes(data))
    out = boot(work, itb)
    assert "Bad hash value" in out or "Bad Data Hash" in out or "verification failed" in out.lower(), out
    assert REFUSED.search(out), out


def test_ub03_unsigned_configuration_refused(work):
    make_fit(work, "keyonly", add_key_to_control=True)        # puts the key in control.dtb
    itb = make_fit(work, "nosig", confsig="")
    out = boot(work, itb)
    assert REFUSED.search(out), out


def test_ub03_image_only_signature_refused(work):
    make_fit(work, "keyonly", add_key_to_control=True)
    itb = make_fit(work, "imgsig", confsig="", image_sig=True)
    out = boot(work, itb)
    assert REFUSED.search(out), out


def test_ub03_unknown_key_refused(work, tmp_path_factory):
    make_fit(work, "keyonly", add_key_to_control=True)
    other = tmp_path_factory.mktemp("otherkey")
    subprocess.run(["sh", str(pathlib.Path(__file__).resolve().parents[2] / "tools/pki/mk-fit-key.sh"),
                    str(other), KEY, str(other / "pub.dtsi")], check=True, capture_output=True)
    itb = make_fit(work, "rogue", keydir=other)
    out = boot(work, itb)
    assert REFUSED.search(out), out


def test_ub04_legacy_and_raw_boots_unavailable(work):
    make_fit(work, "keyonly", add_key_to_control=True)
    subprocess.run([MKIMAGE, "-q", "-A", "sandbox", "-O", "linux", "-T", "kernel", "-C", "none",
                    "-a", "0x1000000", "-e", "0x1000000", "-d", "kernel.bin", "legacy.img"],
                   cwd=work, check=True)
    r = subprocess.run([str(SANDBOX / "u-boot"), "-T", "-d", str(work / "control.dtb"), "-c",
                        "host load hostfs - 0x100000 legacy.img; bootm 0x100000; bootz 0x100000; booti 0x100000"],
                       capture_output=True, text=True, timeout=60, cwd=work)
    out = r.stdout + r.stderr
    # legacy (uImage) support is compiled out, so bootm does not recognise it
    assert ("Wrong Image Format" in out or "Wrong Image Type" in out or "Unsupported" in out
            or "Bad Magic" in out), out
    assert REFUSED.search(out), out
    assert "Unknown command 'bootz'" in out, out
    assert "Unknown command 'booti'" in out, out
