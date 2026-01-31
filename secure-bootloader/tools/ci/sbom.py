# SPDX-License-Identifier: Apache-2.0
"""CI-09: an SPDX 2.3 software bill of materials for the bootloader image (SB-TOOL-08).

Lists what is linked into the immutable stage, what is only used to test it, and the toolchain
that built it, with SHA-256 checksums of the vendored sources and of the built images when they
exist. The document is generated, never edited by hand.

Usage: python3 tools/ci/sbom.py [--out sbom.spdx.json] [--preset fw-prod]
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NS = "https://example.invalid/spdx/secure-bootloader"  # namespace only; the repo is local


def sha256(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def project_version() -> str:
    m = re.search(r"project\(secure_bootloader VERSION ([0-9.]+)", (ROOT / "CMakeLists.txt").read_text())
    return m.group(1) if m else "NOASSERTION"


def repo1_commit() -> str:
    m = re.search(r'TSN_BM_COMMIT "([0-9a-f]+)"', (ROOT / "firmware" / "CMakeLists.txt").read_text())
    return m.group(1) if m else "NOASSERTION"


def gcc_version() -> str:
    try:
        out = subprocess.run(["arm-none-eabi-gcc", "--version"], capture_output=True, text=True).stdout
        return out.splitlines()[0]
    except OSError:
        return "NOASSERTION"


def git_head() -> str:
    try:
        return subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True,
                              text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "NOASSERTION"


def files_of(d: Path, pattern: str) -> list[dict[str, object]]:
    out = []
    for p in sorted(d.rglob(pattern)):
        out.append({"fileName": "./" + str(p.relative_to(ROOT)),
                    "SPDXID": "SPDXRef-File-" + re.sub(r"[^A-Za-z0-9.-]", "-", str(p.relative_to(ROOT))),
                    "checksums": [{"algorithm": "SHA256", "checksumValue": sha256(p)}]})
    return out


def build(preset: str) -> dict[str, object]:
    version = project_version()
    packages = [
        {"SPDXID": "SPDXRef-Package-secure-bootloader", "name": "secure-bootloader",
         "versionInfo": version, "downloadLocation": "NOASSERTION", "licenseConcluded": "Apache-2.0",
         "licenseDeclared": "Apache-2.0", "copyrightText": "NOASSERTION",
         "sourceInfo": f"git {git_head()}", "primaryPackagePurpose": "FIRMWARE"},
        {"SPDXID": "SPDXRef-Package-monocypher", "name": "Monocypher", "versionInfo": "4.0.2",
         "downloadLocation": "https://monocypher.org/download/monocypher-4.0.2.tar.gz",
         "licenseConcluded": "BSD-2-Clause OR CC0-1.0", "licenseDeclared": "BSD-2-Clause OR CC0-1.0",
         "copyrightText": "NOASSERTION", "primaryPackagePurpose": "LIBRARY",
         "comment": "Ed25519 check and SHA-512, vendored unmodified (tools/ci/check_vendor.py)"},
        {"SPDXID": "SPDXRef-Package-stm32-bare-metal", "name": "stm32-bare-metal",
         "versionInfo": repo1_commit(), "downloadLocation": "NOASSERTION",
         "licenseConcluded": "NOASSERTION", "licenseDeclared": "NOASSERTION",
         "copyrightText": "NOASSERTION", "primaryPackagePurpose": "LIBRARY",
         "comment": "repo 1: startup code, linker template, register layer (pinned commit)"},
        {"SPDXID": "SPDXRef-Package-unity", "name": "Unity", "versionInfo": "2.6.0",
         "downloadLocation": "https://github.com/ThrowTheSwitch/Unity", "licenseConcluded": "MIT",
         "licenseDeclared": "MIT", "copyrightText": "NOASSERTION", "comment": "host tests only"},
        {"SPDXID": "SPDXRef-Package-fff", "name": "fff", "versionInfo": "1.1",
         "downloadLocation": "https://github.com/meekrosoft/fff", "licenseConcluded": "MIT",
         "licenseDeclared": "MIT", "copyrightText": "NOASSERTION", "comment": "host tests only"},
        {"SPDXID": "SPDXRef-Package-toolchain", "name": "arm-none-eabi-gcc",
         "versionInfo": gcc_version(), "downloadLocation": "NOASSERTION",
         "licenseConcluded": "NOASSERTION", "licenseDeclared": "NOASSERTION",
         "copyrightText": "NOASSERTION", "primaryPackagePurpose": "APPLICATION",
         "comment": "build tool; newlib nano is linked from it"},
    ]
    files = files_of(ROOT / "third_party" / "monocypher", "*.[ch]")
    img = ROOT / "build" / preset / "firmware" / "bootloader.bin"
    if img.exists():
        files.append({"fileName": f"./build/{preset}/firmware/bootloader.bin",
                      "SPDXID": "SPDXRef-File-bootloader-bin",
                      "checksums": [{"algorithm": "SHA256", "checksumValue": sha256(img)}]})
    rel = [{"spdxElementId": "SPDXRef-DOCUMENT", "relationshipType": "DESCRIBES",
            "relatedSpdxElement": "SPDXRef-Package-secure-bootloader"}]
    for dep in ("monocypher", "stm32-bare-metal"):
        rel.append({"spdxElementId": "SPDXRef-Package-secure-bootloader",
                    "relationshipType": "STATIC_LINK", "relatedSpdxElement": f"SPDXRef-Package-{dep}"})
    for dep in ("unity", "fff"):
        rel.append({"spdxElementId": f"SPDXRef-Package-{dep}", "relationshipType": "TEST_DEPENDENCY_OF",
                    "relatedSpdxElement": "SPDXRef-Package-secure-bootloader"})
    rel.append({"spdxElementId": "SPDXRef-Package-toolchain", "relationshipType": "BUILD_TOOL_OF",
                "relatedSpdxElement": "SPDXRef-Package-secure-bootloader"})
    return {
        "spdxVersion": "SPDX-2.3", "dataLicense": "CC0-1.0", "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"secure-bootloader-{version}-{preset}",
        "documentNamespace": f"{NS}/{version}/{preset}",
        "creationInfo": {"created": datetime.datetime.now(datetime.UTC).strftime("%Y-%m-%dT%H:%M:%SZ"),
                         "creators": ["Tool: tools/ci/sbom.py"]},
        "packages": packages, "files": files, "relationships": rel,
    }


def main() -> None:
    ap = argparse.ArgumentParser(description="CI-09 SPDX SBOM")
    ap.add_argument("--out", default="sbom.spdx.json")
    ap.add_argument("--preset", default="fw-prod")
    a = ap.parse_args()
    Path(a.out).write_text(json.dumps(build(a.preset), indent=2) + "\n")
    print(f"wrote {a.out}")


if __name__ == "__main__":
    main()
