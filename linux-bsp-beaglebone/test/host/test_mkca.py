# SPDX-License-Identifier: Apache-2.0
"""tools/pki/mkca.sh: re-running keeps keys, and reissues a RAUC signing leaf
made before emailProtection was added to its extended key usage."""
import pathlib
import shutil
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
MKCA = REPO / "tools/pki/mkca.sh"

pytestmark = pytest.mark.skipif(shutil.which("openssl") is None, reason="needs openssl")


def eku(crt):
    return subprocess.run(["openssl", "x509", "-in", str(crt), "-noout", "-ext",
                           "extendedKeyUsage"], capture_output=True, text=True,
                          check=True).stdout


def mkca(pki):
    return subprocess.run(["sh", str(MKCA), str(pki)], capture_output=True, text=True,
                          check=True)


def test_fresh_leaf_has_both_purposes_and_rerun_keeps_it(tmp_path):
    pki = tmp_path / "pki"
    mkca(pki)
    crt = pki / "rauc-ca/signing.crt"
    out = eku(crt)
    assert "Code Signing" in out and "E-mail Protection" in out
    before = crt.read_bytes()
    r = mkca(pki)
    assert crt.read_bytes() == before
    assert "reissuing" not in r.stderr


def test_old_codesign_only_leaf_is_reissued(tmp_path):
    pki = tmp_path / "pki"
    mkca(pki)
    ca = pki / "rauc-ca"
    key_before = (ca / "signing.key").read_bytes()
    ca_before = (ca / "rauc-ca.crt").read_bytes()
    # the leaf as the first mkca.sh issued it: codeSigning only
    ext = tmp_path / "old.ext"
    ext.write_text("basicConstraints=critical,CA:false\n"
                   "keyUsage=critical,digitalSignature\n"
                   "extendedKeyUsage=codeSigning\n")
    csr = tmp_path / "old.csr"
    subprocess.run(["openssl", "req", "-new", "-key", str(ca / "signing.key"),
                    "-subj", "/CN=TSN RAUC bundle signing 1/O=tsn lab", "-out", str(csr)],
                   check=True, capture_output=True)
    subprocess.run(["openssl", "x509", "-req", "-in", str(csr), "-CA", str(ca / "rauc-ca.crt"),
                    "-CAkey", str(ca / "rauc-ca.key"), "-CAcreateserial", "-extfile", str(ext),
                    "-days", "30", "-out", str(ca / "signing.crt")],
                   check=True, capture_output=True)
    assert "E-mail Protection" not in eku(ca / "signing.crt")

    r = mkca(pki)
    assert "reissuing" in r.stderr
    assert "E-mail Protection" in eku(ca / "signing.crt")
    assert "E-mail Protection" not in eku(ca / "signing.crt.old")
    assert (ca / "signing.key").read_bytes() == key_before
    assert (ca / "rauc-ca.crt").read_bytes() == ca_before
    subprocess.run(["openssl", "verify", "-CAfile", str(ca / "keyring.pem"),
                    "-purpose", "smimesign", str(ca / "signing.crt")],
                   check=True, capture_output=True)
