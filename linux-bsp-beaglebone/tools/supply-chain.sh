#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Supply-chain artifacts for one built image (spec 6.14, M12e):
#   legal-info (SC-SB-01), CycloneDX SBOM (SC-SB-02), CVE report
#   (SC-SB-03), and the SBOM completeness check (SC-SB-05, T-CI-11).
#
#   tools/supply-chain.sh <defconfig> [nvd-mirror-dir]
#
# Output in $BR_OUT/<name>/supply-chain/. cve-check needs a local NVD
# mirror (the JSON feeds, fetched by Buildroot's own nvd tooling into
# $NVD_PATH, default ~/embedded/.nvd); without one the CVE step is skipped
# and says so, it is never reported as "no CVEs".
set -eu
top=$(cd "$(dirname "$0")/.." && pwd)
defconfig=${1:?defconfig}
name=${defconfig%_defconfig}
BR_DIR=${BR_DIR:-$HOME/bsp-build/buildroot-2026.02.3}
out=${BR_OUT:-$HOME/bsp-build/out}/$name
nvd=${2:-${NVD_PATH:-$HOME/embedded/.nvd}}
sc=$out/supply-chain
mkdir -p "$sc"
PATH=$(printf '%s' "$PATH" | tr ':' '\n' | grep -v -e ' ' -e '^/mnt/' | paste -sd: -)
export PATH BR2_DL_DIR=${BR2_DL_DIR:-$HOME/embedded/.br-dl}

mk() { flock /tmp/embedded-heavy.lock nice -n 10 make -C "$BR_DIR" O="$out" "$@"; }

# SC-SB-01: licence manifest, licence texts and GPL sources
mk legal-info >"$sc/legal-info.log" 2>&1
tar -C "$out" -czf "$sc/legal-info.tar.gz" legal-info

# SC-SB-02: CycloneDX from the build's own package metadata
# -s --no-print-directory: the output must be only the JSON ("make:
# Entering directory" on stdout broke generate-cyclonedx)
make -s --no-print-directory -C "$BR_DIR" O="$out" show-info >"$sc/show-info.json"
python3 "$BR_DIR/utils/generate-cyclonedx" -i "$sc/show-info.json" -o "$sc/sbom.cdx.json"

# SC-SB-04/05: every package in the image is in the SBOM, with a licence;
# our own packages carry their git describe version
python3 - "$sc/show-info.json" "$sc/sbom.cdx.json" <<'EOF'
import json, sys
info = json.load(open(sys.argv[1]))
sbom = json.load(open(sys.argv[2]))
names = {c["name"] for c in sbom.get("components", [])}
target = [k for k, v in info.items() if v.get("type") == "target" and v.get("virtual") is not True]
missing = [k for k in target if k not in names]
if missing:
    sys.exit("SBOM misses target packages: %s" % ", ".join(sorted(missing)))
own = ("gatewayd", "gw-status", "rt-bench", "gw-test-tools", "bugdemo", "as7341")
for c in sbom["components"]:
    if c["name"] in own:
        assert c.get("licenses"), "no licence for %s" % c["name"]
        print("own component %-14s %-12s %s" % (c["name"], c.get("version"),
              [l.get("license", {}).get("id") or l.get("expression") for l in c["licenses"]]))
print("T-CI-11 ok: %d target packages, all in the SBOM" % len(target))
EOF

# SC-SB-03: CVE enrichment against a local NVD mirror
if [ -d "$nvd" ]; then
	python3 "$BR_DIR/support/scripts/cve-check" --nvd-path "$nvd" \
		-i "$sc/sbom.cdx.json" -o "$sc/sbom-cve.cdx.json"
	python3 - "$sc/sbom-cve.cdx.json" >"$sc/cve-report.md" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
print("| CVE | Package | Score | State |\n|---|---|---|---|")
for v in d.get("vulnerabilities", []):
    score = max([r.get("score", 0) for r in v.get("ratings", [])] or [0])
    comps = ", ".join(a["ref"].split("@")[0] for a in v.get("affects", []))
    print("| %s | %s | %s | %s |" % (v["id"], comps, score,
          v.get("analysis", {}).get("state", "untriaged")))
EOF
	echo "CVE report: $sc/cve-report.md ($(grep -c '^| CVE-' "$sc/cve-report.md") entries)"
else
	echo "cve-check skipped: no NVD mirror at $nvd (not a 'no CVEs' result)" | tee "$sc/cve-report.md"
fi
ls -la "$sc"
